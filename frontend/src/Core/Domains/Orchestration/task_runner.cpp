#include "task_runner.h"

#include "Core/Domains/UserIntelligence/user_context.h"

#include "agent_tasks.h"
#include "task_lifecycle.h"
#include "task_pricing.h"
#include "task_prompt.h"
#include "harness_runs.h"
#include "task_executor.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/json_values.h"
#include "Core/Domains/Context/token_estimator.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QPointer>
#include <mutex>
#include <utility>

using namespace CoreValues;

namespace
{
QString statusOf(const QVariantMap &task)
{
    return task.value(QStringLiteral("status")).toString();
}
}

// Job threads call the listener; it posts to the runner's thread while the
// runner lives. The destructor clears the target under the same lock.
struct TaskRunner::JobRelay
{
    std::mutex mutex;
    TaskRunner *target = nullptr;
};

TaskRunner::TaskRunner(CoreDatabase &database, ModelFactory models, QString modelCachePath, Policy policy, QObject *parent)
    : QObject(parent)
    , m_database(database)
    , m_models(std::move(models))
    , m_modelCachePath(std::move(modelCachePath))
    , m_policy(policy)
    , m_jobRelay(std::make_shared<JobRelay>())
{
    m_timer.setInterval(m_policy.pollMs);
    connect(&m_timer, &QTimer::timeout, this, &TaskRunner::tick);
    m_jobRelay->target = this;
    CommandJobs::addFinishedListener([relay = std::weak_ptr<JobRelay>(m_jobRelay)](const QVariantMap &finished) {
        const auto alive = relay.lock();
        if (!alive || finished.value(QStringLiteral("taskId")).toString().isEmpty()) {
            return;
        }
        const std::lock_guard<std::mutex> lock(alive->mutex);
        if (alive->target) {
            QMetaObject::invokeMethod(alive->target, [target = alive->target, jobId = finished.value(QStringLiteral("id")).toString()] {
                target->jobFinished(jobId);
            }, Qt::QueuedConnection);
        }
    });
}

TaskRunner::~TaskRunner()
{
    {
        const std::lock_guard<std::mutex> lock(m_jobRelay->mutex);
        m_jobRelay->target = nullptr;
    }
    stop();
}

template<typename Work>
bool TaskRunner::attempt(const QString &taskId, const char *what, Work &&work)
{
    try {
        work();
        return true;
    } catch (const CoreError &error) {
        qWarning().noquote() << "[Tasks]" << what << taskId << "refused:" << error.message();
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Tasks]" << what << taskId << "failed:" << error.what();
    }
    return false;
}

int TaskRunner::recover()
{
    int moved = 0;
    attempt(QString(), "recover", [&] { moved = AgentTasks::recoverInterrupted(m_database, m_policy.harnessRunId); });
    return moved;
}

void TaskRunner::start()
{
    m_timer.start();
    wake();
}

void TaskRunner::stop()
{
    m_timer.stop();
    const QStringList running = m_jobs.keys();
    for (const QString &taskId : running) {
        // Leave the task running: the next start recovers it, as after a crash.
        if (m_jobs[taskId].model) {
            m_jobs[taskId].model->abort();
        }
    }
    m_jobs.clear();
}

void TaskRunner::shutdown(Shutdown strategy, int graceMs)
{
    m_timer.stop();

    if (strategy == Shutdown::Graceful) {
        m_draining = true;
        QElapsedTimer timer;
        timer.start();
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(10);
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (m_jobs.isEmpty() || timer.elapsed() >= graceMs) {
                loop.quit();
            }
        });
        poll.start();
        if (!m_jobs.isEmpty() && graceMs > 0) {
            loop.exec();
        }
        m_draining = false;
    }

    const QStringList running = m_jobs.keys();
    for (const QString &taskId : running) {
        if (strategy == Shutdown::Immediate) {
            Job job = m_jobs.take(taskId);
            if (job.model) {
                job.model->abort();
            }
            // Cancelling charges the open reservation as an estimate.
            attempt(taskId, "cancel", [&] { AgentTasks::cancel(m_database, taskId, QStringLiteral("shutdown")); });
            emit taskChanged(taskId);
        } else {
            checkpointJob(taskId);
        }
    }
}

