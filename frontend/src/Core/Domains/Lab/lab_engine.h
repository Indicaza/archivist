#pragma once

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_fixtures.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QLockFile>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <optional>

// The experiment engine (LAB.md, "Runs"). The app and archivist-lab both
// use it, through the same three steps, so a run started from either is the
// same run:
//
//   plan()       validate a definition against its dataset and estimate it
//   createRun()  freeze it as a run folder: run.json (queued), experiment.yaml,
//                plan.json (normalized definition, variants, cases, trials)
//   Engine       execute a run folder: build the snapshot profile, start the
//                gateway with the run's limits, run trials, evaluate, write
//                trials, results.json and report.md. Resumes a run that was
//                interrupted, keeping the trials it already finished.
//
// Nothing here starts a process; archivist-lab does (`run --detach`).
namespace Lab
{
class Gateway;
class TrialRunner;

// Who may spend money. Paid requests need both the definition's
// limits.maxSpendUsd and a person's authorization when the run starts; the
// smaller of the two is the cap the gateway enforces.
struct Authorization
{
    bool paid = false;
    qint64 maxSpendMicros = 0;
    // Borrowed connections for paid or local providers, by provider id.
    QHash<QString, AIProvider::OpenAIConfig> upstreams;
};

struct PlanResult
{
    bool ok = false;
    QVariantMap validation;  // lab_schema Validation::toVariant()
    QVariantMap plan;        // {definition, datasetDirectory, dataset, variants, cases, trials, estimate, definitionHash}
};

// Validates `definitionText` (YAML or JSON) and plans it. Errors come back
// in validation.errors with paths, codes and hints.
[[nodiscard]] PlanResult plan(const QString &definitionText, const QString &labRoot);

// Freezes a valid plan as a queued run. Returns the run id, or empty with `error`.
QString createRun(const QString &labRoot, const QString &definitionText, const QString &startedBy, const Authorization &authorization,
                  QString *error = nullptr);

// What the run knows about where this build came from: source revision,
// whether the tree had local changes, Qt, OS, engine and evaluator versions.
[[nodiscard]] QVariantMap buildProvenance();

// Re-reads a run's trials and human ratings and rewrites results.json and
// report.md (after a person rates answers, or to re-aggregate).
bool writeResults(const QString &labRoot, const QString &runId, QString *error = nullptr);

// A follow-up experiment drawn from a run's results: confirm a winner on
// held-out cases, sweep between baseline and a trade-off, add repetitions
// where the evidence was thin. {definition, rationale[]}.
[[nodiscard]] QVariantMap proposeFollowUp(const QString &labRoot, const QString &runId, QString *error = nullptr);

// A small, valid definition to start from (the CLI's `template`, the app's "New").
[[nodiscard]] QVariantMap templateDefinition(const QString &id);

// Everything a person or an AI needs to design an experiment: schema, what
// can vary, scripted models, evaluators, metrics, gates and maxima. The CLI's
// `capabilities` and the app's designer read this one map.
[[nodiscard]] QVariantMap capabilities(const QString &labRoot);

// A run as one exportable text: "md" (report.md), "csv" (one row per trial,
// every metric) or "json" (run, plan, results, trials and human ratings).
// Empty with `error` for an unknown format.
[[nodiscard]] QString exportRun(const QString &labRoot, const QString &runId, const QString &format, QString *error = nullptr);

// The report for people and AIs (Markdown).
[[nodiscard]] QString renderReport(const QVariantMap &run, const QVariantMap &plan, const QVariantMap &results);

struct EngineOptions
{
    double mockLatencyScale = 1.0;  // 0 turns the scripted latency off (tests)
    int trialTimeoutMs = 120000;
    int requestTimeoutMs = 120000;  // a provider silent this long is aborted
    bool keepProfiles = false;
    Authorization authorization;
};

class Engine final : public QObject
{
    Q_OBJECT

public:
    Engine(QString labRoot, QString runId, EngineOptions options, QObject *parent = nullptr);
    ~Engine() override;

    // Starts (or resumes) the run. False with `error` when it can't.
    bool start(QString *error = nullptr);
    void cancel(const QString &reason);
    [[nodiscard]] QString status() const { return m_status; }

signals:
    void progress(const QVariantMap &run);
    void finished(const QString &status);

private:
    void setStatus(const QString &status, const QString &note = {});
    void writeRun();
    void schedule();
    void trialFinished(TrialRunner *runner, QVariantMap trial);
    void evaluateTrial(QVariantMap trial, std::function<void(QVariantMap)> done);
    void store(const QVariantMap &trial);
    void finishRun();
    // Stops new work and closes the gateway: nothing more is admitted.
    void stopAdmitting(const QString &reason);
    void pairwisePhase(std::function<void()> done);
    void complete();
    [[nodiscard]] int unfinishedTrials() const;
    [[nodiscard]] QString limitReason() const;

    QString m_root;
    QString m_runId;
    QString m_directory;
    EngineOptions m_options;
    QVariantMap m_run;
    QVariantMap m_plan;
    QVariantMap m_definition;
    std::optional<Dataset> m_dataset;
    std::optional<Fixtures::Snapshot> m_snapshot;
    std::unique_ptr<Gateway> m_gateway;
    // Held while this engine runs the run: one runner per run, ever.
    std::unique_ptr<QLockFile> m_lock;
    QVariantList m_pending;            // trial specs not started
    QHash<QString, QVariantMap> m_done; // trialId -> summary
    QList<TrialRunner *> m_active;
    int m_evaluating = 0;
    QString m_status;
    QString m_stopReason;
    QTimer m_poll;
    QTimer m_deadline;
    QElapsedTimer m_clock;
    bool m_finishing = false;
    bool m_completed = false;  // complete() ran: run.json holds the final state
};
}
