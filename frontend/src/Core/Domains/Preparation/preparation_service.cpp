#include "preparation_service.h"

#include "preparation_store.h"

#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Domains/Spending/background_settings.h"
#include "Core/Domains/Spending/spending_ledger.h"
#include "Core/Support/js_compat.h"
#include "Core/core_error.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QMetaObject>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace Preparation
{
namespace
{
// Semantic lifecycles in which embedding work is still under way (so the
// librarian waits for better evidence).
bool semanticBusy(const QString &lifecycle)
{
    static const QSet<QString> busy{QStringLiteral("queued"), QStringLiteral("preparing"), QStringLiteral("running"),
                                    QStringLiteral("waiting-provider"), QStringLiteral("waiting-chat")};
    return busy.contains(lifecycle);
}

QString messageOf(const std::exception &error)
{
    if (const auto *core = dynamic_cast<const CoreError *>(&error)) {
        return core->message();
    }

    return QString::fromUtf8(error.what());
}
}

// Lives on the preparation thread, with its own database connection. Does
// one bounded unit of work per tick, round-robin over the Libraries, so no
// Library waits on another's size and a stop is never far away.
class PreparationWorker final : public QObject
{
    Q_OBJECT

public:
    PreparationWorker(QString databasePath, QString embeddingDestination, QString embeddingModel, ServicePolicy policy)
        : m_databasePath(std::move(databasePath))
        , m_destination(std::move(embeddingDestination))
        , m_model(std::move(embeddingModel))
        , m_policy(policy)
    {
    }

    void open()
    {
        m_database.open(m_databasePath);
        m_database.setBusyTimeout(CoreDatabase::backgroundBusyTimeoutMs);
        m_timer = new QTimer(this);
        m_timer->setSingleShot(true);
        connect(m_timer, &QTimer::timeout, this, &PreparationWorker::tick);
        reloadSettings();
        m_startedAt = now();
        guard([&]() { m_database.transaction([&]() { reopenMiscountedPasses(m_database, now()); }); });
        LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("started"), {{QStringLiteral("automatic"), m_settings.automatic}});
        schedule(0);
    }

    void close()
    {
        if (m_timer) {
            m_timer->stop();
        }

        m_database.close();
    }

    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }
    void setInteractiveBusy(bool busy)
    {
        if (busy != m_busy) {
            m_busy = busy;
            m_published = false; // every snapshot shows whether it yields
        }
    }
    void reloadSettings()
    {
        try {
            m_settings = BackgroundSettings::load(m_database);
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Preparation] Background settings unreadable; using defaults:" << messageOf(error);
            m_settings = {};
        }
    }

    void noteCatalog(const QString &libraryId)
    {
        guard([&]() {
            Preparation::ensureRows(m_database, now());
            m_database.transaction([&]() { markCatalog(m_database, libraryId, now()); });
        });
        // Its keyword indexing goes first.
        m_priority = libraryId;
        poke(libraryId);
    }

    void noteSemantic(const QString &libraryId, const QString &lifecycle)
    {
        const QString before = m_semantic.value(libraryId);
        m_semantic.insert(libraryId, lifecycle);

        if (before != lifecycle) {
            if (lifecycle == QStringLiteral("completed")) {
                guard([&]() {
                    m_database.transaction([&]() { SpendingLedger::completeInitialPhase(m_database, libraryId, SpendingLedger::Purpose::embeddings, now()); });
                });
            }
            poke(libraryId);
        }
    }

    // Something changed: look again soon, and publish this Library.
    void poke(const QString &libraryId = {})
    {
        if (!libraryId.isEmpty()) {
            m_dirty.insert(libraryId);
        }

        schedule(0);
    }

signals:
    void snapshot(const QString &libraryId, const QVariantMap &snapshot);
    void keywordIndexed(const QString &libraryId);
    void enableSemantic(const QString &libraryId);
    void librariansQueued(const QString &libraryId);

