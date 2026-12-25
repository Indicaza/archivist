#pragma once

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Where the Intelligence Lab keeps its records (LAB.md, "Records"). Like the
// rest of the Observatory, records are plain files: no database, nothing
// uploaded, one folder per run, readable by people, the app, the CLI and any
// coding agent.
//
//   <lab root>/experiments/<id>.yaml     definitions people and agents saved
//   <lab root>/runs/<run id>/
//       run.json          status, progress, usage, limits, provenance  (archivist.lab-run v1)
//       experiment.yaml   the definition exactly as submitted
//       plan.json         the normalized definition, variants, cases and trials
//       trials.jsonl      one line per finished trial (what resume reads)
//       trials/<id>.json  a trial in full: requests, context manifest, answer, findings
//       results.json      per-variant statistics, comparisons, verdicts (archivist.lab-results v1)
//       report.md         the findings in Markdown, for people and AIs
//       human.jsonl       people's ratings
//       cancel-requested  present when someone asked the run to stop
//
// The lab root is $ARCHIVIST_LAB_DIR, else <Observatory folder>/lab.
namespace Lab::Records
{
inline const QString runSchema = QStringLiteral("archivist.lab-run");
inline const QString resultsSchema = QStringLiteral("archivist.lab-results");
inline const QString responseSchema = QStringLiteral("archivist.lab.response");
inline constexpr int schemaVersion = 1;

// Run statuses.
inline const QString queued = QStringLiteral("queued");
inline const QString preparing = QStringLiteral("preparing");
inline const QString running = QStringLiteral("running");
inline const QString evaluating = QStringLiteral("evaluating");
inline const QString completed = QStringLiteral("completed");
inline const QString failed = QStringLiteral("failed");
inline const QString cancelled = QStringLiteral("cancelled");
inline const QString stopped = QStringLiteral("stopped");   // a limit stopped it
inline const QString interrupted = QStringLiteral("interrupted"); // its process is gone
[[nodiscard]] bool isActive(const QString &status);

[[nodiscard]] QString defaultRoot();
[[nodiscard]] QString newRunId();
[[nodiscard]] bool isRunId(const QString &id);
[[nodiscard]] bool isTrialId(const QString &id);
[[nodiscard]] QString runDirectory(const QString &root, const QString &runId);

bool writeJson(const QString &path, const QVariant &value);
[[nodiscard]] std::optional<QVariantMap> readJson(const QString &path);
bool writeText(const QString &path, const QString &text);
[[nodiscard]] QString readText(const QString &path);
void appendLine(const QString &path, const QVariantMap &value);
[[nodiscard]] QVariantList readLines(const QString &path);

// run.json, with a run whose process died shown as interrupted.
[[nodiscard]] std::optional<QVariantMap> readRun(const QString &root, const QString &runId);
// Newest first: [{runId, experimentId, title, status, createdAt, finishedAt,
// progress, usage, verdicts [{candidateId, verdict}]}].
[[nodiscard]] QVariantList listRuns(const QString &root, int limit = 50);
[[nodiscard]] std::optional<QVariantMap> results(const QString &root, const QString &runId);
[[nodiscard]] std::optional<QVariantMap> trial(const QString &root, const QString &runId, const QString &trialId);
[[nodiscard]] QVariantList trialSummaries(const QString &root, const QString &runId);

void requestCancel(const QString &root, const QString &runId);
[[nodiscard]] bool cancelRequested(const QString &root, const QString &runId);

// Definitions: the repository's lab/experiments (development builds) and
// <root>/experiments. [{path, id, title, hypothesis, source, updatedAt, error}].
[[nodiscard]] QVariantList listExperiments(const QString &root);
[[nodiscard]] QStringList experimentFolders(const QString &root);
// Writes <root>/experiments/<id>.yaml; returns its path.
QString saveExperiment(const QString &root, const QVariantMap &definition, QString *error = nullptr);

// A person's rating (lab_evaluators.h humanFindings shape) plus who/when.
void addHumanRating(const QString &root, const QString &runId, const QVariantMap &rating);
[[nodiscard]] QVariantList humanRatings(const QString &root, const QString &runId);

[[nodiscard]] bool processAlive(qint64 pid);
}
