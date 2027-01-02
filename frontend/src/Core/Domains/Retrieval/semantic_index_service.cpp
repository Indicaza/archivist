#include "semantic_index_service.h"

#include "embedding_index.h"
#include "embedding_indexer.h"
#include "embedding_settings.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Spending/background_settings.h"
#include "Core/Domains/Spending/spending_ledger.h"

#include <QCryptographicHash>

#include <QDebug>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QSet>
#include <QTimer>

namespace Retrieval
{
namespace
{
// The OpenAI key and base URL, re-read at most once a minute. Every batch
// needs them, and reading the Keychain for each one is needless (and on
// macOS can mean a permission prompt per read for unsigned dev builds).
// Used on the embeddings thread only.
class CachedOpenAIConfig
{
public:
    explicit CachedOpenAIConfig(QString databasePath)
        : m_databasePath(std::move(databasePath))
    {
    }

    AIProvider::OpenAIConfig get()
    {
        if (!m_readAt.isValid() || m_readAt.elapsed() > 60 * 1000) {
            m_config = embeddingConnection(currentEmbeddingConfig(), m_databasePath);
            m_readAt.start();
        }

        return m_config;
    }

    void invalidate() { m_readAt.invalidate(); }

private:
    QString m_databasePath;
    AIProvider::OpenAIConfig m_config;
    QElapsedTimer m_readAt;
};
}

// Lives on the embeddings thread.
class SemanticIndexWorker final : public QObject
{
    Q_OBJECT

public:
    explicit SemanticIndexWorker(QString databasePath)
        : m_databasePath(std::move(databasePath))
    {
    }

    void open()
    {
        m_database.open(m_databasePath);
        m_database.setBusyTimeout(CoreDatabase::backgroundBusyTimeoutMs);
        m_network = new QNetworkAccessManager(this);
        m_providerConfig = std::make_shared<CachedOpenAIConfig>(m_databasePath);
        QNetworkAccessManager *network = m_network;
        const std::shared_ptr<CachedOpenAIConfig> providerConfig = m_providerConfig;
        m_indexer = new EmbeddingIndexer(m_database, [network, providerConfig]() -> std::unique_ptr<EmbeddingClient> {
            return std::make_unique<OpenAIEmbeddingClient>(network, [providerConfig]() { return providerConfig->get(); });
        }, policyFromSettings(), currentEmbeddingConfig(), this);
        // A fingerprint of the key, never the key: lets a job paused for a
        // missing or refused key go on once it is added or changed.
        const bool local = currentEmbeddingConfig().provider == localEmbeddingProvider;
        m_indexer->setCredentialProbe([providerConfig, local]() -> QString {
            if (local) {
                return QStringLiteral("local");
            }
            providerConfig->invalidate();
            const QString key = providerConfig->get().apiKey;
            return key.isEmpty() ? QString()
                                 : QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
        });
        connect(m_indexer, &EmbeddingIndexer::libraryChanged, this, &SemanticIndexWorker::queueStatus);
        connect(m_indexer, &EmbeddingIndexer::libraryCompleted, this, &SemanticIndexWorker::libraryIndexed);

        m_statusTimer = new QTimer(this);
        m_statusTimer->setSingleShot(true);
        m_statusTimer->setInterval(200);
        connect(m_statusTimer, &QTimer::timeout, this, &SemanticIndexWorker::publishStatus);

        // Files change in many ways (scans, saves, AI edits, git); a cheap
        // periodic sync catches anything no signal reported.
        m_syncTimer = new QTimer(this);
        m_syncTimer->setInterval(90 * 1000);
        connect(m_syncTimer, &QTimer::timeout, this, [this]() { guard([this]() { m_indexer->syncAll(); }); });
        m_syncTimer->start();

        guard([this]() { m_indexer->recover(); });

        for (const QString &libraryId : EmbeddingIndex::enabledLibraries(m_database)) {
            queueStatus(libraryId);
        }
    }

    void close()
    {
        delete m_indexer;
        m_indexer = nullptr;
        m_database.close();
    }

