#pragma once

#include "task_model.h"
#include "Core/Database/core_database.h"

#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

// Runs queued tasks (agent_tasks.h) with their pinned Agent.
//
// A turn is one start of a task: an attempt, or a continuation after the
// work it delegated finished. Each round of a turn: price the request,
// reserve the most it can cost, send it, settle what it cost. When the model
// asks for tools, the executor runs them within the task's grants
// (task_executor.h) and the next round carries the results; when it
// answers, the parsed Result v1 is submitted, or a failed attempt is counted
// with the reason saved for the next try. Rounds per turn are capped; the
// last one is sent without tools so the model has to answer.
//
// Waiting costs nothing: a turn that delegated work ends as soon as the
// delegation is recorded, and the task parks (awaitDelegates) until the last
// sub-task finishes, which queues it for a continuation that sees the
// results. Harness review gates are reconciled every tick (harness_runs.h).
// A round that started commands (run_command) holds the turn, with no model
// request, until those jobs end: CommandJobs' completion event resumes it,
// and the round's results carry each job's final outcome.
//
// The runner watches the tasks it is running: when one stops being running
// (a person paused, cancelled or redirected it), the request in flight is
// aborted at once and its reservation charged as an estimate. It never sends
// a paid request at an unknown price or past the task's cap; those tasks wait
// for a person instead.
//
// Lives on one thread with its own database connection (TaskService).
class TaskRunner final : public QObject
{
    Q_OBJECT

public:
    struct Policy
    {
        // Tasks running at once. Chat replies don't count against it.
        int concurrency = 2;
        int pollMs = 1000;
        // Output cap for a round when the Agent sets none, so every
        // request has a price ceiling.
        int defaultMaxOutputTokens = 4096;
        // Rounds with tools in one turn; one more round without tools
        // follows so the model answers instead of failing.
        int maxToolRounds = 6;
        // Only this harness run's tasks: claimed, reviewed and recovered
        // (an experiment never touches other work in the profile). Empty:
        // every task, as the app runs.
        QString harnessRunId;
        // Providers this runner may send requests to; empty: any. Checked
        // against the pinned version's provider before every turn, so a
        // local-only runner can't inherit a paid provider's credentials.
        QStringList allowedProviders;
    };

    // How stopping treats work in flight.
    enum class Shutdown
    {
        // Cancel running tasks (and their sub-tasks) now.
        Immediate,
        // Abort requests in flight and suspend the tasks: they continue the
        // same attempt on the next start, and completed tool calls and
        // delegations stay recorded.
        Checkpoint,
        // Claim nothing new, let requests in flight finish (up to graceMs),
        // keep what they produced, then checkpoint the rest.
        Graceful,
    };

    using ModelFactory = std::function<std::unique_ptr<TaskModel>()>;

    TaskRunner(CoreDatabase &database, ModelFactory models, QString modelCachePath, Policy policy, QObject *parent = nullptr);
    ~TaskRunner() override;

    // Settles tasks a previous process left running. Call once before start().
    int recover();
    // Polls every pollMs; tick() also runs on wake().
    void start();
    // stop() leaves running tasks running, as a crash would: the next
    // start's recover() requeues them and counts the attempt. Prefer
    // shutdown() for a deliberate stop.
    void stop();
    void shutdown(Shutdown strategy, int graceMs = 0);
    void wake();
    // Supervise running rounds, then claim queued tasks up to concurrency.
    void tick();

    [[nodiscard]] int activeCount() const { return int(m_jobs.size()); }

signals:
    void taskChanged(const QString &taskId);

private:
    struct Job
    {
        // Shared only so the job can live in a QHash; one owner at a time.
        std::shared_ptr<TaskModel> model;
        QString reservationId;
        qint64 reservedMicros = 0;
        // The turn: its request grows by each round's tool calls and results.
        QString provider;
        QString modelName;
        bool chatCompletions = false;
        QJsonObject body;
        qint64 promptTokens = 0;
        // This round's prompt estimate: the whole request, tool results
        // included, which grows every round.
        qint64 roundPromptTokens = 0;
        int toolRounds = 0;
        bool finalRound = false;
        // A round held for its command jobs: its calls with their results,
        // the outcome that asked for them, and the jobs still running.
        struct Delivered
        {
            QString callId;
            QString name;
            QString arguments;
            QVariantMap result;
        };
        QList<Delivered> held;
        std::optional<TaskModel::Outcome> heldOutcome;
        QSet<QString> waitingJobs;
    };

    void launch(const QString &taskId);
    void sendRound(const QString &taskId);
    void finishRound(const QString &taskId, const TaskModel::Outcome &outcome);
    // Runs the round's tool calls and extends the request; false when the
    // turn ended (the task stopped running or parked for its delegates).
    bool runTools(const QString &taskId, Job &job, const TaskModel::Outcome &outcome);
    // Extends the request with a round's calls and results; true when the
    // turn goes on.
    bool deliver(const QString &taskId, Job &job, const TaskModel::Outcome &outcome, const QList<Job::Delivered> &calls);
    // A command job ended: a round held for it may go on.
    void jobFinished(const QString &jobId);
    void answer(const QString &taskId, const TaskModel::Outcome &outcome);
    void abortJob(const QString &taskId);
    void checkpointJob(const QString &taskId);
    void rememberError(const QString &taskId, const QString &message);
    // Runs `work`, logging a refusal instead of throwing out of the loop.
    template<typename Work>
    bool attempt(const QString &taskId, const char *what, Work &&work);

    CoreDatabase &m_database;
    ModelFactory m_models;
    QString m_modelCachePath;
    Policy m_policy;
    QTimer m_timer;
    QHash<QString, Job> m_jobs;
    bool m_ticking = false;
    bool m_draining = false;
    // Lets job threads reach this runner while it lives (and never after).
    struct JobRelay;
    std::shared_ptr<JobRelay> m_jobRelay;
};
