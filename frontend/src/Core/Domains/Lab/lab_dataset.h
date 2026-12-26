#pragma once

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Reproducible knowledge fixtures (LAB.md, "Datasets").
//
// A dataset is a folder (lab/datasets/<id>/ in the repository, or one a
// person or agent made) holding dataset.yaml and the files it names:
//
//   schema: archivist.lab-dataset     schemaVersion: 1
//   id, version, title, description
//   libraries:     [{id, title, path, domain, access: open|restricted}]
//   hats:          [{id, name, communication, workingStyle, about}]
//   conversations: [{id, library, hat, agent: subject|other, messages: [{role, content}]}]
//   canaries:      ["CANARY-..."]       text that must never reach a model
//   caseFiles:     [cases/dev.yaml, cases/heldout.yaml]
//   timeline:      timeline.yaml        optional: months of use, replayed (lab_timeline.h)
//
// and every case file is {cases: [...]} where a case is
//
//   id, split: dev|heldout|confirm, domain, library, tags[], question,
//   checkpoint (the timeline day it is asked on, with a timeline),
//   stored {absent[]} (text no memory may hold then, with a timeline),
//   conversation (seeded into the trial's own chat), hat,
//   expected {answers[], wrong[], facts[], abstain},
//   sources {relevant[], forbidden[]}, format {maxSentences, bullets, mustCite},
//   expectTool, reference (a verified answer), rubric
//
// Libraries marked restricted are created in every trial profile but never
// attached to a trial's chat: they exist so the lab can prove nothing out of
// scope is retrieved. The dataset's sha256 covers every file, so a run
// records exactly which fixtures it used.
namespace Lab
{
inline const QString datasetSchema = QStringLiteral("archivist.lab-dataset");
inline constexpr int datasetSchemaVersion = 1;

struct Dataset
{
    QString directory;
    QVariantMap manifest;  // dataset.yaml, normalized
    QVariantList cases;    // every case, with its split
    QString sha256;        // over every file, sorted by path
    QStringList fileList;  // relative paths hashed
    // The timeline file named by dataset.yaml's `timeline` (lab_timeline.h),
    // empty when the dataset has none. With one, its cases name the
    // checkpoint they are asked on, and the snapshot replays the timeline
    // up to it instead of seeding `conversations`.
    QVariantMap timeline;

    [[nodiscard]] QString id() const { return manifest.value(QStringLiteral("id")).toString(); }
    [[nodiscard]] int version() const { return manifest.value(QStringLiteral("version")).toInt(); }
    [[nodiscard]] QStringList hatIds() const;
    [[nodiscard]] QVariantMap hat(const QString &id) const;
    [[nodiscard]] QVariantMap library(const QString &id) const;
    [[nodiscard]] QVariantMap conversation(const QString &id) const;
    [[nodiscard]] QStringList canaries() const;
    // {libraryId: [relative file paths]} for every Library.
    [[nodiscard]] QVariantMap files() const;
    // The cases an experiment's dataset block selects (split, ids, tags,
    // domains, and checkpoint for a dataset with a timeline).
    [[nodiscard]] QVariantList select(const QVariantMap &selection) const;
    // {id, version, title, sha256, cases, splits {dev, heldout}, domains[], tags[], libraries[], hats[]}
    [[nodiscard]] QVariantMap summary() const;
};

// Loads and checks a dataset folder. nullopt with `error` when it can't be
// used (each problem on its own line).
[[nodiscard]] std::optional<Dataset> loadDataset(const QString &directory, QString *error = nullptr);

// Folders searched for datasets, in order: $ARCHIVIST_LAB_DATASETS (one
// folder, or several separated by the platform's path separator), the
// repository's lab/datasets in development builds, and <lab root>/datasets.
[[nodiscard]] QStringList datasetSearchPath(const QString &labRoot);
// Every dataset found: [{directory, id, version, title, sha256, cases, error}].
[[nodiscard]] QVariantList listDatasets(const QString &labRoot);
// The folder of dataset `id` at `version` (0: the newest), or empty.
[[nodiscard]] QString findDataset(const QString &labRoot, const QString &id, int version = 0);

// Adds a case a person wrote from feedback to the dataset's feedback file
// (cases/feedback.yaml, split dev), so it joins future runs as a
// development case. Never touches held-out cases. Returns the case id.
QString appendFeedbackCase(const QString &directory, const QVariantMap &testCase, QString *error = nullptr);
}