void TaskRunner::checkpointJob(const QString &taskId)
{
    Job job = m_jobs.take(taskId);
    if (job.model) {
        job.model->abort();
    }
    // suspend() charges the open reservation as an estimate.
    attempt(taskId, "suspend", [&] {
        const auto task = AgentTasks::taskById(m_database, taskId);
        if (task && statusOf(*task) == TaskLifecycle::running) {
            AgentTasks::suspend(m_database, taskId, QStringLiteral("shutdown"));
        }
    });
    emit taskChanged(taskId);
}

void TaskRunner::wake()
{
    QTimer::singleShot(0, this, &TaskRunner::tick);
}

void TaskRunner::tick()
{
    if (m_ticking) {
        return;
    }
    m_ticking = true;

    // A person paused, cancelled or redirected one of ours: stop its request.
    const QStringList running = m_jobs.keys();
    for (const QString &taskId : running) {
        const auto task = AgentTasks::taskById(m_database, taskId);
        if (!task || statusOf(*task) != TaskLifecycle::running) {
            abortJob(taskId);
        }
    }

    // Harness review gates: create reviews that are due, apply verdicts.
    attempt(QString(), "reconcile", [&] {
        if (HarnessRuns::reconcile(m_database, m_policy.harnessRunId) > 0) {
            emit taskChanged(QString());
        }
    });

    if (m_draining) {
        m_ticking = false;
        return;
    }

    try {
        const auto queued = m_database
                                .prepare(QStringLiteral("SELECT id FROM agent_tasks WHERE status = 'queued' "
                                                        "AND (? = '' OR harness_run_id = ?) "
                                                        "ORDER BY created_at ASC, rowid ASC LIMIT 64"))
                                .bind(1, m_policy.harnessRunId)
                                .bind(2, m_policy.harnessRunId)
                                .all();
        for (const QVariantMap &row : queued) {
            if (m_jobs.size() >= m_policy.concurrency) {
                break;
            }
            const QString taskId = row.value(QStringLiteral("id")).toString();
            if (!m_jobs.contains(taskId)) {
                launch(taskId);
            }
        }
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Tasks] Could not read the queue:" << error.what();
    }

    m_ticking = false;
}

void TaskRunner::abortJob(const QString &taskId)
{
    Job job = m_jobs.take(taskId);

    // Commands it started stop with it (their records say cancelled).
    try {
        for (const QVariant &item : CommandJobs::jobs(m_database, QString(), taskId, 50)) {
            const QString status = item.toMap().value(QStringLiteral("status")).toString();
            if (status == CommandJobs::running || status == CommandJobs::queued) {
                CommandJobs::cancel(item.toMap().value(QStringLiteral("id")).toString());
            }
        }
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Tasks] Could not stop the commands of" << taskId << ":" << error.what();
    }

    if (job.model) {
        job.model->abort();
    }

    // The provider may have billed for the request already.
    if (!job.reservationId.isEmpty()) {
        try {
            AgentTasks::settle(
                m_database,
                job.reservationId,
                {{QStringLiteral("estimatedMicros"), job.reservedMicros}}
            );
        } catch (const CoreError &) {
            // Already charged when the task finished (cancel or fail).
        }
    }

    emit taskChanged(taskId);
}

void TaskRunner::rememberError(const QString &taskId, const QString &message)
{
    attempt(taskId, "checkpoint", [&] {
        QVariantMap checkpoint = AgentTasks::requireTask(m_database, taskId).value(QStringLiteral("checkpoint")).toMap();
        checkpoint.insert(QStringLiteral("lastError"), message);
        AgentTasks::saveCheckpoint(m_database, taskId, checkpoint);
    });
}