private:
    [[nodiscard]] QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTimeUtc(); }
    QDateTime m_startedAt;

    template<typename Work>
    bool guard(Work &&work, bool *busy = nullptr)
    {
        try {
            work();
            return true;
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Preparation]" << messageOf(error);

            if (busy) {
                *busy = CoreDatabase::isBusy(error);
            }

            return false;
        }
    }

    void schedule(int ms)
    {
        if (!m_timer) {
            return;
        }

        if (!m_timer->isActive() || m_timer->remainingTime() > ms) {
            m_timer->start(ms);
        }
    }

    void tick()
    {
        bool worked = false;
        bool yielded = false;
        QStringList libraries;

        // One small read: a withdrawn approval is never acted on with the
        // settings from before it.
        reloadSettings();

        if (!guard([&]() { libraries = ensureRows(m_database, now()); })) {
            schedule(m_policy.idleIntervalMs);
            return;
        }

        // Start with the Library a person is looking at, then round-robin.
        if (!m_priority.isEmpty() && libraries.contains(m_priority)) {
            libraries.removeAll(m_priority);
            libraries.prepend(m_priority);
        } else if (!libraries.isEmpty()) {
            const qsizetype start = m_cursor % libraries.size();
            std::rotate(libraries.begin(), libraries.begin() + start, libraries.end());
        }

        m_cursor = (m_cursor + 1) % std::max<qsizetype>(1, libraries.size());

        bool blocked = false;

        for (const QString &libraryId : libraries) {
            const Unit unit = step(libraryId);
            yielded = yielded || unit == Unit::yielded;

            if (unit == Unit::blocked) {
                blocked = true;
                m_dirty.insert(libraryId);
                break;
            }

            if (unit == Unit::yielded) {
                m_dirty.insert(libraryId);
            }

            if (unit == Unit::worked) {
                worked = true;
                m_dirty.insert(libraryId);
                break; // one unit per tick
            }
        }

        if (!worked) {
            m_priority.clear();
        }

        publish(libraries);
        schedule(blocked ? m_policy.blockedIntervalMs : (worked ? m_policy.busyIntervalMs : (yielded ? m_policy.yieldIntervalMs : m_policy.idleIntervalMs)));
    }

    enum class Unit
    {
        none,
        worked,
        blocked, // the database was busy: back off, then try again
        yielded,
    };

    Unit step(const QString &libraryId)
    {
        std::optional<State> current;

        if (!guard([&]() { current = state(m_database, libraryId); }) || !current) {
            return Unit::none;
        }

        if (current->paused) {
            return Unit::none;
        }

        // Catalog: a directory walk, so the files can be browsed at once.
        const QDateTime catalogAt = QDateTime::fromString(current->lastCatalogAt, Qt::ISODateWithMs);

        // A walk from before this start missed what changed while Archivist
        // was closed: every Library is walked once at start, so a file
        // added or edited meanwhile is found in seconds, not ten minutes.
        if (!catalogAt.isValid() || catalogAt < m_startedAt || catalogAt.msecsTo(now()) >= m_policy.catalogIntervalMs) {
            LiveEvents::Step span(QStringLiteral("preparation"), QStringLiteral("catalog"));
            QString error;
            int files = 0;

            try {
                const QVariantMap result = LibraryFiles::scan(m_database, libraryId, {.index = false});
                files = result.value(QStringLiteral("files")).toList().size();
            } catch (const std::exception &failure) {
                // The database was busy, or another scan of this Library
                // is running (the Explorer's): not the Library's fault.
                if (CoreDatabase::isBusy(failure) || messageOf(failure) == QStringLiteral("This Library is already being scanned.")) {
                    span.done(0, {{QStringLiteral("busy"), true}});
                    return Unit::blocked;
                }

                error = messageOf(failure);
            }

            guard([&]() { m_database.transaction([&]() { markCatalog(m_database, libraryId, now(), error); }); });
            span.done(error.isEmpty() ? 1 : 0, {{QStringLiteral("files"), files}});
            return Unit::worked;
        }

        if (!current->lastError.isEmpty()) {
            return Unit::none; // e.g. the folder is gone; the next walk tries again
        }

        if (!current->keywordError.isEmpty()) {
            return Unit::none; // reported as failed; the next walk or Retry tries again
        }

        // Keyword index: free and local, in bounded steps.
        if (current->keywordCompletedAt.isEmpty() || hasPendingKeyword(libraryId)) {
            if (m_busy && m_settings.yieldToChat) {
                return Unit::yielded;
            }

            LiveEvents::Step span(QStringLiteral("preparation"), QStringLiteral("keyword-step"));
            QVariantMap result;

            try {
                result = LibraryFiles::indexPending(m_database, libraryId, std::max(1, m_settings.keywordFilesPerStep));
            } catch (const std::exception &failure) {
                span.done(0);

                if (CoreDatabase::isBusy(failure)) {
                    return Unit::blocked; // try again shortly; nothing failed
                }

                const QString message = QStringLiteral("Keyword indexing stopped: %1").arg(messageOf(failure));
                qWarning().noquote() << "[Preparation]" << message;
                guard([&]() {
                    m_database.transaction([&]() {
                        setKeywordError(m_database, libraryId, message, now());
                        // Not searchable as complete any more.
                        markKeyword(m_database, libraryId, false, now());
                    });
                });
                return Unit::worked;
            }

            const int processed = result.value(QStringLiteral("processedFileCount")).toInt();
            const int remaining = result.value(QStringLiteral("remaining")).toInt();
            span.done(1, {{QStringLiteral("processed"), processed}, {QStringLiteral("remaining"), remaining}});

            if (processed > 0) {
                emit keywordIndexed(libraryId);
            }

            if (remaining == 0) {
                guard([&]() { m_database.transaction([&]() { markKeyword(m_database, libraryId, true, now()); }); });
                LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("keyword-complete"), {});
            } else if (!current->keywordCompletedAt.isEmpty()) {
                guard([&]() { m_database.transaction([&]() { markKeyword(m_database, libraryId, false, now()); }); });
            }

            return processed > 0 || remaining == 0 ? Unit::worked : Unit::none;
        }

        // Assessment, once the keyword index is complete.
        if (current->assessedAt.isEmpty() || current->assessedAt < current->keywordCompletedAt) {
            // Reads every chunk: outside a transaction, so it never holds the
            // write lock (its one write is a single statement).
            guard([&]() { assess(m_database, libraryId, m_destination, m_model, now()); });
            return Unit::worked;
        }

        const QVariantMap policy = policyFor(*current, m_settings, m_destination);
        const QString semantic = m_semantic.value(libraryId);

        // Semantic indexing: turned on once, as the policy allows. A Library
        // whose semantic search a person turned off stays off.
        if (current->policyAppliedAt.isEmpty()) {
            bool enabled = false;
            guard([&]() { enabled = EmbeddingIndex::enabledLibraries(m_database).contains(libraryId); });

            if (enabled || policy.value(QStringLiteral("semantic")).toBool()) {
                if (!enabled) {
                    // The approval's consent, recorded so it is withdrawn
                    // with it, and only if the stored settings still cover
                    // it (m_settings may predate a withdrawal).
                    bool granted = false;
                    guard([&]() { granted = m_database.transaction([&]() { return grantEmbeddingsIfCovered(m_database, libraryId, m_destination, now()); }); });

                    if (!granted) {
                        reloadSettings();
                        return Unit::worked;
                    }

                    // Expected from now on: the semantic index reports in
                    // once it has turned this Library on.
                    m_semantic.insert(libraryId, QStringLiteral("queued"));
                    emit enableSemantic(libraryId);
                    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("semantic-enabled"), {{QStringLiteral("destination"), m_destination}});
                }

                guard([&]() { m_database.transaction([&]() { markPolicyApplied(m_database, libraryId, now()); }); });
                return Unit::worked;
            }
        }

        // The initial librarian pass: planned once, when the policy allows
        // it, after embeddings have settled (so research has good evidence).
        std::optional<QVariantMap> pass;
        guard([&]() { pass = initialPass(m_database, libraryId); });

        if (!pass && policy.value(QStringLiteral("librarian")).toBool() && !semanticBusy(semantic)) {
            guard([&]() {
                m_database.transaction([&]() {
                    // Decided again on the stored settings, in the granting
                    // transaction.
                    if (grantLibrariansIfCovered(m_database, libraryId, m_destination)) {
                        planInitialPass(m_database, libraryId, current->assessment.value(QStringLiteral("textFiles")).toInt(), now());
                    }
                });
            });
            reloadSettings();
            return Unit::worked;
        }

        if (pass) {
            const QString status = pass->value(QStringLiteral("status")).toString();
            const QString waitReason = pass->value(QStringLiteral("waitReason")).toString();

            // The approval was withdrawn, then given again.
            if (status == QStringLiteral("waiting") && waitReason == QStringLiteral("approval") && policy.value(QStringLiteral("librarian")).toBool()) {
                guard([&]() {
                    m_database.transaction([&]() {
                        if (grantLibrariansIfCovered(m_database, libraryId, m_destination)) {
                            retryInitialPass(m_database, libraryId, now());
                        }
                    });
                });
                return Unit::worked;
            }

            // Something passing held the step: try it again after a while.
            // (or a key may have been added since).
            if (status == QStringLiteral("waiting") && (waitReason == QStringLiteral("retry") || waitReason == QStringLiteral("credential"))
                && QDateTime::fromString(pass->value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs).msecsTo(now()) >= m_policy.librarianRetryIntervalMs) {
                guard([&]() { m_database.transaction([&]() { retryInitialPass(m_database, libraryId, now(), false); }); });
                return Unit::worked;
            }

            // A daily or monthly limit renewed: try the waiting step again.
            if (status == QStringLiteral("waiting") && pass->value(QStringLiteral("waitReason")).toString() == QStringLiteral("budget")
                && SpendingLedger::dayOf(QDateTime::fromString(pass->value(QStringLiteral("updatedAt")).toString(), Qt::ISODateWithMs)) != SpendingLedger::dayOf(now())) {
                guard([&]() { m_database.transaction([&]() { retryInitialPass(m_database, libraryId, now(), false); }); });
                return Unit::worked;
            }

            if (status == QStringLiteral("planned") || status == QStringLiteral("running")) {
                QVariantMap outcome;
                guard([&]() { outcome = m_database.transaction([&]() { return advanceInitialPass(m_database, libraryId, now()); }); });

                if (!outcome.value(QStringLiteral("started")).toString().isEmpty()) {
                    emit librariansQueued(libraryId);
                    return Unit::worked;
                }

                if (outcome.value(QStringLiteral("completed")).toBool()) {
                    guard([&]() {
                        m_database.transaction([&]() { SpendingLedger::completeInitialPhase(m_database, libraryId, SpendingLedger::Purpose::librarian, now()); });
                    });
                    return Unit::worked;
                }

                // The step's run ended and the pass now waits (a failure, a
                // refusal, no key): publish it, or the Library keeps showing
                // "Running".
                if (outcome.value(QStringLiteral("status")).toString() == QStringLiteral("waiting")) {
                    return Unit::worked;
                }
            }
        }

        // Initial preparation is complete when every stage that applies is.
        if (current->initialCompletedAt.isEmpty()) {
            const bool semanticDone = semantic.isEmpty() || semantic == QStringLiteral("off") || semantic == QStringLiteral("completed");
            const QString passStatus = pass ? pass->value(QStringLiteral("status")).toString() : QString();
            const bool librarianDone = !pass || passStatus == QStringLiteral("completed") || passStatus == QStringLiteral("cancelled");

            // Semantic search is on but its status is not in yet: not done.
            bool semanticKnown = !semantic.isEmpty();
            if (!semanticKnown) {
                guard([&]() { semanticKnown = !EmbeddingIndex::enabledLibraries(m_database).contains(libraryId); });
            }

            if (semanticDone && librarianDone && semanticKnown) {
                guard([&]() { m_database.transaction([&]() { markInitialComplete(m_database, libraryId, now()); }); });
                LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("initial-complete"), {{QStringLiteral("origin"), current->origin}});
                return Unit::worked;
            }
        }

        return Unit::none;
    }

    bool hasPendingKeyword(const QString &libraryId)
    {
        bool pending = false;
        guard([&]() { pending = LibraryFiles::hasPendingKeyword(m_database, libraryId); });
        return pending;
    }

    void publish(const QStringList &libraries)
    {
        const bool first = !m_published;
        m_published = true;

        // A Library archived or deleted since the last pass leaves the list.
        const QSet<QString> listed(libraries.cbegin(), libraries.cend());
        for (const QString &libraryId : std::as_const(m_listed)) {
            if (!listed.contains(libraryId)) {
                emit snapshot(libraryId, {});
            }
        }
        m_listed = listed;

        for (const QString &libraryId : libraries) {
            if (!first && !m_dirty.contains(libraryId)) {
                continue;
            }

            guard([&]() {
                const auto current = state(m_database, libraryId);

                if (!current) {
                    return;
                }

                QVariantMap value = current->toVariant();
                value.insert(QStringLiteral("keyword"), LibraryFiles::keywordProgress(m_database, libraryId));
                value.insert(QStringLiteral("policy"), policyFor(*current, m_settings, m_destination));
                value.insert(QStringLiteral("librarian"), initialPass(m_database, libraryId).value_or(QVariantMap()));
                value.insert(QStringLiteral("yielding"), m_busy && m_settings.yieldToChat);
                value.insert(QStringLiteral("automatic"), m_settings.automatic);
                emit snapshot(libraryId, value);
            });
        }

        m_dirty.clear();
    }

    QString m_databasePath;
    QString m_destination;
    QString m_model;
    ServicePolicy m_policy;
    CoreDatabase m_database;
    BackgroundSettings::Settings m_settings;
    std::function<QDateTime()> m_clock;
    QTimer *m_timer = nullptr;
    QHash<QString, QString> m_semantic;
    QSet<QString> m_dirty;
    QSet<QString> m_listed;
    QString m_priority;
    qsizetype m_cursor = 0;
    bool m_busy = false;
    bool m_published = false;
};

