#include "embedding_indexer.h"

#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Spending/spending_ledger.h"
#include "Core/Support/js_compat.h"
#include "Core/core_error.h"

#include <QDebug>
#include <QLocale>
#include <algorithm>
#include <cmath>

using namespace EmbeddingIndex;

namespace
{
const QString libraryScope = Retrieval::ScopeType::library;

QVariant null()
{
    return QVariant::fromValue(nullptr);
}

QString errorText(const std::exception &error)
{
    if (const auto *coreError = dynamic_cast<const CoreError *>(&error)) {
        return coreError->message();
    }

    return QString::fromUtf8(error.what());
}

// Keeps a finished client alive until the event loop is back at the top, so
// it is never destroyed from inside its own callback.
void retire(std::unique_ptr<Retrieval::EmbeddingClient> client, QObject *context)
{
    if (!client) {
        return;
    }

    std::shared_ptr<Retrieval::EmbeddingClient> holder(std::move(client));
    QTimer::singleShot(0, context, [holder]() {});
}

QString errorName(Retrieval::EmbeddingResult::Error error)
{
    using Error = Retrieval::EmbeddingResult::Error;

    switch (error) {
    case Error::None: return QStringLiteral("none");
    case Error::NotConfigured: return QStringLiteral("not-configured");
    case Error::Network: return QStringLiteral("network");
    case Error::RateLimited: return QStringLiteral("rate-limited");
    case Error::Server: return QStringLiteral("server");
    case Error::Unauthorized: return QStringLiteral("unauthorized");
    case Error::InvalidRequest: return QStringLiteral("invalid-request");
    case Error::InputRejected: return QStringLiteral("input-rejected");
    case Error::Malformed: return QStringLiteral("malformed");
    case Error::Configuration: return QStringLiteral("configuration");
    case Error::Cancelled: return QStringLiteral("cancelled");
    }

    return QStringLiteral("unknown");
}
}

namespace Retrieval
{
EmbeddingIndexer::EmbeddingIndexer(CoreDatabase &database, ClientFactory clientFactory, IndexerPolicy policy, EmbeddingConfig config, QObject *parent)
    : QObject(parent)
    , m_database(database)
    , m_clientFactory(std::move(clientFactory))
    , m_policy(policy)
    , m_config(std::move(config))
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &EmbeddingIndexer::tick);
}

EmbeddingIndexer::~EmbeddingIndexer()
{
    // Requests still out stay reserved in the ledger; the next start
    // commits them at their estimate (settleInterrupted).
    for (const auto &batch : std::as_const(m_active)) {
        if (batch->client) {
            batch->client->cancel();
        }
    }
}

void EmbeddingIndexer::setPolicy(const IndexerPolicy &policy)
{
    m_policy = policy;
    scheduleTick();
}

QString EmbeddingIndexer::providerLabel() const
{
    if (m_config.staysOnDevice()) {
        return QStringLiteral("The embedding model on this computer");
    }

    if (m_config.destination == QStringLiteral("openai")) {
        return QStringLiteral("OpenAI");
    }

    return QStringLiteral("The embedding server");
}

int EmbeddingIndexer::recover()
{
    const auto [recovered, settled] = m_database.transaction([this]() {
        const int jobs = recoverInterruptedJobs(m_database);
        const int reservations = SpendingLedger::settleInterrupted(m_database, now());
        // Before migration 44 a job paused itself at a per-job or daily
        // token cap. Spending is the ledger's decision now: such jobs go on
        // and stop again only where an allowance or limit says so.
        m_database
            .prepare(QStringLiteral("UPDATE embedding_jobs SET status = 'queued', pause_reason = NULL, error_message = NULL, next_attempt_at = NULL "
                                    "WHERE status = 'paused' AND pause_reason = 'budget'"))
            .run();
        return std::pair<int, int>{jobs, reservations};
    });

    if (recovered > 0) {
        qInfo() << "[Embeddings] Re-queued" << recovered << "indexing job(s) left running by a previous process.";
    }

    if (settled > 0) {
        qInfo() << "[Embeddings] Counted" << settled << "request(s) a previous process left in flight at their estimate.";
    }

    syncAll();
    scheduleTick();
    return recovered;
}

bool EmbeddingIndexer::enable(const QString &libraryId, const Authorizer &authorized)
{
    const bool granted = m_database.transaction([&]() {
        if (authorized && !authorized(m_database, m_config.destination)) {
            return false;
        }

        setLibraryEnabled(m_database, libraryId, true, m_config.destination);
        return true;
    });

    if (!granted) {
        qInfo().noquote() << "[Embeddings] Not enabled: the approval no longer covers this Library.";
        return false;
    }

    emit libraryChanged(libraryId);
    sync(libraryId);
    return true;
}