void TaskRunner::launch(const QString &taskId)
{
    QVariantMap task;
    if (!attempt(taskId, "start", [&] { task = AgentTasks::start(m_database, taskId); })) {
        return;
    }
    emit taskChanged(taskId);
    if (statusOf(task) != TaskLifecycle::running) {
        return; // held for a person (no budget left)
    }

    QVariantMap definition;
    if (!attempt(taskId, "load agent", [&] {
            definition = AgentTasks::pinnedAgent(m_database, taskId).value(QStringLiteral("definition")).toMap();
        })) {
        attempt(taskId, "fail", [&] {
            AgentTasks::failAttempt(m_database, taskId, QStringLiteral("agent_unavailable"), QStringLiteral("The Agent version is missing."));
        });
        return;
    }

    // Authorization at execution, against the provider this turn will
    // really use (the pinned version's), not what was true at creation.
    const QVariantMap generation = definition.value(QStringLiteral("generation")).toMap();
    const QString provider = generation.value(QStringLiteral("provider")).toString();
    QString refusal;
    if (!m_policy.allowedProviders.isEmpty() && !m_policy.allowedProviders.contains(provider)) {
        refusal = QStringLiteral("This runner may only use %1; the task's Agent version uses %2.")
                      .arg(m_policy.allowedProviders.join(QStringLiteral(", ")), provider);
    } else if (AIProvider::isPaid(provider)) {
        QStringList granted;
        for (const QVariant &item : task.value(QStringLiteral("permissions")).toList()) {
            granted.append(item.toString());
        }
        if (!granted.contains(QStringLiteral("models.paid"))) {
            refusal = QStringLiteral("The task's Agent version uses a paid provider (%1) and the task isn't allowed paid models.").arg(provider);
        } else if (isNullish(task.value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")))) {
            refusal = QStringLiteral("The task's Agent version uses a paid provider (%1) and the task has no spending cap.").arg(provider);
        }
    }
    if (!refusal.isEmpty()) {
        attempt(taskId, "hold", [&] {
            AgentTasks::requestInput(m_database, taskId, refusal, QStringLiteral("provider_not_authorized"));
        });
        emit taskChanged(taskId);
        return;
    }

    // A continuation after delegated work: the work it delegated is done.
    // It may not delegate the same work again or keep waiting on it.
    TaskPrompt::Turn turn;
    attempt(taskId, "prepare turn", [&] {
        turn.tools = TaskExecutor::toolsFor(m_database, task);
        turn.collaborators = HarnessRuns::collaborators(m_database, task);
        turn.delegateResults = HarnessRuns::delegateResults(m_database, task);
        turn.progress = TaskExecutor::progress(m_database, taskId);
        // The Hat the work was assigned under, never the one worn now.
        turn.userContext = UserContext::prepare(
            m_database,
            task.value(QStringLiteral("hatId")).toString(),
            UserContext::Purpose::Delegated,
            task.value(QStringLiteral("assignment")).toMap().value(QStringLiteral("objective")).toString()
        ).instructions;
        for (const QVariant &tool : turn.tools) {
            turn.parallelTools = turn.parallelTools || tool.toMap().value(QStringLiteral("name")).toString() == TaskExecutor::delegateTool;
        }
    });

    Job job;
    job.provider = provider;
    job.modelName = generation.value(QStringLiteral("model")).toString();
    job.chatCompletions = AIProvider::usesChatCompletions(job.provider);
    job.body = TaskPrompt::requestBody(definition, task, job.chatCompletions, turn);
    const QString outputKey = job.chatCompletions ? QStringLiteral("max_tokens") : QStringLiteral("max_output_tokens");
    if (!job.body.contains(outputKey)) {
        job.body.insert(outputKey, m_policy.defaultMaxOutputTokens);
    }
    const Context::CharacterEstimator estimator;
    job.promptTokens = estimator.count(TaskPrompt::instructions(definition, turn)) + estimator.count(TaskPrompt::input(task, turn));

    attempt(taskId, "event", [&] {
        AgentTasks::recordEvent(
            m_database,
            taskId,
            QStringLiteral("task.turn_started"),
            {{QStringLiteral("attempt"), task.value(QStringLiteral("attempt"))},
             {QStringLiteral("continuation"), task.value(QStringLiteral("statusReason")).toString() == QStringLiteral("continuing")},
             {QStringLiteral("tools"), turn.tools.size()},
             {QStringLiteral("provider"), job.provider},
             {QStringLiteral("model"), job.modelName},
             {QStringLiteral("agentVersionId"), task.value(QStringLiteral("agentVersionId"))},
             {QStringLiteral("harnessRunId"), task.value(QStringLiteral("harnessRunId"))},
             {QStringLiteral("memberId"), task.value(QStringLiteral("memberId"))}}
        );
    });

    m_jobs.insert(taskId, std::move(job));
    sendRound(taskId);
}

void TaskRunner::sendRound(const QString &taskId)
{
    if (!m_jobs.contains(taskId)) {
        return;
    }
    Job &job = m_jobs[taskId];

    const auto price = TaskPricing::priceFor(job.provider, job.modelName, m_modelCachePath);
    if (!price) {
        m_jobs.remove(taskId);
        attempt(taskId, "hold", [&] {
            AgentTasks::requestInput(
                m_database,
                taskId,
                QStringLiteral("Archivist doesn't know what %1 costs, so it won't send this paid request. "
                               "Choose a local model or a priced one for this Agent, then resume.")
                    .arg(job.modelName),
                QStringLiteral("price_unknown")
            );
        });
        emit taskChanged(taskId);
        return;
    }

    if (job.finalRound) {
        job.body.insert(QStringLiteral("tool_choice"), QStringLiteral("none"));
    }

    const QString outputKey = job.chatCompletions ? QStringLiteral("max_tokens") : QStringLiteral("max_output_tokens");
    const qint64 maxOutput = job.body.value(outputKey).toInteger();
    // The whole request, tool results included, is the prompt this round.
    const Context::CharacterEstimator estimator;
    const qint64 promptTokens = std::max<qint64>(job.promptTokens, estimator.count(JsonValues::toJsonString(job.body.toVariantMap())));
    job.roundPromptTokens = promptTokens;
    const qint64 ceiling = TaskPricing::ceiling(*price, promptTokens, maxOutput);

    try {
        const QVariantMap reservation = AgentTasks::reserve(m_database, taskId, ceiling);
        job.reservationId = reservation.value(QStringLiteral("reservationId")).toString();
        job.reservedMicros = ceiling;
    } catch (const CoreError &) {
        m_jobs.remove(taskId);
        attempt(taskId, "hold", [&] {
            AgentTasks::requestInput(
                m_database,
                taskId,
                QStringLiteral("The next request may cost up to %1 micro-USD and the task can't cover it. "
                               "Raise its cap or cancel it.")
                    .arg(ceiling),
                QStringLiteral("budget_exhausted")
            );
        });
        emit taskChanged(taskId);
        return;
    }

    job.model = std::shared_ptr<TaskModel>(m_models());
    TaskModel *modelHandle = job.model.get();
    modelHandle->send(job.provider, job.body, [this, taskId, modelHandle](const TaskModel::Outcome &outcome) {
        // Deferred: the model may answer synchronously, inside send().
        QMetaObject::invokeMethod(
            this,
            [this, taskId, outcome, modelHandle]() {
                // A late answer from a request that was replaced or aborted.
                if (!m_jobs.contains(taskId) || m_jobs[taskId].model.get() != modelHandle) {
                    return;
                }
                finishRound(taskId, outcome);
            },
            Qt::QueuedConnection
        );
    });
}

void TaskRunner::finishRound(const QString &taskId, const TaskModel::Outcome &outcome)
{
    if (!m_jobs.contains(taskId)) {
        return; // aborted meanwhile
    }
    Job &job = m_jobs[taskId];
    // finishRound runs queued, after the model's own handler returned, so
    // the model can be released here.
    job.model.reset();

    const auto price = TaskPricing::priceFor(job.provider, job.modelName, m_modelCachePath).value_or(TaskPricing::Price{});
    const Context::CharacterEstimator estimator;
    const bool reported = outcome.inputTokens >= 0 && outcome.outputTokens >= 0;
    // Missing usage is estimated from this round's request, and says so.
    const qint64 input = outcome.inputTokens >= 0 ? outcome.inputTokens : std::max(job.roundPromptTokens, job.promptTokens);
    qint64 output = outcome.outputTokens;
    if (output < 0) {
        output = estimator.count(outcome.text);
        for (const QVariantMap &call : outcome.toolCalls) {
            output += estimator.count(call.value(QStringLiteral("arguments")).toString());
        }
    }

    // A request the provider turned down wasn't billed. One that broke off
    // after it got there may have been, for an unknown amount: it is charged
    // the most it could have cost, so a cap is never passed unnoticed.
    const QString reservationId = std::exchange(job.reservationId, QString());
    const qint64 reservedMicros = std::exchange(job.reservedMicros, 0);
    const bool unknownBill = !outcome.ok && !reported && outcome.mayBeBilled;
    if (!outcome.ok && outcome.text.isEmpty() && !reported && !outcome.mayBeBilled) {
        attempt(taskId, "release", [&] { AgentTasks::release(m_database, reservationId); });
    } else {
        attempt(taskId, "settle", [&] {
            AgentTasks::settle(
                m_database,
                reservationId,
                {{QStringLiteral("estimatedMicros"), unknownBill ? reservedMicros : TaskPricing::cost(price, input, output)},
                 {QStringLiteral("inputTokens"), input},
                 {QStringLiteral("outputTokens"), output},
                 {QStringLiteral("provider"), job.provider},
                 {QStringLiteral("model"), job.modelName},
                 {QStringLiteral("tokenSource"), reported ? QStringLiteral("provider") : QStringLiteral("estimate")}}
            );
        });
    }

    // Settling may have stopped it (over budget), or a person did.
    const auto task = AgentTasks::taskById(m_database, taskId);
    if (!task || statusOf(*task) != TaskLifecycle::running) {
        m_jobs.remove(taskId);
        emit taskChanged(taskId);
        wake();
        return;
    }

    if (!outcome.ok) {
        m_jobs.remove(taskId);
        rememberError(taskId, QStringLiteral("The model request failed: %1").arg(outcome.message));
        attempt(taskId, "fail", [&] {
            AgentTasks::failAttempt(m_database, taskId, QStringLiteral("provider_error"), outcome.message);
        });
        emit taskChanged(taskId);
        wake();
        return;
    }

    if (!outcome.toolCalls.isEmpty() && !job.finalRound) {
        if (runTools(taskId, job, outcome)) {
            if (m_draining) {
                // Keep what the tools did; the next start continues.
                checkpointJob(taskId);
                return;
            }
            sendRound(taskId);
        }
        emit taskChanged(taskId);
        return;
    }

    m_jobs.remove(taskId);
    answer(taskId, outcome);
    emit taskChanged(taskId);
    wake();
}

bool TaskRunner::runTools(const QString &taskId, Job &job, const TaskModel::Outcome &outcome)
{
    const int round = TaskExecutor::nextRound(m_database, taskId);
    bool delegated = false;
    LiveEvents::Step span(QStringLiteral("agents"), QStringLiteral("task-tool-round"), {
        {QStringLiteral("round"), round},
        {QStringLiteral("calls"), outcome.toolCalls.size()},
    });

    QList<Job::Delivered> calls;
    QSet<QString> waiting;
    for (const QVariantMap &call : outcome.toolCalls) {
        const auto task = AgentTasks::taskById(m_database, taskId);
        if (!task || statusOf(*task) != TaskLifecycle::running) {
            m_jobs.remove(taskId);
            span.done(0);
            return false;
        }

        const TaskExecutor::Call request{
            call.value(QStringLiteral("callId")).toString(),
            call.value(QStringLiteral("name")).toString(),
            call.value(QStringLiteral("arguments")).toString(),
        };
        QVariantMap result;
        try {
            result = TaskExecutor::execute(m_database, *task, round, request, [this, taskId] {
                const auto current = AgentTasks::taskById(m_database, taskId);
                return !current || statusOf(*current) != TaskLifecycle::running;
            });
        } catch (const std::exception &error) {
            result = {
                {QStringLiteral("ok"), false},
                {QStringLiteral("tool"), request.name},
                {QStringLiteral("error"), QVariantMap{{QStringLiteral("code"), QStringLiteral("execution_failed")}, {QStringLiteral("message"), QString::fromUtf8(error.what())}}},
            };
        }
        // Only new work ends the turn; repeating a delegation that exists
        // just tells the model where it stands.
        delegated = delegated
            || (request.name == TaskExecutor::delegateTool && result.value(QStringLiteral("ok")).toBool()
                && result.value(QStringLiteral("result")).toMap().value(QStringLiteral("created")).toBool());

        calls.append({request.callId, request.name, request.arguments, result});
        // A command still running holds the round until it ends.
        const QVariantMap output = result.value(QStringLiteral("result")).toMap();
        const QString jobStatus = output.value(QStringLiteral("status")).toString();
        if (result.value(QStringLiteral("ok")).toBool() && !output.value(QStringLiteral("jobId")).toString().isEmpty()
            && (jobStatus == CommandJobs::running || jobStatus == CommandJobs::queued)) {
            waiting.insert(output.value(QStringLiteral("jobId")).toString());
        }
    }
    span.done(1);

    // Delegating ends the turn: nothing is spent waiting, and the
    // continuation starts fresh with the delegates' results.
    if (delegated) {
        m_jobs.remove(taskId);
        attempt(taskId, "park", [&] {
            const auto task = AgentTasks::taskById(m_database, taskId);
            if (task && statusOf(*task) == TaskLifecycle::running) {
                AgentTasks::awaitDelegates(m_database, taskId);
            }
        });
        // Every delegate may already be finished (a repeated delegation).
        attempt(taskId, "continue", [&] {
            const auto task = AgentTasks::taskById(m_database, taskId);
            if (task && statusOf(*task) == TaskLifecycle::running) {
                AgentTasks::suspend(m_database, taskId, QStringLiteral("delegates_finished"));
            }
        });
        wake();
        return false;
    }

    // Started commands: hold the round, no request, until they end. Jobs
    // that ended between the call and here count as ended.
    for (auto it = waiting.begin(); it != waiting.end();) {
        const QString status = CommandJobs::job(m_database, *it).value(QStringLiteral("status")).toString();
        it = status == CommandJobs::running || status == CommandJobs::queued ? std::next(it) : waiting.erase(it);
    }
    if (!waiting.isEmpty()) {
        job.held = calls;
        job.heldOutcome = outcome;
        job.waitingJobs = waiting;
        attempt(taskId, "wait", [&] {
            AgentTasks::recordEvent(m_database, taskId, QStringLiteral("tool.waiting"), {{QStringLiteral("jobIds"), QStringList(waiting.values())}});
        });
        return false;
    }
    return deliver(taskId, job, outcome, calls);
}

void TaskRunner::jobFinished(const QString &jobId)
{
    for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it) {
        Job &job = it.value();
        if (!job.waitingJobs.remove(jobId) || !job.waitingJobs.isEmpty() || !job.heldOutcome) {
            continue;
        }
        const QString taskId = it.key();
        // The results the model gets carry each job's final outcome.
        QList<Job::Delivered> calls = std::exchange(job.held, {});
        const TaskModel::Outcome outcome = *std::exchange(job.heldOutcome, std::nullopt);
        for (Job::Delivered &call : calls) {
            const QString id = call.result.value(QStringLiteral("result")).toMap().value(QStringLiteral("jobId")).toString();
            if (!id.isEmpty()) {
                attempt(taskId, "job result", [&] {
                    call.result.insert(QStringLiteral("result"), ExecutionTools::compact(CommandJobs::job(m_database, id)));
                });
            }
        }
        const auto task = AgentTasks::taskById(m_database, taskId);
        if (!task || statusOf(*task) != TaskLifecycle::running) {
            abortJob(taskId);
        } else if (deliver(taskId, job, outcome, calls)) {
            if (m_draining) {
                checkpointJob(taskId);
            } else {
                sendRound(taskId);
            }
        }
        emit taskChanged(taskId);
        return; // m_jobs may have changed
    }
}