PreparationService::PreparationService(Hooks hooks, ServicePolicy policy, QObject *parent)
    : QObject(parent)
    , m_hooks(std::move(hooks))
    , m_policy(policy)
{
}

PreparationService::~PreparationService()
{
    stop();
}

void PreparationService::setClock(std::function<QDateTime()> clock)
{
    m_clock = clock;

    if (PreparationWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, clock]() { worker->setClock(clock); }, Qt::BlockingQueuedConnection);
    }
}

QDateTime PreparationService::now() const
{
    return m_clock ? m_clock() : QDateTime::currentDateTimeUtc();
}

bool PreparationService::start(const QString &databasePath)
{
    if (m_ready) {
        return true;
    }

    try {
        m_database.open(databasePath);
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation] Unavailable:" << messageOf(error);
        return false;
    }

    auto *worker = new PreparationWorker(databasePath, m_hooks.embeddingDestination, m_hooks.embeddingModel, m_policy);
    worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &PreparationWorker::snapshot, this, &PreparationService::onSnapshot);
    connect(worker, &PreparationWorker::keywordIndexed, this, [this](const QString &libraryId) {
        if (m_hooks.syncSemantic) {
            m_hooks.syncSemantic(libraryId);
        }
        if (m_hooks.wikiSourcesChanged) {
            m_hooks.wikiSourcesChanged(libraryId);
        }
    });
    connect(worker, &PreparationWorker::enableSemantic, this, [this](const QString &libraryId) {
        // Queued from the preparation thread: the approval may have been
        // withdrawn meanwhile, and enabling records consent.
        if (m_hooks.enableSemantic && semanticStillAllowed(libraryId)) {
            m_hooks.enableSemantic(libraryId, [libraryId](CoreDatabase &database, const QString &destination) {
                return semanticGrantAllowed(database, libraryId, destination);
            });
        }
    });
    connect(worker, &PreparationWorker::librariansQueued, this, [this](const QString &) {
        if (m_hooks.wakeLibrarians) {
            m_hooks.wakeLibrarians();
        }
    });
    m_thread.setObjectName(QStringLiteral("ArchivistPreparation"));
    m_thread.start(QThread::LowPriority);
    m_worker = worker;
    bool opened = false;
    const auto clock = m_clock;
    QMetaObject::invokeMethod(worker, [worker, clock, &opened]() {
        try {
            if (clock) {
                worker->setClock(clock);
            }
            worker->open();
            opened = true;
        } catch (const std::exception &error) {
            qWarning().noquote() << "[Preparation] Unavailable:" << messageOf(error);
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

void PreparationService::stop()
{
    if (m_thread.isRunning()) {
        if (PreparationWorker *worker = m_worker) {
            QMetaObject::invokeMethod(worker, [worker]() { worker->close(); }, Qt::BlockingQueuedConnection);
        }

        m_thread.quit();
        m_thread.wait();
    }

    m_database.close();

    if (m_ready) {
        m_ready = false;
        emit readyChanged();
    }
}

void PreparationService::poke(const QString &libraryId)
{
    if (PreparationWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, libraryId]() { worker->poke(libraryId); });
    }
}

void PreparationService::onSnapshot(const QString &libraryId, const QVariantMap &snapshot)
{
    // An empty snapshot: the Library was archived or deleted.
    if (snapshot.isEmpty()) {
        if (m_snapshots.remove(libraryId) == 0) {
            return;
        }
    } else {
        m_snapshots.insert(libraryId, snapshot);
    }
    ++m_revision;
    emit changed(libraryId);
}

void PreparationService::noteCatalogChanged(const QString &libraryId)
{
    if (PreparationWorker *worker = m_worker; worker && !libraryId.isEmpty()) {
        QMetaObject::invokeMethod(worker, [worker, libraryId]() { worker->noteCatalog(libraryId); });
    }
}

void PreparationService::setInteractiveBusy(bool busy)
{
    if (PreparationWorker *worker = m_worker) {
        QMetaObject::invokeMethod(worker, [worker, busy]() {
            worker->setInteractiveBusy(busy);
            worker->poke();
        });
    }
}

void PreparationService::noteSemanticStatus(const QString &libraryId, const QVariantMap &status)
{
    const QString lifecycle = status.value(QStringLiteral("lifecycle")).toString();

    if (PreparationWorker *worker = m_worker; worker && !libraryId.isEmpty() && !lifecycle.isEmpty()) {
        QMetaObject::invokeMethod(worker, [worker, libraryId, lifecycle]() { worker->noteSemantic(libraryId, lifecycle); });
    }

    ++m_revision;
    emit changed(libraryId);
}

namespace
{
QVariantMap stageOf(const QString &id, const QString &label, const QString &status, const QString &detail, double progress = -1)
{
    QVariantMap stage{{QStringLiteral("id"), id}, {QStringLiteral("label"), label}, {QStringLiteral("status"), status}, {QStringLiteral("detail"), detail}};

    if (progress >= 0) {
        stage.insert(QStringLiteral("progress"), std::clamp(progress, 0.0, 1.0));
    }

    return stage;
}

// Stages that hold the Library's initial preparation up (as opposed to
// "off" or "completed").
bool unfinished(const QString &status)
{
    return status != QStringLiteral("completed") && status != QStringLiteral("partial") && status != QStringLiteral("off")
        && status != QStringLiteral("cancelled");
}

bool needsPerson(const QString &status)
{
    return (status.startsWith(QStringLiteral("needs-")) && status != QStringLiteral("needs-approval")) || status == QStringLiteral("failed");
}
}

QVariantMap PreparationService::library(const QString &libraryId)
{
    const QVariantMap snapshot = m_snapshots.value(libraryId);

    if (snapshot.isEmpty()) {
        poke(libraryId);
        return {{QStringLiteral("libraryId"), libraryId}, {QStringLiteral("status"), QStringLiteral("queued")}, {QStringLiteral("usable"), true}};
    }

    QVariantMap result = snapshot;
    const bool paused = snapshot.value(QStringLiteral("paused")).toBool();
    const QVariantMap keyword = snapshot.value(QStringLiteral("keyword")).toMap();
    const QVariantMap policy = snapshot.value(QStringLiteral("policy")).toMap();
    const QVariantMap pass = snapshot.value(QStringLiteral("librarian")).toMap();
    const QVariantMap semantic = m_hooks.semanticStatus ? m_hooks.semanticStatus(libraryId) : QVariantMap();
    const QString semanticLifecycle = semantic.value(QStringLiteral("lifecycle")).toString();
    QVariantList stages;

    // Catalog.
    const QString catalogError = snapshot.value(QStringLiteral("lastError")).toString();
    const bool cataloged = snapshot.value(QStringLiteral("lastCatalogAt")).typeId() == QMetaType::QString;
    stages.append(stageOf(Stage::catalog, QStringLiteral("Files"), !catalogError.isEmpty() ? QStringLiteral("failed") : (cataloged ? QStringLiteral("completed") : QStringLiteral("running")),
                          !catalogError.isEmpty() ? catalogError : QStringLiteral("%1 files").arg(snapshot.value(QStringLiteral("assessment")).toMap().value(QStringLiteral("files"), keyword.value(QStringLiteral("textFiles"))).toInt())));

    // Keyword index. Files that couldn't be read are counted, never hidden:
    // "partial" when some are searchable and some not, "failed" when the
    // indexing itself stopped.
    const int textFiles = keyword.value(QStringLiteral("textFiles")).toInt();
    const int pending = keyword.value(QStringLiteral("pendingFiles")).toInt();
    const int failedFiles = keyword.value(QStringLiteral("failedFiles")).toInt();
    const int indexedFiles = keyword.value(QStringLiteral("indexedFiles"), textFiles - pending - failedFiles).toInt();
    const QString keywordError = snapshot.value(QStringLiteral("keywordError")).toString();
    const bool keywordDone = keywordError.isEmpty() && snapshot.value(QStringLiteral("keywordCompletedAt")).typeId() == QMetaType::QString && pending == 0;
    QString keywordStatus = keywordDone ? (failedFiles > 0 ? QStringLiteral("partial") : QStringLiteral("completed")) : QStringLiteral("running");
    QString keywordDetail = keywordDone ? QStringLiteral("%1 text files").arg(textFiles) : QStringLiteral("%1 of %2 files").arg(textFiles - pending).arg(textFiles);

    if (!keywordError.isEmpty()) {
        keywordStatus = QStringLiteral("failed");
        keywordDetail = keywordError;
    } else if (failedFiles > 0) {
        keywordDetail = QStringLiteral("%1 of %2 text files searchable · %3 couldn't be read").arg(indexedFiles).arg(textFiles).arg(failedFiles);
    }

    if (!keywordDone && keywordError.isEmpty() && snapshot.value(QStringLiteral("yielding")).toBool()) {
        keywordStatus = QStringLiteral("waiting-chat");
    }

    stages.append(stageOf(Stage::keyword, QStringLiteral("Keyword search"), cataloged ? keywordStatus : QStringLiteral("queued"), keywordDetail,
                          textFiles > 0 ? double(textFiles - pending) / textFiles : (keywordDone ? 1.0 : 0.0)));

    // Semantic index.
    QString semanticStatus = semanticLifecycle.isEmpty() ? QStringLiteral("queued") : semanticLifecycle;
    QString semanticDetail;

    if (semanticLifecycle == QStringLiteral("off") || semanticLifecycle.isEmpty()) {
        const QString reason = policy.value(QStringLiteral("semanticReason")).toString();
        semanticStatus = reason == QStringLiteral("approval") ? QStringLiteral("needs-approval") : QStringLiteral("off");
        semanticDetail = reason == QStringLiteral("approval") ? QStringLiteral("Needs your approval to send text to %1").arg(m_hooks.embeddingDestination == QStringLiteral("openai") ? QStringLiteral("OpenAI") : m_hooks.embeddingDestination)
                         : reason == QStringLiteral("scope")  ? QStringLiteral("Off for this Library")
                                                              : QStringLiteral("Off");
    } else {
        const int sources = semantic.value(QStringLiteral("sources")).toInt();
        const int left = semantic.value(QStringLiteral("pending")).toInt();
        semanticDetail = left > 0 ? QStringLiteral("%1 passages left").arg(left) : QStringLiteral("%1 passages").arg(sources);
    }

    {
        const int sources = semantic.value(QStringLiteral("sources")).toInt();
        const int left = semantic.value(QStringLiteral("pending")).toInt();
        stages.append(stageOf(Stage::semantic, QStringLiteral("Semantic search"), semanticStatus, semanticDetail,
                              sources + left > 0 ? double(sources) / (sources + left) : -1));
    }

    // Librarian.
    QString librarianStatus;
    QString librarianDetail;
    const QString passStatus = pass.value(QStringLiteral("status")).toString();

    if (pass.isEmpty()) {
        const QString reason = policy.value(QStringLiteral("librarianReason")).toString();
        librarianStatus = reason == QStringLiteral("approval") ? QStringLiteral("needs-approval") : (policy.value(QStringLiteral("librarian")).toBool() ? QStringLiteral("queued") : QStringLiteral("off"));
        librarianDetail = librarianStatus == QStringLiteral("needs-approval") ? QStringLiteral("Needs your approval to use OpenAI")
                          : librarianStatus == QStringLiteral("queued")       ? QStringLiteral("Starts after indexing")
                                                                              : QStringLiteral("Off");
    } else {
        const int total = pass.value(QStringLiteral("stepsTotal")).toInt();
        const int done = pass.value(QStringLiteral("stepsDone")).toInt();
        librarianDetail = QStringLiteral("%1 of %2 steps").arg(done).arg(total);

        if (passStatus == QStringLiteral("waiting")) {
            static const QHash<QString, QString> statuses{
                {QStringLiteral("authorization"), QStringLiteral("needs-authorization")},
                {QStringLiteral("budget"), QStringLiteral("waiting-budget")},
                {QStringLiteral("approval"), QStringLiteral("needs-approval")},
                {QStringLiteral("retry"), QStringLiteral("waiting-retry")},
                {QStringLiteral("credential"), QStringLiteral("needs-credential")},
                {QStringLiteral("failed"), QStringLiteral("failed")},
            };
            librarianStatus = statuses.value(pass.value(QStringLiteral("waitReason")).toString(), QStringLiteral("failed"));
            librarianDetail = pass.value(QStringLiteral("message")).toString();
        } else if (passStatus == QStringLiteral("completed")) {
            librarianStatus = QStringLiteral("completed");
        } else if (passStatus == QStringLiteral("cancelled")) {
            librarianStatus = QStringLiteral("cancelled");
        } else {
            librarianStatus = QStringLiteral("running");
        }

        result.insert(QStringLiteral("librarianProgress"), total > 0 ? double(done) / total : 0.0);
    }

    stages.append(stageOf(Stage::librarian, QStringLiteral("Librarian research"), librarianStatus, librarianDetail,
                          pass.isEmpty() ? -1 : result.value(QStringLiteral("librarianProgress")).toDouble()));

    // The Library's headline: the first stage still under way.
    QString stage = Stage::maintaining;
    QString status = QStringLiteral("completed");
    QVariantList attention;

    for (const QVariant &value : stages) {
        const QVariantMap item = value.toMap();
        const QString itemStatus = item.value(QStringLiteral("status")).toString();

        // An unapproved cloud policy is an offer, not a problem: it shows
        // once at the top of Background Activity, never as "needs you".
        if ((needsPerson(itemStatus) && itemStatus != QStringLiteral("needs-approval")) || itemStatus == QStringLiteral("waiting-budget")) {
            attention.append(item);
        }

        if (stage == Stage::maintaining && unfinished(itemStatus) && itemStatus != QStringLiteral("needs-approval")) {
            stage = item.value(QStringLiteral("id")).toString();
            status = itemStatus;
        }
    }

    if (paused) {
        status = QStringLiteral("paused");
    }

    const bool initialDone = snapshot.value(QStringLiteral("initialCompletedAt")).typeId() == QMetaType::QString;
    QString headline;

    if (paused) {
        headline = QStringLiteral("Paused");
    } else if (!catalogError.isEmpty()) {
        headline = QStringLiteral("Couldn't read the folder");
    } else if (!cataloged) {
        headline = QStringLiteral("Finding files");
    } else if (!keywordError.isEmpty()) {
        headline = QStringLiteral("Browsable · keyword search failed");
    } else if (stage == Stage::keyword) {
        headline = QStringLiteral("Ready to browse · indexing %1%").arg(textFiles > 0 ? (100 * (textFiles - pending)) / textFiles : 0);
    } else if (stage == Stage::semantic) {
        headline = needsPerson(status) ? QStringLiteral("Keyword search ready · semantic search needs you") : QStringLiteral("Keyword search ready · semantic indexing");
    } else if (stage == Stage::librarian) {
        headline = needsPerson(status) || status == QStringLiteral("waiting-budget") ? QStringLiteral("Search ready · librarian waiting") : QStringLiteral("Search ready · librarian researching");
    } else {
        headline = semanticLifecycle == QStringLiteral("completed") ? QStringLiteral("Ready") : QStringLiteral("Ready · keyword search");
    }

    if (keywordStatus == QStringLiteral("partial") && !paused && catalogError.isEmpty()) {
        headline += QStringLiteral(" · %1 %2 couldn't be read").arg(failedFiles).arg(failedFiles == 1 ? QStringLiteral("file") : QStringLiteral("files"));
    }

    result.insert(QStringLiteral("stages"), stages);
    result.insert(QStringLiteral("stage"), stage);
    result.insert(QStringLiteral("status"), status);
    result.insert(QStringLiteral("attention"), attention);
    result.insert(QStringLiteral("headline"), headline);
    result.insert(QStringLiteral("initialComplete"), initialDone);
    // Browsing and reading never wait for preparation.
    result.insert(QStringLiteral("usable"), true);
    // Searchable once the index is complete, even if some files couldn't
    // be read (they are counted in the keyword stage).
    result.insert(QStringLiteral("searchable"), keywordDone);
    result.insert(QStringLiteral("unreadableFiles"), failedFiles);
    result.insert(QStringLiteral("semantic"), semantic);

    try {
        result.insert(QStringLiteral("spending"), SpendingLedger::libraryOverview(m_database, libraryId, now()));
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation] Spending unreadable:" << messageOf(error);
    }

    return result;
}

