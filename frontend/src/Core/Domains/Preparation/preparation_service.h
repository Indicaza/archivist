#pragma once

#include "Core/Database/core_database.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QVariantMap>

#include <functional>

namespace Preparation
{
class PreparationWorker;

struct ServicePolicy
{
    // A Library's folder is walked again this often (the shown Library is
    // also scanned whenever a person opens it).
    int catalogIntervalMs = 10 * 60 * 1000;
    // Pause between units of work while there is work, and the idle
    // interval when everything is prepared.
    int busyIntervalMs = 25;
    int idleIntervalMs = 15 * 1000;
    // While a chat streams (and yielding is on), keyword indexing waits.
    int yieldIntervalMs = 1500;
    int blockedIntervalMs = 3000; // after the database was busy
    // A librarian step held by something passing (provider backoff, a
    // pause, a failed run's one automatic retry) is tried again after this.
    int librarianRetryIntervalMs = 10 * 60 * 1000;
};

// The other services preparation drives. main.cpp gives the real ones
// (SemanticIndexService, KnowledgeService); tests give fakes and count.
struct Hooks
{
    QString embeddingDestination;
    QString embeddingModel;
    // Turns semantic indexing on for the Library. The semantic index must
    // call `authorized` inside the transaction that records consent and
    // grant nothing when it answers false (the approval was withdrawn after
    // the request was queued).
    using Authorizer = std::function<bool(CoreDatabase &database, const QString &destination)>;
    std::function<void(const QString &libraryId, Authorizer authorized)> enableSemantic;
    std::function<void(const QString &libraryId)> syncSemantic;
    std::function<void(const QString &libraryId)> pauseSemantic;
    std::function<void(const QString &libraryId)> resumeSemantic;
    std::function<void(const QString &libraryId)> cancelSemantic;
    // Turns semantic search off (stops a request in flight): the approval
    // that turned it on was withdrawn.
    std::function<void(const QString &libraryId)> disableSemantic;
    std::function<void(const QString &libraryId)> retrySemantic;
    std::function<QVariantMap(const QString &libraryId)> semanticStatus;
    std::function<void()> applySemanticSettings;
    std::function<void(const QString &libraryId)> wikiSourcesChanged;
    std::function<void()> wakeLibrarians;
    std::function<void(const QString &libraryId)> pauseLibrarians;
    std::function<void(const QString &libraryId)> resumeLibrarians;
    std::function<void(const QString &runId)> cancelLibrarianRun;
};

// Automatic Library preparation (QML singleton "Preparation"; see
// PREPARATION.md). Works through every Library on its own
// "ArchivistPreparation" thread, whichever Library or chat is shown:
// catalog, keyword index, assessment, then semantic indexing and the
// initial librarian pass as the background policy allows, then
// maintenance. Calls here return at once; snapshots arrive through
// changed().
class PreparationService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    // Bumped on every change so QML bindings re-read overview().
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    explicit PreparationService(Hooks hooks, ServicePolicy policy = {}, QObject *parent = nullptr);
    ~PreparationService() override;

    bool start(const QString &databasePath);
    void stop();
    // Tests move time.
    void setClock(std::function<QDateTime()> clock);

    [[nodiscard]] bool ready() const { return m_ready; }
    [[nodiscard]] int revision() const { return m_revision; }

    // {libraries: [library()...], profile (spending), settings, embedding,
    //  active (Libraries with work in progress), attention (needing a person)}
    Q_INVOKABLE QVariantMap overview();
    // The Library's snapshot, its semantic status and spending:
    // {libraryId, name, stage, status, usable, headline, detail, stages[],
    //  keyword{}, assessment{}, policy{}, librarian{}, semantic{}, spending{}}
    Q_INVOKABLE QVariantMap library(const QString &libraryId);

    // A person's pause: persisted and never lifted automatically.
    Q_INVOKABLE void pause(const QString &libraryId);
    Q_INVOKABLE void resume(const QString &libraryId);
    // Stops the semantic job and the initial librarian pass. Cataloging
    // and keyword indexing (free and local) carry on.
    Q_INVOKABLE void cancel(const QString &libraryId);
    Q_INVOKABLE void retry(const QString &libraryId);
    // "Approve $X more": a grant for this Library and purpose
    // ("embeddings" or "librarian") in its current phase. -> {ok, error, grant}
    Q_INVOKABLE QVariantMap approveMore(const QString &libraryId, const QString &purpose, double usd);

    // Background Activity > Settings (BackgroundSettings).
    Q_INVOKABLE QVariantMap settings();
    Q_INVOKABLE QVariantMap saveSettings(const QVariantMap &changes);

    // The shown Library was just scanned (LibraryStore): no need to walk it
    // again, and its keyword indexing goes first.
    Q_INVOKABLE void noteCatalogChanged(const QString &libraryId);
    void setInteractiveBusy(bool busy);
    // SemanticIndexService's status for a Library changed.
    void noteSemanticStatus(const QString &libraryId, const QVariantMap &status);

    // Opens Background Activity (on that Library, when given).
    Q_INVOKABLE void showActivity(const QString &libraryId = {}) { emit activityRequested(libraryId); }

signals:
    void readyChanged();
    void changed(const QString &libraryId);
    void activityRequested(const QString &libraryId);

private:
    void onSnapshot(const QString &libraryId, const QVariantMap &snapshot);
    void poke(const QString &libraryId = {});
    // Does the approval still cover turning this Library's semantic search on?
    bool semanticStillAllowed(const QString &libraryId);
    [[nodiscard]] QDateTime now() const;

    Hooks m_hooks;
    ServicePolicy m_policy;
    std::function<QDateTime()> m_clock;
    QThread m_thread;
    QPointer<PreparationWorker> m_worker;
    CoreDatabase m_database; // this thread's connection: settings, grants, spending
    QHash<QString, QVariantMap> m_snapshots;
    bool m_ready = false;
    int m_revision = 0;
};
}