void EmbeddingIndexer::disable(const QString &libraryId)
{
    stopRequest(libraryId);
    m_suspects.remove(libraryId);
    m_database.transaction([&]() {
        if (const auto job = activeJob(m_database, libraryScope, libraryId)) {
            updateJob(m_database, job->value(QStringLiteral("id")).toString(), {
                {QStringLiteral("status"), JobStatus::cancelled},
                {QStringLiteral("completedAt"), JsCompat::isoTimestamp(now())},
                {QStringLiteral("errorMessage"), null()},
            });
        }

        setLibraryEnabled(m_database, libraryId, false);
        removeScope(m_database, libraryScope, libraryId);
        collectGarbage(m_database, m_config);
    });
    emit libraryChanged(libraryId);
    scheduleTick();
}

void EmbeddingIndexer::pause(const QString &libraryId)
{
    stopRequest(libraryId);
    m_database.transaction([&]() {
        setLibraryPaused(m_database, libraryId, true);

        if (const auto job = activeJob(m_database, libraryScope, libraryId)) {
            updateJob(m_database, job->value(QStringLiteral("id")).toString(), {
                {QStringLiteral("status"), JobStatus::paused},
                {QStringLiteral("pauseReason"), PauseReason::user},
                {QStringLiteral("nextAttemptAt"), null()},
            });
        }
    });
    emit libraryChanged(libraryId);
    scheduleTick();
}

void EmbeddingIndexer::resume(const QString &libraryId)
{
    if (!isLibraryEnabled(m_database, libraryId)) {
        return;
    }

    m_refusedCredential.remove(libraryId);
    m_database.transaction([&]() {
        setLibraryPaused(m_database, libraryId, false);
        const QVariantMap job = ensureJob(m_database, libraryScope, libraryId, m_config);
        // Only the job's state is reset. What it already spent stays in the
        // ledger and counts against the same allowance.
        updateJob(m_database, job.value(QStringLiteral("id")).toString(), {
            {QStringLiteral("status"), JobStatus::queued},
            {QStringLiteral("pauseReason"), null()},
            {QStringLiteral("errorMessage"), null()},
            {QStringLiteral("nextAttemptAt"), null()},
            {QStringLiteral("attemptCount"), 0},
        });
    });
    emit libraryChanged(libraryId);
    scheduleTick();
}

void EmbeddingIndexer::cancel(const QString &libraryId)
{
    stopRequest(libraryId);
    m_suspects.remove(libraryId);
    m_database.transaction([&]() {
        setLibraryPaused(m_database, libraryId, true);

        if (const auto job = activeJob(m_database, libraryScope, libraryId)) {
            updateJob(m_database, job->value(QStringLiteral("id")).toString(), {
                {QStringLiteral("status"), JobStatus::cancelled},
                {QStringLiteral("pauseReason"), null()},
                {QStringLiteral("nextAttemptAt"), null()},
                {QStringLiteral("completedAt"), JsCompat::isoTimestamp(now())},
            });
        }
    });
    emit libraryChanged(libraryId);
    scheduleTick();
}

void EmbeddingIndexer::retrySkipped(const QString &libraryId)
{
    const int cleared = m_database.transaction([&]() { return clearInputFailures(m_database, libraryId, m_config); });

    if (cleared > 0) {
        emit libraryChanged(libraryId);
        sync(libraryId);
    }
}

void EmbeddingIndexer::setInteractiveBusy(bool busy)
{
    if (m_interactiveBusy == busy) {
        return;
    }

    m_interactiveBusy = busy;

    if (!busy) {
        scheduleTick();
    }
}

void EmbeddingIndexer::resumeCredentialPauses()
{
    if (!m_credentialProbe) {
        return;
    }

    QString fingerprint;
    bool probed = false;

    for (const QString &libraryId : enabledLibraries(m_database)) {
        const auto job = activeJob(m_database, libraryScope, libraryId);

        if (!job || job->value(QStringLiteral("status")).toString() != JobStatus::paused) {
            continue;
        }

        const QString reason = job->value(QStringLiteral("pauseReason")).toString();

        if (reason != PauseReason::notConfigured && reason != PauseReason::unauthorized) {
            continue;
        }

        if (!probed) {
            fingerprint = m_credentialProbe();
            probed = true;
        }

        // A missing key that is now there, or a refused key that changed
        // (or whose refusal this process never saw: a restart tries once).
        const bool changed = reason == PauseReason::notConfigured
                                 ? !fingerprint.isEmpty()
                                 : (!fingerprint.isEmpty() && (!m_refusedCredential.contains(libraryId) || m_refusedCredential.value(libraryId) != fingerprint));

        if (changed) {
            qInfo().noquote() << "[Embeddings] The credential is available again; indexing goes on.";
            LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("credential-recovered"), {{QStringLiteral("reason"), reason}});
            resume(libraryId);
        }
    }
}