    void enable(const QString &libraryId, const EmbeddingIndexer::Authorizer &authorized = {})
    {
        m_providerConfig->invalidate();
        guard([&]() { m_indexer->enable(libraryId, authorized); });
        queueStatus(libraryId);
    }
    void disable(const QString &libraryId) { guard([&]() { m_indexer->disable(libraryId); }); queueStatus(libraryId); }
    void pause(const QString &libraryId) { guard([&]() { m_indexer->pause(libraryId); }); queueStatus(libraryId); }
    void resume(const QString &libraryId)
    {
        m_providerConfig->invalidate(); // the user may have just added or fixed the key
        guard([&]() { m_indexer->resume(libraryId); });
        queueStatus(libraryId);
    }
    void cancel(const QString &libraryId) { guard([&]() { m_indexer->cancel(libraryId); }); queueStatus(libraryId); }
    void retrySkipped(const QString &libraryId) { guard([&]() { m_indexer->retrySkipped(libraryId); }); queueStatus(libraryId); }
    void setInteractiveBusy(bool busy)
    {
        m_interactiveBusy = busy;
        guard([&]() { m_indexer->setInteractiveBusy(busy); });
    }
    // Background Activity > Settings changed: concurrency, batch size and
    // yielding apply to the next request.
    void applySettings()
    {
        guard([&]() { m_indexer->setPolicy(policyFromSettings()); });
    }
    void sync(const QString &libraryId) { guard([&]() { m_indexer->sync(libraryId); }); }
    void refresh(const QString &libraryId) { queueStatus(libraryId); }
    // Settings > Embeddings, on this thread's connection.
    QVariantMap storedEmbeddingSettings() { return EmbeddingSettings::load(m_database).toVariant(); }
    QVariantMap saveEmbeddingSettings(const QVariantMap &input) { return EmbeddingSettings::save(m_database, input); }

    void setMemoryConsent(const QString &libraryId, bool granted)
    {
        guard([&]() {
            const EmbeddingConfig &config = m_indexer->config();
            EmbeddingIndex::setConsent(m_database, libraryId, EmbeddingIndex::SourceClass::memories, config.destination, granted);
            if (!granted) {
                // Withdrawn: what was indexed goes now, not on the next pass.
                EmbeddingIndex::removeStaleLibrarySources(m_database, libraryId, config);
                EmbeddingIndex::collectGarbage(m_database, config);
            }
            m_indexer->sync(libraryId);
        });
        queueStatus(libraryId);
    }

signals:
    void status(const QString &libraryId, const QVariantMap &status);
    void libraryIndexed(const QString &libraryId);

private:
    IndexerPolicy policyFromSettings()
    {
        IndexerPolicy policy;
        try {
            const BackgroundSettings::Settings settings = BackgroundSettings::load(m_database);
            policy.maxConcurrentRequests = std::max(1, settings.embeddingConcurrency);
            policy.batchSize = std::max(1, settings.embeddingBatchSize);
            policy.yieldToChat = settings.yieldToChat;
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Embeddings] Background settings unreadable; using defaults:" << error.what();
        }
        return policy;
    }

