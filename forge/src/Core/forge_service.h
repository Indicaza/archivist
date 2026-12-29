#pragma once

// The one place Forge's operations and their rules live
// (FORGE.md#agent-capability-contract). The window, the command line and
// the agent interface all call this class; none of them decides what is
// allowed. Every call returns a JSON object: {ok, result} or {ok: false,
// error: {category, message, hint}}.
//
// Policy, deterministic and independent of any model's instructions:
//   - Agents may read everything except personal data, build and verify
//     Experimental candidates, launch and stop non-Stable installations,
//     cancel their own operations, compare, and clean Experimental
//     leftovers. They can *request* a promotion, rollback or recovery,
//     which waits for a person.
//   - Only a person can approve (in the Forge window, or at an interactive
//     terminal), change settings, import data, remove a protected
//     installation or touch Stable.
//   - Approvals bind to the exact request (candidate and artifact hash) and
//     are used once.

#include "forge_backup.h"
#include "forge_install.h"
#include "forge_jobs.h"
#include "forge_records.h"
#include "forge_sources.h"

#include <QJsonArray>

namespace Forge
{
class Service
{
public:
    Service(Home home, Actor actor);

    [[nodiscard]] const Home &home() const { return m_home; }
    [[nodiscard]] const Actor &actor() const { return m_actor; }
    // Workers start in-process instead of as a detached program (tests).
    void setInlineWorkers(bool inlineWorkers) { m_inlineWorkers = inlineWorkers; }

    // Reading ---------------------------------------------------------------
    QJsonObject status();
    QJsonObject installations();
    QJsonObject installation(const QString &id);
    QJsonObject sources(const QString &filter = {});
    QJsonObject fetchSources();
    QJsonObject resolveSource(const QString &spec);
    QJsonObject operations(int limit = 50);
    QJsonObject operation(const QString &id);
    QJsonObject operationLog(const QString &id, qint64 maxBytes = 65536);
    QJsonObject compare(const QString &candidate, const QString &baseline = {});
    QJsonObject diagnostics(const QString &id);
    QJsonObject storage(bool measure = true);
    QJsonObject cleanupPlan();
    Result<QStringList> stableProfilePaths() const;
    static bool touchesStable(const QJsonObject &item, const QStringList &paths);
    QJsonObject approvals();
    QJsonObject settings();
    QJsonObject capabilities();

    // Acting -----------------------------------------------------------------
    QJsonObject build(const QString &spec, const QString &channel, const QString &label = {}, bool verifyAfter = true, bool allowDirty = true);
    QJsonObject verify(const QString &id, bool lab = true);
    QJsonObject cancel(const QString &operationId);
    QJsonObject launch(const QString &id);
    QJsonObject stop(const QString &id);
    QJsonObject promote(const QString &candidate, bool stopStable, bool launchAfter, const QString &reason = {});
    QJsonObject rollback(const QString &target, bool stopStable, bool launchAfter, const QString &reason = {});
    QJsonObject recover(const QString &operationId);
    QJsonObject importDevelopmentData(const QString &database, bool replace);
    // A person's decision on a pending request. `confirmedInteractively`
    // says the caller saw the request and confirmed it (the window, or a
    // terminal prompt); without it nothing is approved.
    QJsonObject decide(const QString &approvalId, bool approve, bool confirmedInteractively);
    QJsonObject cleanup(const QJsonArray &itemIds);
    QJsonObject remove(const QString &id);
    QJsonObject setPinned(const QString &id, bool pinned);
    QJsonObject updateSettings(const QJsonObject &changes);

    // Why an installation must not be removed, or empty.
    QString protectedReason(const Installation &installation, const QString &removalId = {});

    static QJsonObject ok(const QJsonValue &result);
    static QJsonObject failure(const Error &error);

private:
    QJsonObject startOperation(const QString &kind, const QJsonObject &request, const QList<Stage> &stages, const QString &installation,
                               const QString &summary);
    QJsonObject requestApproval(const QString &kind, const QJsonObject &request, const QString &reason);
    QJsonObject approveAndStart(const QString &kind, const QJsonObject &request, const QString &reason);
    QJsonObject describe(const Installation &installation, bool detailed);
    Settings loadSettingsOrDefault();
    QSet<QString> stableHistory();

    Home m_home;
    Actor m_actor;
    bool m_inlineWorkers = false;
};

QList<Stage> buildStages();
QList<Stage> verifyStages();
} // namespace Forge
