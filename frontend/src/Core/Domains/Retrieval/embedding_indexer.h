#pragma once

#include "Core/Database/core_database.h"
#include "embedding_client.h"
#include "embedding_config.h"
#include "embedding_index.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <memory>

// The persistent, bounded background indexer for Library chunks.
//
// State lives in SQLite, not in memory: a job row per Library says what the
// indexer is doing, and the work left is always "indexed chunks without a
// current source row and vector", recomputed from the tables. So a crash, a
// quit or a cancelled request loses at most the batch in flight, and restart
// recovery is just "running jobs go back to queued".
//
// Spending is decided by the SpendingLedger, never by the job: every request
// is reserved against the Library's allowance and the profile's limits
// before it is sent, so pausing, resuming, cancelling or a new job can't
// reset or bypass an authorization.
//
// Lives on one thread with its own database connection; every method must be
// called on that thread. Requests are asynchronous, so the thread's event
// loop keeps running while the provider answers.
namespace Retrieval
{
struct IndexerPolicy
{
    int batchSize = 64;              // inputs per request (OpenAI allows 2048)
    int maxBatchTokens = 60000;      // estimated tokens per request (OpenAI allows 300k)
    int maxConcurrentRequests = 2;   // across Libraries; at most one per Library
    int minRequestIntervalMs = 250;  // between request starts, all Libraries
    // Consecutive malformed replies before a job fails. Offline, rate
    // limits and server errors never fail a job: it waits for the provider,
    // backing off up to maxBackoffMs, and goes on when it answers.
    int maxAttempts = 6;
    int baseBackoffMs = 2000;
    int maxBackoffMs = 15 * 60 * 1000;
    // A failed job is not restarted by the periodic sync before this long;
    // Resume restarts it at once.
    int failedRetryDelayMs = 30 * 60 * 1000;
    // While a chat streams, no new request starts (one in flight finishes).
    bool yieldToChat = true;
};

class EmbeddingIndexer final : public QObject
{
    Q_OBJECT

public:
    using ClientFactory = std::function<std::unique_ptr<EmbeddingClient>()>;
    // A fingerprint of the credential requests would use now (never the key
    // itself); empty when there is none. Lets a job paused for a missing or
    // refused key go on by itself once the key is added or changed.
    using CredentialProbe = std::function<QString()>;

    EmbeddingIndexer(CoreDatabase &database, ClientFactory clientFactory, IndexerPolicy policy = {}, EmbeddingConfig config = currentEmbeddingConfig(), QObject *parent = nullptr);
    ~EmbeddingIndexer() override;

    // For tests: what "now" is when stamping retries and usage.
    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }
    void setCredentialProbe(CredentialProbe probe) { m_credentialProbe = std::move(probe); }
    void setPolicy(const IndexerPolicy &policy);
    [[nodiscard]] const IndexerPolicy &policy() const { return m_policy; }
    [[nodiscard]] const EmbeddingConfig &config() const { return m_config; }

    // Puts jobs a previous process left running back in the queue, settles
    // reservations it left open, and starts working. Returns how many jobs
    // were recovered.
    int recover();

    // Consent. Enabling queues the first job; disabling stops work and
    // forgets every vector source of the Library.
    // `authorized`, when given, is asked inside the transaction that
    // records consent, with this indexer's destination: automatic
    // enabling (Preparation) passes its approval check, so an approval
    // withdrawn after the request was queued is never granted again.
    using Authorizer = std::function<bool(CoreDatabase &database, const QString &destination)>;
    bool enable(const QString &libraryId, const Authorizer &authorized = {});
    void disable(const QString &libraryId);

    // Pause keeps the job and stops sending; a person's pause is never
    // undone automatically. Resume clears a pause or a failure and goes on
    // (spending still has to fit the allowances). Cancel ends the job and
    // keeps the Library paused until Resume.
    void pause(const QString &libraryId);
    void resume(const QString &libraryId);
    void cancel(const QString &libraryId);
    // Forgets which inputs the provider refused, so they are tried again.
    void retrySkipped(const QString &libraryId);

    // Removes sources whose chunks are gone and queues a job when anything
    // needs (re)indexing. Cheap when nothing changed; call it after scans
    // and on a timer. Also resumes jobs whose credential came back.
    void sync(const QString &libraryId);
    void syncAll();

    // A chat is streaming: background requests wait.
    void setInteractiveBusy(bool busy);

    [[nodiscard]] bool idle() const;
    [[nodiscard]] int activeRequests() const { return static_cast<int>(m_active.size()); }
    [[nodiscard]] bool requestInFlight(const QString &libraryId) const { return m_active.contains(libraryId); }

signals:
    // Something about this Library's index or job changed.
    void libraryChanged(const QString &libraryId);
    // No request is in flight and no runnable job is waiting.
    void becameIdle();
    // A job finished with nothing left to index.
    void libraryCompleted(const QString &libraryId);

private:
    struct Batch
    {
        QString jobId;
        QString libraryId;
        QList<EmbeddingIndex::SourceText> sources; // every pending source the request covers
        QStringList hashes;                        // distinct hashes sent, in input order
        qint64 estimatedTokens = 0;
        QString reservationId;
        std::unique_ptr<EmbeddingClient> client;
    };

    void scheduleTick(int delayMs = 0);
    void tick();
    // Advances one job as far as it can without a request; returns true when
    // a request was started.
    bool advance(const QVariantMap &job);
    void handleResult(const QString &libraryId, const EmbeddingResult &result);
    // The provider refused an input in `batch`: narrow it down, then
    // shorten or skip that input.
    void isolateRefusal(const Batch &batch, const EmbeddingResult &result);
    void stopRequest(const QString &libraryId);
    void complete(const QString &jobId, const QString &libraryId);
    void pauseJob(const QString &jobId, const QString &libraryId, const QString &reason, const QString &message);
    void waitJob(const QString &jobId, const QString &libraryId, const QString &reason, const QString &message, const QDateTime &until, int attempts = -1);
    void resumeCredentialPauses();
    [[nodiscard]] int backoffMs(int attempt, int retryAfterMs) const;
    [[nodiscard]] QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTimeUtc(); }
    [[nodiscard]] QString providerLabel() const;

    CoreDatabase &m_database;
    ClientFactory m_clientFactory;
    IndexerPolicy m_policy;
    EmbeddingConfig m_config;
    std::function<QDateTime()> m_clock;
    CredentialProbe m_credentialProbe;
    QTimer m_timer;
    QHash<QString, std::shared_ptr<Batch>> m_active; // by Library id
    // Hashes of a refused batch still being narrowed down, by Library.
    QHash<QString, QStringList> m_suspects;
    // Single inputs refused before this configuration ever produced a
    // vector, by Library: set aside while the others are tried, to tell a
    // refused input from a refused setup.
    QHash<QString, QSet<QString>> m_deferred;
    // The credential fingerprint a job was refused with, by Library.
    QHash<QString, QString> m_refusedCredential;
    // This configuration produced at least one vector.
    bool m_configurationWorks = false;
    // Inputs per request after a timeout: an embeddings endpoint answers
    // only when the whole batch is done, and a local server on a busy CPU
    // can take longer than the timeout for a full one. 0 = the policy's.
    int m_batchLimit = 0;
    QDateTime m_lastRequestAt;
    bool m_ticking = false;
    bool m_interactiveBusy = false;
};
}