void EmbeddingIndexer::sync(const QString &libraryId)
{
    try {
        const QVariantMap settings = librarySettings(m_database, libraryId);

        if (!settings.value(QStringLiteral("enabled")).toBool() || !enabledLibraries(m_database).contains(libraryId)) {
            return; // not opted in, archived or deleted
        }

        bool changed = false;
        m_database.transaction([&]() {
            // Chunk deletions remove their source rows through a trigger; this
            // catches the rest (unavailable files, moved chunks) and then drops
            // vectors nothing points at any more. Both are index lookups.
            const int removed = removeStaleLibrarySources(m_database, libraryId, m_config);
            const int collected = collectGarbage(m_database, m_config);

            if (removed > 0 || collected > 0) {
                changed = true;
            }

            if (settings.value(QStringLiteral("paused")).toBool() || activeJob(m_database, libraryScope, libraryId)) {
                return;
            }

            if (pendingLibrarySummary(m_database, libraryId, m_config).items == 0) {
                return;
            }

            const auto latest = latestJob(m_database, libraryScope, libraryId);

            if (latest && latest->value(QStringLiteral("status")).toString() == JobStatus::failed) {
                const QDateTime failedAt = QDateTime::fromString(latest->value(QStringLiteral("completedAt")).toString(), Qt::ISODateWithMs);

                if (failedAt.isValid() && failedAt.msecsTo(now()) < m_policy.failedRetryDelayMs) {
                    return;
                }
            }

            ensureJob(m_database, libraryScope, libraryId, m_config);
            changed = true;
        });

        if (changed) {
            emit libraryChanged(libraryId);
            scheduleTick();
        }
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Embeddings] Sync failed for a Library:" << errorText(error);
    }
}

void EmbeddingIndexer::syncAll()
{
    try {
        resumeCredentialPauses();
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Embeddings] Credential check failed:" << errorText(error);
    }

    for (const QString &libraryId : enabledLibraries(m_database)) {
        sync(libraryId);
    }
}

bool EmbeddingIndexer::idle() const
{
    return m_active.isEmpty() && !m_timer.isActive() && !m_ticking;
}

void EmbeddingIndexer::scheduleTick(int delayMs)
{
    const int delay = std::max(0, delayMs);

    if (!m_timer.isActive() || m_timer.remainingTime() > delay) {
        m_timer.start(delay);
    }
}

int EmbeddingIndexer::backoffMs(int attempt, int retryAfterMs) const
{
    const double exponential = m_policy.baseBackoffMs * std::pow(2.0, std::max(0, attempt - 1));
    const int wait = static_cast<int>(std::min<double>(exponential, m_policy.maxBackoffMs));
    return std::min(m_policy.maxBackoffMs, std::max(wait, retryAfterMs));
}

void EmbeddingIndexer::tick()
{
    m_ticking = true;

    try {
        const QDateTime current = now();

        if (m_interactiveBusy && m_policy.yieldToChat) {
            // A conversation is streaming: background requests wait their
            // turn (one already in flight finishes).
            m_ticking = false;
            scheduleTick(1500);
            return;
        }

        for (const QVariantMap &job : runnableJobs(m_database, current)) {
            if (m_active.size() >= m_policy.maxConcurrentRequests) {
                break;
            }

            if (m_active.contains(job.value(QStringLiteral("scopeId")).toString())) {
                continue;
            }

            // Rate limit: one request start per interval across Libraries.
            if (m_lastRequestAt.isValid()) {
                const qint64 since = m_lastRequestAt.msecsTo(QDateTime::currentDateTimeUtc());

                if (since < m_policy.minRequestIntervalMs) {
                    scheduleTick(static_cast<int>(m_policy.minRequestIntervalMs - since));
                    break;
                }
            }

            advance(job);
        }

        // Wake again for the earliest retry or renewal.
        const QDateTime next = nextQueuedAttempt(m_database);

        if (next.isValid()) {
            scheduleTick(static_cast<int>(std::clamp<qint64>(current.msecsTo(next), 0, m_policy.maxBackoffMs)));
        }
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Embeddings] Indexing tick failed:" << errorText(error);
        scheduleTick(m_policy.baseBackoffMs);
    }

    m_ticking = false;

    if (idle()) {
        emit becameIdle();
    }
}