    template<typename Work>
    void guard(Work &&work)
    {
        try {
            work();
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Embeddings]" << error.what();
        }
    }

    void queueStatus(const QString &libraryId)
    {
        if (!libraryId.isEmpty()) {
            m_pendingStatus.insert(libraryId);

            if (!m_statusTimer->isActive()) {
                m_statusTimer->start();
            }
        }
    }

    void publishStatus()
    {
        const QSet<QString> pending = std::exchange(m_pendingStatus, {});
        const EmbeddingConfig &config = m_indexer->config();
        // A model on this computer needs no key.
        const bool keyConfigured = config.provider == localEmbeddingProvider || !m_providerConfig->get().apiKey.isEmpty();

        for (const QString &libraryId : pending) {
            try {
                QVariantMap value = EmbeddingIndex::libraryStatus(m_database, libraryId, config);
                value.insert(QStringLiteral("keyConfigured"), keyConfigured);
                const EmbeddingIndex::Allowed allowed = EmbeddingIndex::allowedSources(m_database, libraryId, config);
                value.insert(QStringLiteral("memoriesIncluded"), allowed.memories);
                value.insert(QStringLiteral("memoryConsent"),
                             config.staysOnDevice() || EmbeddingIndex::hasConsent(m_database, libraryId, EmbeddingIndex::SourceClass::memories, config.destination));
                value.insert(QStringLiteral("tokensUsedToday"), EmbeddingIndex::tokensUsedOn(m_database, QDateTime::currentDateTimeUtc()));
                value.insert(QStringLiteral("requestInFlight"), m_indexer->requestInFlight(libraryId));
                value.insert(QStringLiteral("waitingForChat"), m_interactiveBusy && m_indexer->policy().yieldToChat);
                value.insert(QStringLiteral("spending"), SpendingLedger::libraryOverview(m_database, libraryId, QDateTime::currentDateTimeUtc())
                                                             .value(SpendingLedger::Purpose::embeddings));
                if (m_indexer->requestInFlight(libraryId) && value.value(QStringLiteral("lifecycle")).toString() == QStringLiteral("preparing")) {
                    value.insert(QStringLiteral("lifecycle"), QStringLiteral("running"));
                }
                emit status(libraryId, value);
            } catch (const std::exception &error) {
                qWarning().noquote() << "[Embeddings] Status failed:" << error.what();
            }
        }
    }

    QString m_databasePath;
    CoreDatabase m_database;
    QNetworkAccessManager *m_network = nullptr;
    std::shared_ptr<CachedOpenAIConfig> m_providerConfig;
    EmbeddingIndexer *m_indexer = nullptr;
    QTimer *m_statusTimer = nullptr;
    QTimer *m_syncTimer = nullptr;
    QSet<QString> m_pendingStatus;
    bool m_interactiveBusy = false;
};

SemanticIndexService::SemanticIndexService(QObject *parent)
    : QObject(parent)
{
}

SemanticIndexService::~SemanticIndexService()
{
    stop();
}

QString SemanticIndexService::model() const
{
    return currentEmbeddingConfig().model;
}

QString SemanticIndexService::provider() const
{
    return currentEmbeddingConfig().provider;
}

QString SemanticIndexService::destination() const
{
    return currentEmbeddingConfig().destination;
}

QString SemanticIndexService::destinationLabel() const
{
    const EmbeddingConfig config = currentEmbeddingConfig();
    if (config.staysOnDevice()) {
        return QStringLiteral("a model on this computer");
    }
    if (config.destination == QStringLiteral("openai")) {
        return QStringLiteral("OpenAI");
    }
    const QString host = config.destination.section(QLatin1Char('@'), 1);
    return host.isEmpty() ? config.destination : host;
}

bool SemanticIndexService::staysOnDevice() const
{
    return currentEmbeddingConfig().staysOnDevice();
}

void SemanticIndexService::setInteractiveBusy(bool busy)
{
    if (SemanticIndexWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, busy]() { worker->setInteractiveBusy(busy); });
    }
}

void SemanticIndexService::applyBackgroundSettings()
{
    if (SemanticIndexWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker]() { worker->applySettings(); });
    }
}

void SemanticIndexService::setMemoryConsent(const QString &libraryId, bool granted)
{
    if (SemanticIndexWorker *worker = m_worker; worker && !libraryId.isEmpty()) {
        QMetaObject::invokeMethod(worker, [worker, libraryId, granted]() { worker->setMemoryConsent(libraryId, granted); });
    }
}

QVariantMap SemanticIndexService::embeddingSettings()
{
    QVariantMap stored = EmbeddingSettings::applied().toVariant();
    if (SemanticIndexWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, &stored]() {
            try {
                stored = worker->storedEmbeddingSettings();
            } catch (const std::exception &error) {
                qWarning().noquote() << "[Embeddings] Settings unreadable:" << error.what();
            }
        }, Qt::BlockingQueuedConnection);
    }
    EmbeddingSettings::Settings chosen;
    chosen.provider = stored.value(QStringLiteral("provider")).toString();
    chosen.localUrl = stored.value(QStringLiteral("localUrl")).toString();
    chosen.model = stored.value(QStringLiteral("model")).toString();
    chosen.dimensions = stored.value(QStringLiteral("dimensions")).toInt();
    const EmbeddingConfig next = EmbeddingSettings::configFor(chosen);
    const EmbeddingConfig running = currentEmbeddingConfig();
    const bool overrides = EmbeddingSettings::environmentOverrides();
    return {{QStringLiteral("stored"), stored},
            {QStringLiteral("running"), QVariantMap{{QStringLiteral("provider"), running.provider},
                                                    {QStringLiteral("model"), running.model},
                                                    {QStringLiteral("dimensions"), running.dimensions},
                                                    {QStringLiteral("destination"), running.destination},
                                                    {QStringLiteral("prefixed"), !running.documentPrefix.isEmpty() || !running.queryPrefix.isEmpty()}}},
            {QStringLiteral("environmentOverrides"), overrides},
            {QStringLiteral("pendingRestart"), !overrides && !(next == running && next.destination == running.destination)}};
}