QVariantMap PreparationService::overview()
{
    QVariantList libraries;
    QVariantList active;
    QVariantList attention;
    QStringList ids = m_snapshots.keys();
    std::sort(ids.begin(), ids.end(), [this](const QString &left, const QString &right) {
        return m_snapshots.value(left).value(QStringLiteral("name")).toString().compare(m_snapshots.value(right).value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });

    for (const QString &id : ids) {
        const QVariantMap value = library(id);
        libraries.append(value);
        const QString status = value.value(QStringLiteral("status")).toString();

        if (status != QStringLiteral("completed") && status != QStringLiteral("paused")) {
            active.append(id);
        }

        if (!value.value(QStringLiteral("attention")).toList().isEmpty()) {
            attention.append(id);
        }
    }

    int offered = 0;

    for (const QVariant &value : libraries) {
        for (const QVariant &stage : value.toMap().value(QStringLiteral("stages")).toList()) {
            offered += stage.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("needs-approval") ? 1 : 0;
        }
    }

    QVariantMap result{
        {QStringLiteral("libraries"), libraries},
        // Stages the cloud policy would start once approved.
        {QStringLiteral("awaitingApproval"), offered},
        {QStringLiteral("active"), active},
        {QStringLiteral("attention"), attention},
        {QStringLiteral("embedding"), QVariantMap{{QStringLiteral("destination"), m_hooks.embeddingDestination}, {QStringLiteral("model"), m_hooks.embeddingModel}}},
    };

    try {
        result.insert(QStringLiteral("profile"), SpendingLedger::profileOverview(m_database, now()));
        result.insert(QStringLiteral("settings"), BackgroundSettings::load(m_database).toVariant());
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation] Overview unreadable:" << messageOf(error);
    }

    return result;
}

