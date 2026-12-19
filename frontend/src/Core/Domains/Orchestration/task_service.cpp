#include "task_service.h"

#include "task_runner.h"
#include "Core/Domains/Models/model_catalog_cache.h"

#include <QDebug>
#include <QNetworkAccessManager>

class TaskServiceWorker final : public QObject
{
    Q_OBJECT

public:
    explicit TaskServiceWorker(QString databasePath)
        : m_databasePath(std::move(databasePath))
    {
    }

    void open()
    {
        m_database.open(m_databasePath);
        m_network = new QNetworkAccessManager(this);
        QNetworkAccessManager *network = m_network;
        const QString path = m_databasePath;
        m_runner = new TaskRunner(
            m_database,
            [network, path]() { return std::make_unique<ProviderTaskModel>(network, path); },
            ModelCatalogCache::cachePathForDatabase(m_databasePath),
            TaskRunner::Policy{},
            this
        );
        connect(m_runner, &TaskRunner::taskChanged, this, &TaskServiceWorker::taskChanged);
        const int recovered = m_runner->recover();
        if (recovered > 0) {
            qInfo().noquote() << "[Tasks] Recovered" << recovered << "interrupted task(s).";
        }
        m_runner->start();
    }

    void close()
    {
        if (m_runner) {
            m_runner->stop();
            delete m_runner;
            m_runner = nullptr;
        }
        m_database.close();
    }

    void wake()
    {
        if (m_runner) {
            m_runner->wake();
        }
    }

signals:
    void taskChanged(const QString &taskId);

private:
    QString m_databasePath;
    CoreDatabase m_database;
    QNetworkAccessManager *m_network = nullptr;
    TaskRunner *m_runner = nullptr;
};

TaskService::TaskService(QObject *parent)
    : QObject(parent)
{
}

TaskService::~TaskService()
{
    stop();
}

bool TaskService::start(const QString &databasePath)
{
    if (m_ready) {
        return true;
    }

    auto *worker = new TaskServiceWorker(databasePath);
    worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &TaskServiceWorker::taskChanged, this, &TaskService::taskChanged);
    m_thread.setObjectName(QStringLiteral("ArchivistTasks"));
    m_thread.start(QThread::LowPriority);
    m_worker = worker;

    bool opened = false;
    QMetaObject::invokeMethod(
        worker,
        [worker, &opened]() {
            try {
                worker->open();
                opened = true;
            } catch (const std::exception &error) {
                qWarning().noquote() << "[Tasks] Runner unavailable:" << error.what();
            }
        },
        Qt::BlockingQueuedConnection
    );

    if (!opened) {
        stop();
        return false;
    }

    m_ready = true;
    return true;
}

void TaskService::stop()
{
    if (m_thread.isRunning()) {
        if (TaskServiceWorker *worker = m_worker) {
            QMetaObject::invokeMethod(worker, [worker]() { worker->close(); }, Qt::BlockingQueuedConnection);
        }
        m_thread.quit();
        m_thread.wait();
    }
    m_ready = false;
}

void TaskService::wake()
{
    if (TaskServiceWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker]() { worker->wake(); });
    }
}

#include "task_service.moc"
