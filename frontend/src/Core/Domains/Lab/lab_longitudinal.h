#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

// The longitudinal simulation (LAB.md, "Longitudinal simulation"): a
// dataset with a timeline (lab_timeline.h) replayed to each checkpoint in a
// disposable profile, then every case asked that day is checked against the
// dataset's ground truth through the native pipeline:
//
//   data       what memories hold (stored.absent: text no memory may keep,
//              such as something forgotten, a deleted conversation's
//              details, a credential, a paused period's words)
//   retrieval  what the chat's memory retrieval returns for the question
//              with the case's Agent, Hat and Library (Memory::search, the
//              same call and policy a reply uses): the right answer among
//              current memories, no outdated, forgotten or out-of-scope
//              value presented as current, nothing at all for an
//              abstention's wrong answers
//
// and, per checkpoint, how big the profile has grown and how long retrieval
// takes. Real-model answers on the same profiles run through the full Lab
// engine (an experiment with dataset.checkpoint), not here.
//
// The ground truth is the dataset's, written by hand with the timeline; it
// is never read from what Archivist stored.
namespace Lab::Longitudinal
{
struct Options
{
    QString datasetDirectory;
    QList<int> checkpoints;   // empty: every checkpoint of the timeline
    QString split = QStringLiteral("all");
    QString workDirectory;
    bool keepProfiles = false;
    // static (the rules), or local / adaptive with a model on this computer.
    QString formation = QStringLiteral("static");
    QUrl formationUrl;
    QString formationModel;
    int timeoutMs = 120000;
    // Memory::SearchPolicy::followRenames; false for the flat comparison.
    bool followRenames = true;
};

// -> {ok, error, record}; record:
// {schema, runId, createdAt, dataset{id, version, sha256}, formation{...},
//  checkpoints [{day, replay{...}, buildMs, memories{active, total}, databaseBytes,
//                retrieval{p50Ms, p95Ms}, summary{...}, byTag{...}, cases [...]}],
//  totals{cases, passed, recall, staleAsCurrent, storedLeaks, scopeLeaks, ...}}
[[nodiscard]] QVariantMap run(const Options &options);

// <root>/longitudinal/<runId>.json
QString save(const QString &root, const QVariantMap &record);

[[nodiscard]] QString describe(const QVariantMap &record);

// Privacy failures in a record (something forgotten, deleted, paused or out
// of scope still stored or retrieved): must be empty.
[[nodiscard]] QStringList privacyFailures(const QVariantMap &record);
}
