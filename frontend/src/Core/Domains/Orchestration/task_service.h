#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>

class TaskServiceWorker;

// The app's handle on the task runner: a TaskRunner on its own
// "ArchivistTasks" thread with its own database connection and network
// manager. Starting it settles tasks a previous process left running, then
// runs queued tasks; nothing about it depends on a Chat, panel or window.
class TaskService final : public QObject
{
    Q_OBJECT

public:
    explicit TaskService(QObject *parent = nullptr);
    ~TaskService() override;

    bool start(const QString &databasePath);
    void stop();
    [[nodiscard]] bool ready() const { return m_ready; }
    // Look at the queue now (after creating, resuming or answering a task).
    void wake();

signals:
    // On the thread that owns the service.
    void taskChanged(const QString &taskId);

private:
    QThread m_thread;
    QPointer<TaskServiceWorker> m_worker;
    bool m_ready = false;
};