QVariantMap SemanticIndexService::saveEmbeddingSettings(const QVariantMap &input)
{
    QVariantMap result{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Semantic indexing isn't running.")}};
    if (SemanticIndexWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, &input, &result]() {
            try {
                result = worker->saveEmbeddingSettings(input);
            } catch (const std::exception &error) {
                result = {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QString::fromUtf8(error.what())}};
            }
        }, Qt::BlockingQueuedConnection);
    }
    return result;
}

bool SemanticIndexService::start(const QString &databasePath)
{
    if (m_ready) {
        return true;
    }

    m_databasePath = databasePath;
    auto *worker = new SemanticIndexWorker(databasePath);
    worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &SemanticIndexWorker::status, this, &SemanticIndexService::onStatus);
    connect(worker, &SemanticIndexWorker::libraryIndexed, this, &SemanticIndexService::libraryIndexed);
    m_thread.setObjectName(QStringLiteral("ArchivistEmbeddings"));
    m_thread.start(QThread::LowPriority);
    m_worker = worker;
    bool opened = false;
    QMetaObject::invokeMethod(worker, [worker, &opened]() {
        try {
            worker->open();
            opened = true;
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Embeddings] Semantic indexing unavailable:" << error.what();
        }
    }, Qt::BlockingQueuedConnection);

    if (!opened) {
        stop();
        return false;
    }

    m_ready = true;
    emit readyChanged();
    return true;
}

void SemanticIndexService::stop()
{
    if (!m_thread.isRunning()) {
        return;
    }

    if (m_worker) {
        SemanticIndexWorker *worker = m_worker;
        QMetaObject::invokeMethod(worker, [worker]() { worker->close(); }, Qt::BlockingQueuedConnection);
    }

    m_thread.quit();
    m_thread.wait();

    if (m_ready) {
        m_ready = false;
        emit readyChanged();
    }
}

QVariantMap SemanticIndexService::status(const QString &libraryId)
{
    if (!m_status.contains(libraryId)) {
        refresh(libraryId);
    }

    return m_status.value(libraryId);
}

void SemanticIndexService::onStatus(const QString &libraryId, const QVariantMap &status)
{
    m_status.insert(libraryId, status);
    ++m_revision;
    emit statusChanged(libraryId);
}

#define SEMANTIC_FORWARD(method)                                                                   \
    void SemanticIndexService::method(const QString &libraryId)                                    \
    {                                                                                              \
        if (SemanticIndexWorker *worker = m_worker; worker && !libraryId.isEmpty()) {              \
            QMetaObject::invokeMethod(worker, [worker, libraryId]() { worker->method(libraryId); }); \
        }                                                                                          \
    }

void SemanticIndexService::enableAuthorized(const QString &libraryId, std::function<bool(CoreDatabase &database, const QString &destination)> authorized)
{
    if (SemanticIndexWorker *worker = m_worker; worker && !libraryId.isEmpty()) {
        QMetaObject::invokeMethod(worker, [worker, libraryId, authorized = std::move(authorized)]() { worker->enable(libraryId, authorized); });
    }
}

SEMANTIC_FORWARD(refresh)
SEMANTIC_FORWARD(enable)
SEMANTIC_FORWARD(disable)
SEMANTIC_FORWARD(pause)
SEMANTIC_FORWARD(resume)
SEMANTIC_FORWARD(cancel)
SEMANTIC_FORWARD(sync)
SEMANTIC_FORWARD(retrySkipped)

#undef SEMANTIC_FORWARD
}

#include "semantic_index_service.moc"
