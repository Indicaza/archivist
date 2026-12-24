#pragma once

#include "Core/Domains/Orchestration/task_runner.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>

class QNetworkAccessManager;
class StudioLabWorker;

// Where Studio drafts are tried out. Every run, a message to one draft
// agent or the whole harness on an objective, happens in its own disposable
// profile (harness_profile.h): its own database, one Library per scope
// holding only that scope's fixture files, the draft's personalities written
// as files, and a snapshot of each saved Agent a member is bound to (same
// id, that definition only: never its chats, memories or tasks). It goes through the same
// HarnessRuns and TaskRunner as any harness, so every runtime rule
// (permissions, review gates, budgets, connections) applies unchanged, and
// nothing reaches the person's chats, Agents, memories or Libraries. The
// profile is deleted when the run ends; what the Studio keeps is the summary.
//
// The lab never writes the main database. It reads it only for provider
// connections, as the task service does.
namespace StudioLabPlan
{
struct Authorization
{
    bool paid = false;
    qint64 maxSpendMicros = 0;
};

// The document one private conversation runs: only `memberId`, as the
// coordinator, with nobody to delegate to and no reviewers. Its text, engine
// and Library scopes are the draft's.
[[nodiscard]] QVariantMap soloDocument(const QVariantMap &document, const QString &memberId);
// The objective for the next reply: the conversation so far (this agent's
// own, nothing else) and the new message. Old turns are dropped first when
// it would not fit.
[[nodiscard]] QVariantMap talkObjective(const QString &memberName, const QVariantList &history, const QString &message);
[[nodiscard]] QVariantMap testObjective(const QString &objective);
// A one-agent document for trying an Agent definition outside the Studio
// (the Workbench editor's Try panel): one member bound to `agentId`, which
// the run's request carries as a snapshot of `definition`. Its permissions
// are the definition's, without delegation.
[[nodiscard]] QVariantMap trialDocument(const QVariantMap &definition, const QString &agentId);
[[nodiscard]] QVariantMap withObjective(const QVariantMap &document, const QVariantMap &objective);

// What the run would cost at most, and whether it sends paid requests:
// {paid, providers[], models {member: "provider/model"}, capMicros}.
// A member bound to a saved Agent runs that Agent's engine, read from
// `snapshots` {agentId: definition}.
[[nodiscard]] QVariantMap costProfile(const QVariantMap &document, const QVariantMap &snapshots = {});
// The document as it may run under `authorization`: budgets are lowered to
// the allowed spend, never raised. nullopt with `refusal` {code, message}
// when it may not run (PAID_NOT_AUTHORIZED, NOT_EXECUTABLE).
[[nodiscard]] std::optional<QVariantMap> authorized(const QVariantMap &document, const Authorization &authorization, QVariantMap *refusal, const QVariantMap &snapshots = {});
// The bound Agents a document needs snapshots of: every member's agentId.
[[nodiscard]] QStringList boundAgents(const QVariantMap &document);

// HarnessRuns::report as the Studio shows it: {status, outcome {summary,
// result}, usage {inputTokens, outputTokens, costMicros}, latencyMs,
// tasks [{id, memberId, title, status, reason, depth, parentTaskId,
// inputTokens, outputTokens, costMicros, durationMs, summary}],
// tools [{memberId, taskId, toolId, status, durationMs, errorCode}],
// errors [{memberId, message}], artifacts [{memberId, kind, ref, summary}]}
[[nodiscard]] QVariantMap summarize(const QVariantMap &report, qint64 latencyMs);
}

class StudioLab final : public QObject
{
    Q_OBJECT

public:
    struct Request
    {
        QString runId;
        // "talk" or "test".
        QString kind;
        // The document to run, objective included (see StudioLabPlan).
        QVariantMap document;
        StudioLabPlan::Authorization authorization;
        // {agentId: definition} for every bound member (boundAgents), read
        // from the main profile when the run starts. A member that has none
        // fails the run with HARNESS_BINDING.
        QVariantMap snapshots;
        // {scope: [{name, text}]}: the files each Library scope starts with.
        QVariantMap fixtures;
        int timeoutSeconds = 300;
    };
    // Tests replace the provider with a scripted model.
    using ModelFactory = std::function<std::unique_ptr<TaskModel>(QNetworkAccessManager *network)>;

    explicit StudioLab(QObject *parent = nullptr);
    ~StudioLab() override;

    // `labRoot` holds one folder per run; `mainDatabasePath` is read for
    // provider connections only.
    void configure(const QString &labRoot, const QString &mainDatabasePath);
    void setModelFactory(ModelFactory factory);

    void start(const Request &request);
    void cancel(const QString &runId);
    // Cancels everything and waits for the lab thread.
    void shutdown();

signals:
    // {memberId, title, status, taskId}: a task of the run changed.
    void progress(const QString &runId, const QVariantMap &event);
    // status: completed, failed, cancelled or refused.
    void finished(const QString &runId, const QString &status, const QVariantMap &result, const QString &errorCode, const QString &errorMessage);

private:
    QThread m_thread;
    QPointer<StudioLabWorker> m_worker;
};