bool EmbeddingIndexer::advance(const QVariantMap &startingJob)
{
    const QString jobId = startingJob.value(QStringLiteral("id")).toString();
    const QString libraryId = startingJob.value(QStringLiteral("scopeId")).toString();
    LiveEvents::Scope live(QStringLiteral("retrieval"), QStringLiteral("embedding-batch"));

    if (!isLibraryEnabled(m_database, libraryId)) {
        m_database.transaction([&]() {
            updateJob(m_database, jobId, {
                {QStringLiteral("status"), JobStatus::cancelled},
                {QStringLiteral("completedAt"), JsCompat::isoTimestamp(now())},
            });
        });
        emit libraryChanged(libraryId);
        return false;
    }

    // Reuse what the cache already has, a few pages at a time, until a page
    // needs the API or nothing is left.
    for (int page = 0; page < 64; ++page) {
        QList<SourceText> pending;
        QList<SourceText> needsEmbedding;
        QVariantMap job;
        int reusedNow = 0;

        m_database.transaction([&]() {
            job = *EmbeddingIndex::job(m_database, jobId);
            QVariantMap fields;

            if (job.value(QStringLiteral("status")).toString() != JobStatus::running) {
                fields.insert(QStringLiteral("status"), JobStatus::running);
            }

            if (!job.value(QStringLiteral("pauseReason")).isNull() && job.value(QStringLiteral("pauseReason")).typeId() == QMetaType::QString) {
                fields.insert(QStringLiteral("pauseReason"), null());
            }

            if (job.value(QStringLiteral("nextAttemptAt")).typeId() == QMetaType::QString) {
                fields.insert(QStringLiteral("nextAttemptAt"), null());
            }

            if (job.value(QStringLiteral("startedAt")).typeId() != QMetaType::QString) {
                // A fresh job: forget sources whose chunks are gone and size the work.
                const int removed = removeStaleLibrarySources(m_database, libraryId, m_config);
                const PendingSummary summary = pendingLibrarySummary(m_database, libraryId, m_config);
                fields.insert(QStringLiteral("startedAt"), JsCompat::isoTimestamp(now()));
                fields.insert(QStringLiteral("removedItems"), job.value(QStringLiteral("removedItems")).toInt() + removed);
                fields.insert(QStringLiteral("totalItems"), job.value(QStringLiteral("processedItems")).toInt() + summary.items);
            }

            pending = pendingLibrarySources(m_database, libraryId, m_config, m_policy.batchSize * 4);
            QStringList hashes;

            for (const SourceText &source : pending) {
                hashes.append(source.contentHash);
            }

            const QSet<QString> cached = existingVectors(m_database, hashes, m_config);

            for (const SourceText &source : pending) {
                if (cached.contains(source.contentHash)) {
                    upsertSource(m_database, source);
                    ++reusedNow;
                } else {
                    needsEmbedding.append(source);
                }
            }

            if (reusedNow > 0) {
                fields.insert(QStringLiteral("reusedItems"), job.value(QStringLiteral("reusedItems")).toInt() + reusedNow);
                fields.insert(QStringLiteral("processedItems"), job.value(QStringLiteral("processedItems")).toInt() + reusedNow);
            }

            if (job.value(QStringLiteral("processedItems")).toInt() + reusedNow > job.value(QStringLiteral("totalItems")).toInt()
                && !fields.contains(QStringLiteral("totalItems"))) {
                fields.insert(QStringLiteral("totalItems"), job.value(QStringLiteral("processedItems")).toInt() + reusedNow);
            }

            if (!fields.isEmpty()) {
                updateJob(m_database, jobId, fields);
                job = *EmbeddingIndex::job(m_database, jobId);
            }
        });

        if (reusedNow > 0) {
            LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("cache-reuse"), {{QStringLiteral("reused"), reusedNow}});
        }

        if (pending.isEmpty()) {
            m_suspects.remove(libraryId);
            complete(jobId, libraryId);
            return false;
        }

        if (needsEmbedding.isEmpty()) {
            emit libraryChanged(libraryId);
            continue;
        }

        // Inputs set aside (refused before anything worked) wait until some
        // other input shows the configuration works.
        if (m_deferred.contains(libraryId)) {
            const QSet<QString> deferred = m_deferred.value(libraryId);
            QList<SourceText> others;

            for (const SourceText &source : std::as_const(needsEmbedding)) {
                if (!deferred.contains(source.contentHash)) {
                    others.append(source);
                }
            }

            if (others.isEmpty()) {
                m_deferred.remove(libraryId);

                if (!m_configurationWorks && vectorCount(m_database) == 0) {
                    pauseJob(jobId, libraryId, PauseReason::configuration,
                             QStringLiteral("%1 refused every input. Check the embedding model and its settings in Settings > Search.").arg(providerLabel()));
                    return false;
                }
            } else {
                needsEmbedding = others;
            }
        }

        // While a refused batch is being narrowed down, only its first half
        // goes out; the rest waits for the next request.
        QStringList suspects = m_suspects.value(libraryId);

        if (!suspects.isEmpty()) {
            QSet<QString> stillPending;

            for (const SourceText &source : std::as_const(needsEmbedding)) {
                stillPending.insert(source.contentHash);
            }

            suspects.erase(std::remove_if(suspects.begin(), suspects.end(), [&](const QString &hash) { return !stillPending.contains(hash); }), suspects.end());

            if (suspects.isEmpty()) {
                m_suspects.remove(libraryId);
            } else {
                m_suspects.insert(libraryId, suspects);
            }
        }

        const QSet<QString> allowed = suspects.isEmpty() ? QSet<QString>() : QSet<QString>(suspects.cbegin(), suspects.cbegin() + std::max<qsizetype>(1, (suspects.size() + 1) / 2));

        // One request: distinct hashes up to the input and token limits. Every
        // pending source sharing a sent hash is covered by the answer.
        auto batch = std::make_shared<Batch>();
        batch->jobId = jobId;
        batch->libraryId = libraryId;
        QHash<QString, QString> inputByHash;
        QStringList candidates;

        for (const SourceText &source : std::as_const(needsEmbedding)) {
            if (!allowed.isEmpty() && !allowed.contains(source.contentHash)) {
                continue;
            }

            if (!candidates.contains(source.contentHash)) {
                candidates.append(source.contentHash);
            }
        }

        const QHash<QString, int> refusals = inputFailures(m_database, candidates, m_config);

        for (const SourceText &source : std::as_const(needsEmbedding)) {
            if (!allowed.isEmpty() && !allowed.contains(source.contentHash)) {
                continue;
            }

            if (inputByHash.contains(source.contentHash)) {
                batch->sources.append(source);
                continue;
            }

            // Inputs the model refused as too long go out shorter each time.
            const QString input = embeddingInput(m_config, source.content, EmbeddingRole::Document, refusals.value(source.contentHash));
            const qint64 tokens = std::max<qint64>(1, Spending::estimateTokens(input));

            const int batchSize = m_batchLimit > 0 ? std::min(m_batchLimit, m_policy.batchSize) : m_policy.batchSize;
            if (batch->hashes.size() >= batchSize
                || (!batch->hashes.isEmpty() && batch->estimatedTokens + tokens > m_policy.maxBatchTokens)) {
                continue;
            }

            inputByHash.insert(source.contentHash, input);
            batch->hashes.append(source.contentHash);
            batch->sources.append(source);
            batch->estimatedTokens += tokens;
        }

        // Spending, decided before anything is sent: the Library's
        // allowance for this phase and the profile's day and month.
        const SpendingLedger::Decision decision = m_database.transaction([&]() {
            SpendingLedger::Request request;
            request.libraryId = libraryId;
            request.purpose = SpendingLedger::Purpose::embeddings;
            request.destination = m_config.destination;
            request.model = m_config.model;
            request.price = Spending::embeddingPrice(m_config.destination, m_config.model);
            request.inputTokens = batch->estimatedTokens;
            request.reference = jobId;
            return SpendingLedger::reserve(m_database, request, now());
        });

        if (!decision.ok) {
            if (decision.needsPerson()) {
                pauseJob(jobId, libraryId, decision.code == SpendingLedger::Refusal::unpriced ? PauseReason::pricing : PauseReason::authorization,
                         decision.message);
            } else {
                waitJob(jobId, libraryId, PauseReason::renewingBudget, decision.message, decision.renewsAt, 0);
            }

            return false;
        }

        batch->reservationId = decision.reservationId;
        QStringList inputs;

        for (const QString &hash : std::as_const(batch->hashes)) {
            inputs.append(inputByHash.value(hash));
        }

        batch->client = m_clientFactory();
        m_active.insert(libraryId, batch);
        m_lastRequestAt = QDateTime::currentDateTimeUtc();
        live.setField(QStringLiteral("inputs"), inputs.size());
        live.setField(QStringLiteral("estimatedTokens"), batch->estimatedTokens);
        live.setField(QStringLiteral("phase"), decision.phase);
        live.setField(QStringLiteral("narrowing"), !allowed.isEmpty());
        emit libraryChanged(libraryId);
        std::weak_ptr<Batch> weak = batch;
        batch->client->embed(inputs, m_config, [this, weak, libraryId](const EmbeddingResult &result) {
            const auto current = weak.lock();

            // Dropped by pause, cancel or disable while in flight.
            if (!current || m_active.value(libraryId) != current) {
                return;
            }

            handleResult(libraryId, result);
        });
        return true;
    }

    // Many pages of pure cache reuse: let the event loop breathe, then go on.
    scheduleTick();
    return false;
}