void PreparationService::pause(const QString &libraryId)
{
    try {
        m_database.transaction([&]() { setPaused(m_database, libraryId, true, now()); });
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation]" << messageOf(error);
        return;
    }

    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("paused"), {});

    if (m_hooks.pauseSemantic) {
        m_hooks.pauseSemantic(libraryId);
    }
    if (m_hooks.pauseLibrarians) {
        m_hooks.pauseLibrarians(libraryId);
    }

    poke(libraryId);
}

void PreparationService::resume(const QString &libraryId)
{
    try {
        m_database.transaction([&]() { setPaused(m_database, libraryId, false, now()); });
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation]" << messageOf(error);
        return;
    }

    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("resumed"), {});

    if (m_hooks.resumeSemantic) {
        m_hooks.resumeSemantic(libraryId);
    }
    if (m_hooks.resumeLibrarians) {
        m_hooks.resumeLibrarians(libraryId);
    }

    poke(libraryId);
}

void PreparationService::cancel(const QString &libraryId)
{
    try {
        if (const auto pass = initialPass(m_database, libraryId); pass && m_hooks.cancelLibrarianRun) {
            const QString runId = pass->value(QStringLiteral("runId")).toString();
            if (!runId.isEmpty()) {
                m_hooks.cancelLibrarianRun(runId);
            }
        }

        m_database.transaction([&]() { cancelInitialPass(m_database, libraryId, now()); });
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation]" << messageOf(error);
    }

    if (m_hooks.cancelSemantic) {
        m_hooks.cancelSemantic(libraryId);
    }

    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("cancelled"), {});
    poke(libraryId);
}

