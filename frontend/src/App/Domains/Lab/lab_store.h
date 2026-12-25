#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

// The Intelligence Lab view's state (Core: Lab, LAB.md). The view and
// `archivist-lab` share one engine and one set of records: the store plans
// and freezes a run with the same Lab::plan and Lab::createRun the CLI uses,
// then starts the same `archivist-lab execute <run>` runner process, so a run
// started here can be watched, cancelled, resumed and compared from the CLI
// and the other way round. Records are files; the store polls them.
class LabStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QString labRoot READ labRoot CONSTANT)
    // Lab::capabilities: dimensions, scripted models, evaluators, metrics.
    Q_PROPERTY(QVariantMap capabilities READ capabilities CONSTANT)
    // False when the runner program isn't beside the app (runs can't start).
    Q_PROPERTY(bool runnerAvailable READ runnerAvailable CONSTANT)
    Q_PROPERTY(QVariantList experiments READ experiments NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList datasets READ datasets NOTIFY libraryChanged)
    // Records::listRuns, newest first.
    Q_PROPERTY(QVariantList runs READ runs NOTIFY runsChanged)
    Q_PROPERTY(QString selectedRunId READ selectedRunId NOTIFY selectionChanged)
    // run.json, plan.json (without trial specs), results.json and the
    // trials.jsonl summaries of the selected run.
    Q_PROPERTY(QVariantMap selectedRun READ selectedRun NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedPlan READ selectedPlan NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap results READ results NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList trials READ trials NOTIFY selectionChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit LabStore(QObject *parent = nullptr);

    [[nodiscard]] QString labRoot() const { return m_root; }
    [[nodiscard]] QVariantMap capabilities() const { return m_capabilities; }
    [[nodiscard]] bool runnerAvailable() const;
    [[nodiscard]] QVariantList experiments() const { return m_experiments; }
    [[nodiscard]] QVariantList datasets() const { return m_datasets; }
    [[nodiscard]] QVariantList runs() const { return m_runs; }
    [[nodiscard]] QString selectedRunId() const { return m_selectedRunId; }
    [[nodiscard]] QVariantMap selectedRun() const { return m_selectedRun; }
    [[nodiscard]] QVariantMap selectedPlan() const { return m_selectedPlan; }
    [[nodiscard]] QVariantMap results() const { return m_results; }
    [[nodiscard]] QVariantList trials() const { return m_trials; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }

    Q_INVOKABLE void refresh();

    // Definitions. Text is YAML or JSON, exactly as the CLI reads it.
    // {definition, yaml}
    Q_INVOKABLE QVariantMap newDefinition(const QString &id) const;
    // {path, text, definition, error}
    Q_INVOKABLE QVariantMap loadExperiment(const QString &path) const;
    // {ok, definition, error}
    Q_INVOKABLE QVariantMap parse(const QString &text) const;
    Q_INVOKABLE QString toYaml(const QVariantMap &definition) const;
    // Lab::plan without the trial list: {ok, errors, warnings, variants,
    // cases, estimate, paid}.
    Q_INVOKABLE QVariantMap check(const QString &text) const;
    // Saves under <lab root>/experiments; returns the path ("" + errorMessage).
    Q_INVOKABLE QString save(const QString &text);

    // Runs. maxSpendUsd > 0 is the person's authorization for paid requests
    // (the definition's own limit must allow them too). Returns the run id.
    Q_INVOKABLE QString start(const QString &text, double maxSpendUsd = 0);
    Q_INVOKABLE void cancel(const QString &runId);
    Q_INVOKABLE void resume(const QString &runId);
    Q_INVOKABLE void selectRun(const QString &runId);
    Q_INVOKABLE QString runFolder(const QString &runId) const;
    Q_INVOKABLE QString definitionText(const QString &runId) const;

    // A trial in full (answer, received sources, manifest, findings, usage).
    Q_INVOKABLE QVariantMap trial(const QString &runId, const QString &trialId) const;
    // The same case and repetition answered by another variant (for side by side).
    Q_INVOKABLE QString pairedTrialId(const QString &trialId, const QString &variantId) const;

    // A person's rating ({trialId, overall, accuracy, clarity, tone,
    // preference, against, note}); re-aggregates the results.
    Q_INVOKABLE void rate(const QString &runId, const QVariantMap &rating);
    // Lab::proposeFollowUp: {definition, yaml, rationale}.
    Q_INVOKABLE QVariantMap propose(const QString &runId);
    // Writes report.md, results.json or trials.csv next to the run and
    // returns its path.
    Q_INVOKABLE QString exportRun(const QString &runId, const QString &format);
    Q_INVOKABLE void clearError();

signals:
    void libraryChanged();
    void runsChanged();
    void selectionChanged();
    void errorMessageChanged();
    void runStarted(const QString &runId);

private:
    void poll();
    void loadSelection();
    void setError(const QString &message);
    bool spawn(const QString &runId, const QStringList &extra);

public:
    // The archivist-lab runner beside the app or where this build made it;
    // "" when there is none.
    [[nodiscard]] static QString runnerPath();
    // Starts `archivist-lab execute <runId>` detached, logging to the run's
    // engine.log. The app's panel and Archivist's own agents (LabTools) both
    // start runs this way.
    static bool launchRunner(const QString &labRoot, const QString &runId, const QStringList &extra, QString *error);

private:
    QString m_root;
    QVariantMap m_capabilities;
    QVariantList m_experiments;
    QVariantList m_datasets;
    QVariantList m_runs;
    QString m_selectedRunId;
    QVariantMap m_selectedRun;
    QVariantMap m_selectedPlan;
    QVariantMap m_results;
    QVariantList m_trials;
    QString m_errorMessage;
    QString m_selectionStamp;
    QTimer m_poll;
};