void EmbeddingIndexer::handleResult(const QString &libraryId, const EmbeddingResult &result)
{
    const std::shared_ptr<Batch> batch = m_active.take(libraryId);
    retire(std::move(batch->client), this);
    const QString jobId = batch->jobId;
    LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("embedding-result"), {
        {QStringLiteral("inputs"), batch->hashes.size()},
        {QStringLiteral("error"), errorName(result.error)},
        {QStringLiteral("status"), result.status},
        {QStringLiteral("promptTokens"), result.promptTokens},
        {QStringLiteral("estimatedTokens"), batch->estimatedTokens},
    }, result.ok() ? 1 : 0);

    if (result.error == EmbeddingResult::Error::Cancelled) {
        try {
            m_database.transaction([&]() {
                SpendingLedger::commit(m_database, batch->reservationId, batch->estimatedTokens, 0, QStringLiteral("interrupted"), now());
            });
        } catch (const std::exception &error) {
            // Settled as interrupted at the next start.
            qWarning().noquote() << "[Embeddings] Could not settle a cancelled request:" << errorText(error);
        }
        scheduleTick();
        return;
    }

    try {
        if (result.ok()) {
            m_database.transaction([&]() {
                SpendingLedger::commit(m_database, batch->reservationId, result.promptTokens > 0 ? result.promptTokens : batch->estimatedTokens, 0,
                                       result.promptTokens > 0 ? QStringLiteral("provider") : QStringLiteral("estimate"), now());
                const QVariantMap job = *EmbeddingIndex::job(m_database, jobId);
                QHash<QString, bool> stored;

                for (qsizetype index = 0; index < batch->hashes.size(); ++index) {
                    storeVector(m_database, batch->hashes.at(index), m_config, result.vectors.at(index),
                                index == 0 ? result.promptTokens : 0);
                    stored.insert(batch->hashes.at(index), true);
                }

                // The chunk may have changed or vanished while the request was
                // out; only sources that are still pending with this hash are
                // associated. The rest are picked up by the next page.
                int associated = 0;

                for (const SourceText &source : std::as_const(batch->sources)) {
                    const QString currentHash = currentContentHash(m_database, source);

                    if (currentHash == source.contentHash && stored.contains(source.contentHash)) {
                        upsertSource(m_database, source);
                        ++associated;
                    }
                }

                const int tokens = result.promptTokens > 0 ? result.promptTokens : static_cast<int>(batch->estimatedTokens);
                addUsage(m_database, now(), tokens, 1);
                const int processed = job.value(QStringLiteral("processedItems")).toInt() + associated;
                updateJob(m_database, jobId, {
                    {QStringLiteral("processedItems"), processed},
                    {QStringLiteral("totalItems"), std::max(processed, job.value(QStringLiteral("totalItems")).toInt())},
                    {QStringLiteral("embeddedItems"), job.value(QStringLiteral("embeddedItems")).toInt() + associated},
                    {QStringLiteral("tokensUsed"), job.value(QStringLiteral("tokensUsed")).toLongLong() + tokens},
                    {QStringLiteral("requestCount"), job.value(QStringLiteral("requestCount")).toInt() + 1},
                    {QStringLiteral("attemptCount"), 0},
                    {QStringLiteral("errorMessage"), null()},
                });
            });

            m_configurationWorks = true;
            m_deferred.remove(libraryId);

            if (m_suspects.contains(libraryId)) {
                QStringList suspects = m_suspects.value(libraryId);

                for (const QString &hash : std::as_const(batch->hashes)) {
                    suspects.removeAll(hash);
                }

                if (suspects.isEmpty()) {
                    m_suspects.remove(libraryId);
                } else {
                    m_suspects.insert(libraryId, suspects);
                }
            }

            emit libraryChanged(libraryId);
            scheduleTick();
            return;
        }

        // An HTTP answer means the provider didn't bill a refused request;
        // no answer means it may have.
        m_database.transaction([&]() {
            if (result.error == EmbeddingResult::Error::Network) {
                SpendingLedger::commit(m_database, batch->reservationId, batch->estimatedTokens, 0, QStringLiteral("interrupted"), now());
            } else if (result.error == EmbeddingResult::Error::Malformed) {
                SpendingLedger::commit(m_database, batch->reservationId, batch->estimatedTokens, 0, QStringLiteral("estimate"), now());
            } else {
                SpendingLedger::release(m_database, batch->reservationId, now());
            }
        });

        switch (result.error) {
        case EmbeddingResult::Error::NotConfigured:
            m_refusedCredential.insert(libraryId, QString());
            pauseJob(jobId, libraryId, PauseReason::notConfigured, result.message);
            return;
        case EmbeddingResult::Error::Unauthorized:
            m_refusedCredential.insert(libraryId, m_credentialProbe ? m_credentialProbe() : QString());
            pauseJob(jobId, libraryId, PauseReason::unauthorized,
                     QStringLiteral("%1 refused the API key (%2). Indexing goes on by itself once the key is fixed in Settings > AI Providers.")
                         .arg(providerLabel(), result.message));
            return;
        case EmbeddingResult::Error::Configuration:
            pauseJob(jobId, libraryId, PauseReason::configuration, result.message);
            return;
        case EmbeddingResult::Error::InputRejected:
        case EmbeddingResult::Error::InvalidRequest:
            isolateRefusal(*batch, result);
            return;
        default:
            break;
        }

        // No answer in time for several inputs: the next requests carry half
        // as many, down to one. Resending the same batch timed out for ever
        // on a slow computer, and no file was ever embedded.
        if (result.timedOut && batch->hashes.size() > 1) {
            m_batchLimit = static_cast<int>(batch->hashes.size()) / 2;
            qInfo().noquote() << QStringLiteral("[Embeddings] No answer in time for %1 inputs; sending %2 at a time.")
                                     .arg(batch->hashes.size())
                                     .arg(m_batchLimit);
        }

        // Offline, rate limited, a server error or a malformed reply: wait
        // and try again. Only malformed replies ever fail the job; a
        // provider that is down is waited for, however long it takes.
        const QVariantMap job = *EmbeddingIndex::job(m_database, jobId);
        const int attempts = job.value(QStringLiteral("attemptCount")).toInt() + 1;

        if (result.error == EmbeddingResult::Error::Malformed && attempts >= m_policy.maxAttempts) {
            m_database.transaction([&]() {
                updateJob(m_database, jobId, {
                    {QStringLiteral("status"), JobStatus::failed},
                    {QStringLiteral("attemptCount"), attempts},
                    {QStringLiteral("errorMessage"), result.message},
                    {QStringLiteral("pauseReason"), null()},
                    {QStringLiteral("nextAttemptAt"), null()},
                    {QStringLiteral("completedAt"), JsCompat::isoTimestamp(now())},
                });
            });
            emit libraryChanged(libraryId);
            scheduleTick();
            return;
        }

        const QString message = result.error == EmbeddingResult::Error::RateLimited
                                    ? QStringLiteral("%1 asked Archivist to slow down (%2).").arg(providerLabel(), result.message)
                                    : result.message;
        waitJob(jobId, libraryId, PauseReason::provider, message, now().addMSecs(backoffMs(attempts, result.retryAfterMs)), attempts);
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Embeddings] Could not store an embedding batch:" << errorText(error);
        scheduleTick(m_policy.baseBackoffMs);
    }
}