void PreparationService::retry(const QString &libraryId)
{
    try {
        m_database.transaction([&]() {
            setError(m_database, libraryId, {}, now());
            setKeywordError(m_database, libraryId, {}, now());
            retryInitialPass(m_database, libraryId, now());
        });
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation]" << messageOf(error);
    }

    if (m_hooks.retrySemantic) {
        m_hooks.retrySemantic(libraryId);
    }

    poke(libraryId);
}

QVariantMap PreparationService::approveMore(const QString &libraryId, const QString &purpose, double usd)
{
    if (purpose != SpendingLedger::Purpose::embeddings && purpose != SpendingLedger::Purpose::librarian) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Unknown purpose.")}};
    }

    if (!(usd > 0) || usd > 1000) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Choose an amount between $0.01 and $1,000.")}};
    }

    QVariantMap grant;

    try {
        grant = m_database.transaction([&]() {
            const QString phase = SpendingLedger::phaseFor(m_database, libraryId, purpose);
            return SpendingLedger::grant(m_database, libraryId, purpose, phase, usd, 0, QStringLiteral("Approved in Background Activity"), now());
        });

        if (purpose == SpendingLedger::Purpose::librarian) {
            m_database.transaction([&]() { retryInitialPass(m_database, libraryId, now()); });
        }
    } catch (const std::exception &error) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), messageOf(error)}};
    }

    if (purpose == SpendingLedger::Purpose::embeddings && m_hooks.resumeSemantic) {
        m_hooks.resumeSemantic(libraryId);
    }

    poke(libraryId);
    return {{QStringLiteral("ok"), true}, {QStringLiteral("grant"), grant}};
}

