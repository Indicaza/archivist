#pragma once

#include "task_runner.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>

class TaskServiceWorker;

// The app's handle on the task runner: a TaskRunner on its own
// "ArchivistTasks" thread with its own database connection and network
// manager. Starting it settles tasks a previous process left running, then
// runs queued tasks; nothing about it depends on a Chat, panel or window.
//
// Stopping is a deliberate shutdown, never a crash: by default it drains
// for up to defaultGraceMs (no new work is claimed, requests in flight may
// finish and their tool calls run), then checkpoints whatever is still
// running, so the next start continues the same attempts instead of
// recovering them as interrupted. The app calls stop() when it quits.
class TaskService final : public QObject
{
    Q_OBJECT

public:
    explicit TaskService(QObject *parent = nullptr);
    ~TaskService() override;

    static constexpr int defaultGraceMs = 1500;

    // Before start(): the models the runner sends requests through (tests
    // and tools; the app uses the providers).
    void setModelFactory(TaskRunner::ModelFactory factory);
    bool start(const QString &databasePath);
    void stop(TaskRunner::Shutdown strategy = TaskRunner::Shutdown::Graceful, int graceMs = defaultGraceMs);
    [[nodiscard]] bool ready() const { return m_ready; }
    // Look at the queue now (after creating, resuming or answering a task).
    void wake();

signals:
    // On the thread that owns the service.
    void taskChanged(const QString &taskId);

private:
    QThread m_thread;
    QPointer<TaskServiceWorker> m_worker;
    TaskRunner::ModelFactory m_models;
    bool m_ready = false;
};