void EmbeddingIndexer::isolateRefusal(const Batch &batch, const EmbeddingResult &result)
{
    const QString libraryId = batch.libraryId;

    if (batch.hashes.size() > 1) {
        // Some input in this batch was refused: send halves until the one
        // (or ones) responsible are found. The others are embedded as usual.
        m_suspects.insert(libraryId, batch.hashes);
        LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("input-isolation"), {{QStringLiteral("suspects"), batch.hashes.size()}});
        emit libraryChanged(libraryId);
        scheduleTick();
        return;
    }

    const QString hash = batch.hashes.value(0);
    QStringList suspects = m_suspects.value(libraryId);
    suspects.removeAll(hash);
    if (suspects.isEmpty()) {
        m_suspects.remove(libraryId);
    } else {
        m_suspects.insert(libraryId, suspects);
    }

    // Refused before this configuration ever produced a vector: it may be
    // the setup that is refused, not the text. Set the input aside and try
    // the others; if every one is refused, the job asks for a fix.
    if (result.error == EmbeddingResult::Error::InvalidRequest && !m_configurationWorks && vectorCount(m_database) == 0) {
        m_deferred[libraryId].insert(hash);
        LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("input-deferred"), {});
        emit libraryChanged(libraryId);
        scheduleTick();
        return;
    }

    const int attempts = m_database.transaction([&]() {
        return recordInputFailure(m_database, hash, m_config, result.message, result.error != EmbeddingResult::Error::InputRejected);
    });

    LiveEvents::marker(QStringLiteral("retrieval"), attempts >= quarantineAttempts ? QStringLiteral("input-skipped") : QStringLiteral("input-shortened"), {
        {QStringLiteral("attempts"), attempts},
        {QStringLiteral("error"), errorName(result.error)},
    });

    if (attempts >= quarantineAttempts) {
        qInfo().noquote() << "[Embeddings] Skipped an input the provider refused" << attempts << "times:" << result.message;
    }

    emit libraryChanged(libraryId);
    scheduleTick();
}