bool PreparationService::semanticStillAllowed(const QString &libraryId)
{
    if (m_hooks.embeddingDestination == QStringLiteral("local")) {
        return true;
    }

    try {
        const auto current = state(m_database, libraryId);
        return current && current->cloudEmbeddingsDestination == m_hooks.embeddingDestination
            && policyFor(*current, BackgroundSettings::load(m_database), m_hooks.embeddingDestination).value(QStringLiteral("semantic")).toBool();
    } catch (const std::exception &error) {
        qWarning().noquote() << "[Preparation]" << messageOf(error);
        return false;
    }
}

QVariantMap PreparationService::settings()
{
    try {
        return BackgroundSettings::load(m_database).toVariant();
    } catch (const std::exception &error) {
        return {{QStringLiteral("error"), messageOf(error)}};
    }
}

QVariantMap PreparationService::saveSettings(const QVariantMap &changes)
{
    QVariantMap result;
    Withdrawal withdrawal;

    try {
        result = m_database.transaction([&]() {
            QVariantMap saved = BackgroundSettings::save(m_database, changes);

            if (saved.value(QStringLiteral("ok")).toBool()) {
                // In the same transaction: once the new settings are stored,
                // no Library keeps consent they no longer give.
                withdrawal = withdrawUncovered(m_database, BackgroundSettings::load(m_database), m_hooks.embeddingDestination, now());
            }

            return saved;
        });
    } catch (const std::exception &error) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), messageOf(error)}};
    }

    // Stop what is in flight: an embedding request or a librarian call.
    for (const QString &libraryId : std::as_const(withdrawal.semantic)) {
        if (m_hooks.disableSemantic) {
            m_hooks.disableSemantic(libraryId);
        } else if (m_hooks.cancelSemantic) {
            m_hooks.cancelSemantic(libraryId);
        }
    }

    for (const QString &runId : std::as_const(withdrawal.runIds)) {
        if (m_hooks.cancelLibrarianRun) {
            m_hooks.cancelLibrarianRun(runId);
        }
    }

    if (!withdrawal.isEmpty()) {
        result.insert(QStringLiteral("withdrawn"), QVariantMap{
            {QStringLiteral("semantic"), withdrawal.semantic},
            {QStringLiteral("librarian"), withdrawal.librarian},
        });
    }

    if (result.value(QStringLiteral("ok")).toBool()) {
        LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("settings-saved"), {{QStringLiteral("keys"), QStringList(changes.keys()).join(QLatin1Char(','))}});

        if (m_hooks.applySemanticSettings) {
            m_hooks.applySemanticSettings();
        }

        if (PreparationWorker *worker = m_worker) {
            QMetaObject::invokeMethod(worker, [worker, ids = m_snapshots.keys()]() {
                worker->reloadSettings();
                for (const QString &id : ids) {
                    worker->poke(id);
                }
            });
        }
    }

    return result;
}
}

#include "preparation_service.moc"
