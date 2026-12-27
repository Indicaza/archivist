#pragma once

#include <QObject>
#include <QTimer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class CoreDatabase;

// The Tools and Skills view (archivist.toolbox): every tool and skill
// Archivist offers, how they have performed, the Quartermaster's findings
// and the improvement requests waiting for a person (Core: Improvement,
// IMPROVEMENT.md). Reads go through the UI-thread reader; each change is
// one write job, then a reload. Approving, declining and promoting are a
// person's steps: no AI tool reaches them.
class ToolboxStore final : public QObject
{
    Q_OBJECT

    // [{id, name, family, description, permission (the Agent permission
    //   needed, "" for none), permissionTitle (as the agent editor names it), risk (read-only|safe-local-mutation|...),
    //   latency, sideEffects, core, calls, failed, p95Ms, lastUsedAt}]
    //   sorted by family, then id. Use counts cover the last 30 days.
    Q_PROPERTY(QVariantList tools READ tools NOTIFY changed)
    // [{name, description, source, trusted, version, valid, problems}]
    Q_PROPERTY(QVariantList skills READ skills NOTIFY changed)
    // Open findings first: [{id, kind, subject, severity, status, title,
    //   detail, evidence, requestId, lastSeenAt}]
    Q_PROPERTY(QVariantList findings READ findings NOTIFY changed)
    // Requests still in play first: [{id, kind, subject, status, title,
    //   outcome, limitation, suggestion, benefit, occurrences, requestedBy,
    //   candidate, evaluation, eligibility, needsExport, updatedAt}].
    //   evaluation is the Lab's record of the current candidate's run
    //   (Toolsmith::reconcile): state (queued | preparing | running |
    //   evaluating | completed | failed | cancelled | stopped | interrupted |
    //   none), runId, verdict, summary, evidence, improved, regressed, gates,
    //   scripted, history. eligibility is Toolsmith::eligibility:
    //   {eligible, needsDecision, blockers, decisions, verdict, evidence}.
    Q_PROPERTY(QVariantList requests READ requests NOTIFY changed)
    // {tools, skills, findings (open), requests (waiting on a person)}
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY changed)
    // MCP servers the person connected (Mcp/MCP.md), from their file:
    //   [{id, command, enabled, tools, offered: [name], withheld: [name],
    //     refreshedAt, protocolVersion, lastError}]
    Q_PROPERTY(QVariantList servers READ servers NOTIFY changed)
    // That file, as a file: URL, for the person to open and edit.
    Q_PROPERTY(QString serversFileUrl READ serversFileUrl CONSTANT)
    // Problems in that file (servers skipped and why).
    Q_PROPERTY(QStringList serverProblems READ serverProblems NOTIFY changed)
    // What the last review said it couldn't judge: [string]
    Q_PROPERTY(QStringList insufficient READ insufficient NOTIFY changed)
    Q_PROPERTY(QString reviewedAt READ reviewedAt NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit ToolboxStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList tools() const { return m_tools; }
    [[nodiscard]] QVariantList skills() const { return m_skills; }
    [[nodiscard]] QVariantList findings() const { return m_findings; }
    [[nodiscard]] QVariantList requests() const { return m_requests; }
    [[nodiscard]] QVariantMap counts() const { return m_counts; }
    [[nodiscard]] QStringList insufficient() const { return m_insufficient; }
    [[nodiscard]] QVariantList servers() const { return m_servers; }
    [[nodiscard]] QString serversFileUrl() const;
    [[nodiscard]] QStringList serverProblems() const { return m_serverProblems; }
    [[nodiscard]] QString reviewedAt() const { return m_reviewedAt; }
    [[nodiscard]] bool busy() const { return m_busy; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }

    Q_INVOKABLE void reload();
    // Runs the Quartermaster over the last 30 days and records its findings.
    Q_INVOKABLE void review();
    Q_INVOKABLE void dismissFinding(const QString &findingId);
    // Files a request for a finding, prefilled from its evidence.
    Q_INVOKABLE void requestFromFinding(const QString &findingId);
    // approve | decline | withdraw
    Q_INVOKABLE void decide(const QString &requestId, const QString &decision);
    // Makes an evaluated candidate the person's skill. An improved built-in
    // skill needs exportFolder (a file: URL or path) to write it to.
    // Promotion follows Toolsmith::eligibility: refused with blockers; with
    // decisions (no improvement shown, scripted evidence only) it needs
    // acceptLimits, which is recorded with the Lab's verdict unchanged.
    Q_INVOKABLE void promote(const QString &requestId, const QString &exportFolder = {}, bool acceptLimits = false, const QString &note = {});
    // Starts (or retries) the Lab evaluation of a request's candidate with
    // free scripted models, launched like every Lab run. Results arrive
    // through the Lab's records (sync()).
    Q_INVOKABLE void evaluate(const QString &requestId);
    // Brings requests up to date with the Lab's records (Toolsmith::reconcile);
    // runs on a timer, faster while an evaluation is running.
    Q_INVOKABLE void sync();
    // Starts the server, lists its tools and caches them in the file, off
    // the UI thread. New tools are offered from the next start of Archivist.
    Q_INVOKABLE void refreshServer(const QString &serverId);
    Q_INVOKABLE void clearError();

signals:
    void changed();
    void busyChanged();
    void errorMessageChanged();

private:
    using Job = std::function<QVariant(CoreDatabase &)>;
    void mutate(Job job, const char *operation, std::function<void(const QVariant &)> done = {});
    void setError(const QString &message);

    QVariantList m_tools;
    QVariantList m_skills;
    QVariantList m_findings;
    QVariantList m_requests;
    QVariantMap m_counts;
    QStringList m_insufficient;
    QVariantList m_servers;
    QStringList m_serverProblems;
    QString m_reviewedAt;
    bool m_busy = false;
    bool m_syncing = false;
    bool m_synced = false;
    QString m_errorMessage;
    QTimer m_sync;
};