void EmbeddingIndexer::stopRequest(const QString &libraryId)
{
    const std::shared_ptr<Batch> batch = m_active.take(libraryId);

    if (batch && batch->client) {
        batch->client->cancel();
        retire(std::move(batch->client), this);
        // The provider may have billed the dropped request.
        try {
            m_database.transaction([&]() {
                SpendingLedger::commit(m_database, batch->reservationId, batch->estimatedTokens, 0, QStringLiteral("interrupted"), now());
            });
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Embeddings] Could not settle a dropped request:" << errorText(error);
        }
    }
}

void EmbeddingIndexer::complete(const QString &jobId, const QString &libraryId)
{
    m_database.transaction([&]() {
        const int removed = removeStaleLibrarySources(m_database, libraryId, m_config);
        const QVariantMap job = *EmbeddingIndex::job(m_database, jobId);
        collectGarbage(m_database, m_config);
        updateJob(m_database, jobId, {
            {QStringLiteral("status"), JobStatus::completed},
            {QStringLiteral("removedItems"), job.value(QStringLiteral("removedItems")).toInt() + removed},
            {QStringLiteral("totalItems"), job.value(QStringLiteral("processedItems")).toInt()},
            {QStringLiteral("errorMessage"), null()},
            {QStringLiteral("pauseReason"), null()},
            {QStringLiteral("nextAttemptAt"), null()},
            {QStringLiteral("completedAt"), JsCompat::isoTimestamp(now())},
        });
    });
    emit libraryChanged(libraryId);
    emit libraryCompleted(libraryId);
}

