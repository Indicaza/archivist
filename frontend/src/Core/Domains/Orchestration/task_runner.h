#pragma once

#include "task_model.h"
#include "Core/Database/core_database.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <functional>
#include <memory>

// Runs queued tasks (agent_tasks.h) with their pinned Agent.
//
// Each round: claim a queued task (start() is a compare-and-set), price the
// request, reserve its most it can cost, send the assignment to the model,
// settle what it cost, then submit the parsed Result v1, or count a failed
// attempt with the reason saved for the next try.
//
// The runner watches the tasks it is running: when one stops being running
// (a person paused, cancelled or redirected it), the request in flight is
// aborted at once and its reservation charged as an estimate. It never sends
// a paid request at an unknown price or past the task's cap; those tasks wait
// for a person instead.
//
// One round per task for now: no tools, so nothing it does touches files.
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
    };

    using ModelFactory = std::function<std::unique_ptr<TaskModel>()>;

    TaskRunner(CoreDatabase &database, ModelFactory models, QString modelCachePath, Policy policy, QObject *parent = nullptr);
    ~TaskRunner() override;

    // Settles tasks a previous process left running. Call once before start().
    int recover();
    // Polls every pollMs; tick() also runs on wake().
    void start();
    void stop();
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
    };

    void launch(const QString &taskId);
    void finishRound(const QString &taskId, const TaskModel::Outcome &outcome, qint64 promptTokens, const QString &provider, const QString &model);
    void abortJob(const QString &taskId);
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
};