bool TaskRunner::deliver(const QString &taskId, Job &job, const TaskModel::Outcome &outcome, const QList<Job::Delivered> &calls)
{
    QJsonArray callItems;
    QJsonArray outputItems;
    QJsonArray chatCalls;
    for (const Job::Delivered &call : calls) {
        // The model sees the full output; the record keeps a summary and hash.
        QVariantMap sent = call.result;
        sent.insert(QStringLiteral("callId"), call.callId);
        QString serialized = JsonValues::toJsonString(sent);
        if (serialized.size() > 60000) {
            serialized = serialized.left(60000) + QStringLiteral("...[truncated by Archivist]");
        }

        if (job.chatCompletions) {
            chatCalls.append(QJsonObject{
                {QStringLiteral("id"), call.callId},
                {QStringLiteral("type"), QStringLiteral("function")},
                {QStringLiteral("function"), QJsonObject{{QStringLiteral("name"), call.name}, {QStringLiteral("arguments"), call.arguments}}},
            });
            outputItems.append(QJsonObject{
                {QStringLiteral("role"), QStringLiteral("tool")},
                {QStringLiteral("tool_call_id"), call.callId},
                {QStringLiteral("content"), serialized},
            });
        } else {
            callItems.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function_call")},
                {QStringLiteral("call_id"), call.callId},
                {QStringLiteral("name"), call.name},
                {QStringLiteral("arguments"), call.arguments},
            });
            outputItems.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function_call_output")},
                {QStringLiteral("call_id"), call.callId},
                {QStringLiteral("output"), serialized},
            });
        }
    }

    if (job.chatCompletions) {
        QJsonArray messages = job.body.value(QStringLiteral("messages")).toArray();
        QJsonObject assistant{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("tool_calls"), chatCalls}};
        assistant.insert(QStringLiteral("content"), outcome.text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(outcome.text));
        messages.append(assistant);
        for (const QJsonValue &item : outputItems) {
            messages.append(item);
        }
        job.body.insert(QStringLiteral("messages"), messages);
    } else {
        QJsonArray items = job.body.value(QStringLiteral("input")).toArray();
        if (!outcome.outputItems.isEmpty()) {
            // Exactly what the provider sent, so a reasoning model keeps
            // the thinking behind its calls (nothing is stored there).
            for (const QJsonValue &item : outcome.outputItems) {
                items.append(item);
            }
        } else {
            if (!outcome.text.trimmed().isEmpty()) {
                items.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), outcome.text}});
            }
            for (const QJsonValue &item : callItems) {
                items.append(item);
            }
        }
        for (const QJsonValue &item : outputItems) {
            items.append(item);
        }
        job.body.insert(QStringLiteral("input"), items);
    }

    // A worktree started this round changes what the task may do (edits
    // and commits there): the next round offers the tools as they are now.
    for (const Job::Delivered &call : calls) {
        if (call.name == QStringLiteral("worktree_start") && call.result.value(QStringLiteral("ok")).toBool()) {
            attempt(taskId, "refresh tools", [&] {
                const auto task = AgentTasks::taskById(m_database, taskId);
                if (task) {
                    job.body.insert(QStringLiteral("tools"), TaskPrompt::providerTools(TaskExecutor::toolsFor(m_database, *task), job.chatCompletions));
                }
            });
            break;
        }
    }

    ++job.toolRounds;
    job.finalRound = job.toolRounds >= m_policy.maxToolRounds;
    return true;
}