void EmbeddingIndexer::pauseJob(const QString &jobId, const QString &libraryId, const QString &reason, const QString &message)
{
    m_database.transaction([&]() {
        updateJob(m_database, jobId, {
            {QStringLiteral("status"), JobStatus::paused},
            {QStringLiteral("pauseReason"), reason},
            {QStringLiteral("errorMessage"), message},
            {QStringLiteral("nextAttemptAt"), null()},
        });
    });
    LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("job-paused"), {{QStringLiteral("reason"), reason}}, reason == PauseReason::user ? 1 : 0);
    emit libraryChanged(libraryId);
}

void EmbeddingIndexer::waitJob(const QString &jobId, const QString &libraryId, const QString &reason, const QString &message, const QDateTime &until, int attempts)
{
    m_database.transaction([&]() {
        QVariantMap fields{
            {QStringLiteral("status"), JobStatus::queued},
            {QStringLiteral("pauseReason"), reason},
            {QStringLiteral("errorMessage"), message},
            {QStringLiteral("nextAttemptAt"), JsCompat::isoTimestamp(until.isValid() ? until : now().addMSecs(m_policy.maxBackoffMs))},
        };

        if (attempts >= 0) {
            fields.insert(QStringLiteral("attemptCount"), attempts);
        }

        updateJob(m_database, jobId, fields);
    });
    LiveEvents::marker(QStringLiteral("retrieval"), QStringLiteral("job-waiting"), {{QStringLiteral("reason"), reason}, {QStringLiteral("attempts"), attempts}});
    emit libraryChanged(libraryId);
    scheduleTick();
}
}
