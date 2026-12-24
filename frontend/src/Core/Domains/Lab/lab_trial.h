#pragma once

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_fixtures.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>

class AIRuntime;

// One trial: one variant answering one case once (LAB.md, "Trials").
//
// The trial runs the production chat path, unchanged: AIRuntime on a fresh
// copy of the snapshot profile, the variant's Agent (engine, instructions,
// Context Compiler and config, permissions), the case's Library and Hat.
// Every request the runtime makes goes to the run's Gateway, which enforces
// the limits and records what was sent. Afterwards the trial reads back
// what the runtime stored (answer, context manifest, tool executions) and
// what the gateway saw (requests, usage), and becomes a record:
//
//   {trialId, index, variantId, caseId, repetition, seed, status, error,
//    question, answer, agentPersonality, hat {id, name, communication},
//    received {sources [{path, library, kind, tokens, text, via}], paths, text},
//    manifest, warnings, compiler, toolCalls [{tool, status, error}],
//    requests [{route, endpoint, status, refused, refusal, firstByteMs,
//               durationMs, inputTokens, outputTokens, cachedTokens, body}],
//    usage {reported, requests, attempts, inputTokens, outputTokens,
//           cachedTokens, refusedRequests, costMicros, costBasis},
//    timing {ttftMs, latencyMs, compileMs, retrievalMs, setupMs},
//    events [{type, atMs}]}
//
// Findings and metrics are added by the engine.
namespace Lab
{
class Gateway;

// Points every AI request of a trial database at the run's gateway. The
// resolver is installed once per process (AIProvider::setConnectionOverride);
// a database that isn't a registered trial gets a connection that can't
// reach anything, so nothing in the lab process ever falls back to a saved
// or ambient key.
namespace Connections
{
void install();
void registerTrial(const QString &databasePath, const QString &engineProvider, const AIProvider::OpenAIConfig &engine,
                   const AIProvider::OpenAIConfig &mock);
void unregisterTrial(const QString &databasePath);
}

struct TrialSpec
{
    QString trialId;
    int index = 0;
    QVariantMap variant;   // lab_schema variants() entry
    QVariantMap testCase;  // dataset case
    int repetition = 0;
    quint64 seed = 0;
    QString directory;     // the trial's profile folder
    bool keepProfile = false;
    int timeoutMs = 120000;
};

// Where an engine's requests go: the agent's provider id, the gateway route,
// and whether that route speaks Chat Completions.
struct EngineRoute
{
    QString agentProvider;
    QString route;
    bool chatCompletions = false;
};
[[nodiscard]] EngineRoute engineRoute(const QVariantMap &engine);

// AgentRepository::createAgent input for a variant configuration.
[[nodiscard]] QVariantMap agentInput(const QVariantMap &config);

// What the model received, reconstructed from the recorded request bodies.
// `libraryNames` maps the names Archivist gave Libraries to dataset ids.
[[nodiscard]] QVariantMap receivedFromRequests(const QList<QJsonObject> &bodies, const QHash<QString, QString> &libraryIdsByArchivistId);

class TrialRunner final : public QObject
{
    Q_OBJECT

public:
    TrialRunner(Gateway *gateway, const Fixtures::Snapshot &snapshot, const Dataset &dataset, TrialSpec spec, QObject *parent = nullptr);
    ~TrialRunner() override;

    void start();
    void cancel(const QString &reason);
    [[nodiscard]] const TrialSpec &spec() const { return m_spec; }

signals:
    void finished(const QVariantMap &trial);

private:
    void onEvent(const QVariantMap &event);
    void finish(const QString &status, const QString &error);
    void waitForRecords(const QString &status, const QString &error, int waitedMs);
    QVariantMap collect(const QString &status, const QString &error);

    QPointer<Gateway> m_gateway;
    Fixtures::Snapshot m_snapshot;
    const Dataset &m_dataset;
    TrialSpec m_spec;
    Fixtures::TrialProfile m_profile;
    QString m_token;
    AIRuntime *m_runtime = nullptr;
    QString m_runId;
    QElapsedTimer m_clock;
    qint64 m_setupMs = 0;
    qint64 m_startedAt = -1;
    qint64 m_firstDeltaAt = -1;
    qint64 m_contextStartedAt = -1;
    qint64 m_contextMs = 0;
    qint64 m_retrievalStartedAt = -1;
    qint64 m_retrievalMs = 0;
    qint64 m_endedAt = -1;
    QVariantMap m_usage;
    QVariantList m_events;
    QString m_cancelReason;
    QTimer m_timeout;
    bool m_done = false;

};
}
