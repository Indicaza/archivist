#include "task_runner.h"

#include "agent_tasks.h"
#include "task_lifecycle.h"
#include "task_pricing.h"
#include "task_prompt.h"
#include "Core/Domains/Context/token_estimator.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QDebug>

namespace
{
QString statusOf(const QVariantMap &task)
{
    return task.value(QStringLiteral("status")).toString();
}
}

TaskRunner::TaskRunner(CoreDatabase &database, ModelFactory models, QString modelCachePath, Policy policy, QObject *parent)
    : QObject(parent)
    , m_database(database)
    , m_models(std::move(models))
    , m_modelCachePath(std::move(modelCachePath))
    , m_policy(policy)
{
    m_timer.setInterval(m_policy.pollMs);
    connect(&m_timer, &QTimer::timeout, this, &TaskRunner::tick);
}

TaskRunner::~TaskRunner()
{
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
    attempt(QString(), "recover", [&] { moved = AgentTasks::recoverInterrupted(m_database); });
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

    try {
        const auto queued = m_database
                                .prepare(QStringLiteral("SELECT id FROM agent_tasks WHERE status = 'queued' "
                                                        "ORDER BY created_at ASC, rowid ASC LIMIT 64"))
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

    const QVariantMap generation = definition.value(QStringLiteral("generation")).toMap();
    const QString provider = generation.value(QStringLiteral("provider")).toString();
    const QString model = generation.value(QStringLiteral("model")).toString();

    const auto price = TaskPricing::priceFor(provider, model, m_modelCachePath);
    if (!price) {
        attempt(taskId, "hold", [&] {
            AgentTasks::requestInput(
                m_database,
                taskId,
                QStringLiteral("Archivist doesn't know what %1 costs, so it won't send this paid request. "
                               "Choose a local model or a priced one for this Agent, then resume.")
                    .arg(model),
                QStringLiteral("price_unknown")
            );
        });
        emit taskChanged(taskId);
        return;
    }

    const bool chatCompletions = provider == QStringLiteral("local");
    QJsonObject body = TaskPrompt::requestBody(definition, task, chatCompletions);
    const QString outputKey = chatCompletions ? QStringLiteral("max_tokens") : QStringLiteral("max_output_tokens");
    if (!body.contains(outputKey)) {
        body.insert(outputKey, m_policy.defaultMaxOutputTokens);
    }
    const qint64 maxOutput = body.value(outputKey).toInteger();
    const Context::CharacterEstimator estimator;
    const qint64 promptTokens =
        estimator.count(TaskPrompt::instructions(definition)) + estimator.count(TaskPrompt::input(task));
    const qint64 ceiling = TaskPricing::ceiling(*price, promptTokens, maxOutput);

    Job job;
    try {
        const QVariantMap reservation = AgentTasks::reserve(m_database, taskId, ceiling);
        job.reservationId = reservation.value(QStringLiteral("reservationId")).toString();
        job.reservedMicros = ceiling;
    } catch (const CoreError &error) {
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
    m_jobs.insert(taskId, std::move(job));

    modelHandle->send(provider, body, [this, taskId, promptTokens, provider, model](const TaskModel::Outcome &outcome) {
        // Deferred: the model may answer synchronously, inside send().
        QMetaObject::invokeMethod(
            this,
            [this, taskId, outcome, promptTokens, provider, model]() {
                finishRound(taskId, outcome, promptTokens, provider, model);
            },
            Qt::QueuedConnection
        );
    });
}

void TaskRunner::finishRound(
    const QString &taskId,
    const TaskModel::Outcome &outcome,
    qint64 promptTokens,
    const QString &provider,
    const QString &model
)
{
    if (!m_jobs.contains(taskId)) {
        return; // aborted meanwhile
    }

    // finishRound runs queued, after the model's own handler returned, so
    // the model can be destroyed here.
    Job job = m_jobs.take(taskId);

    const auto price = TaskPricing::priceFor(provider, model, m_modelCachePath).value_or(TaskPricing::Price{});
    const Context::CharacterEstimator estimator;
    const bool reported = outcome.inputTokens >= 0 && outcome.outputTokens >= 0;
    const qint64 input = outcome.inputTokens >= 0 ? outcome.inputTokens : promptTokens;
    const qint64 output = outcome.outputTokens >= 0 ? outcome.outputTokens : estimator.count(outcome.text);

    // A request that failed before any output was most likely not billed.
    if (!outcome.ok && outcome.text.isEmpty() && !reported) {
        attempt(taskId, "release", [&] { AgentTasks::release(m_database, job.reservationId); });
    } else {
        attempt(taskId, "settle", [&] {
            AgentTasks::settle(
                m_database,
                job.reservationId,
                {{QStringLiteral("estimatedMicros"), TaskPricing::cost(price, input, output)},
                 {QStringLiteral("inputTokens"), input},
                 {QStringLiteral("outputTokens"), output},
                 {QStringLiteral("provider"), provider},
                 {QStringLiteral("model"), model}}
            );
        });
    }

    // Settling may have stopped it (over budget), or a person did.
    const auto task = AgentTasks::taskById(m_database, taskId);
    if (!task || statusOf(*task) != TaskLifecycle::running) {
        emit taskChanged(taskId);
        wake();
        return;
    }

    if (!outcome.ok) {
        rememberError(taskId, QStringLiteral("The model request failed: %1").arg(outcome.message));
        attempt(taskId, "fail", [&] {
            AgentTasks::failAttempt(m_database, taskId, QStringLiteral("provider_error"), outcome.message);
        });
    } else {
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

    emit taskChanged(taskId);
    wake();
}