void TaskRunner::answer(const QString &taskId, const TaskModel::Outcome &outcome)
{
    // Work it delegated is still out (a delegation made in an earlier turn):
    // wait for it instead of answering without it.
    bool parked = false;
    attempt(taskId, "park", [&] {
        const auto task = AgentTasks::taskById(m_database, taskId);
        if (task && statusOf(*task) == TaskLifecycle::running) {
            const QVariantList children = AgentTasks::childTasks(m_database, taskId);
            for (const QVariant &child : children) {
                if (!TaskLifecycle::isTerminal(child.toMap().value(QStringLiteral("status")).toString())) {
                    AgentTasks::awaitDelegates(m_database, taskId);
                    parked = true;
                    break;
                }
            }
        }
    });
    if (parked) {
        return;
    }

    QString reason;
    const auto result = TaskPrompt::parseResult(outcome.text, &reason);
    bool submitted = false;
    if (result) {
        try {
            AgentTasks::submitResult(m_database, taskId, *result);
            submitted = true;
        } catch (const CoreError &error) {
            reason = error.message();
        }
    }
    if (!submitted) {
        rememberError(taskId, reason);
        attempt(taskId, "fail", [&] {
            AgentTasks::failAttempt(m_database, taskId, QStringLiteral("invalid_result"), reason);
        });
    }
}
