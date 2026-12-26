#pragma once

#include <QList>
#include <QString>
#include <QVariantMap>

// The memory performance benchmark (LAB.md, "Performance benchmark"):
// synthetic profiles with 1,000, 10,000 and 100,000 memories, a long
// conversation and a large Library, measured through the production code
// paths (Memory::remember, ContextSources::memories, Context::assemble,
// Memory formation, the embedding index, Memory::duplicates, the librarian's
// memory review). Vectors are the Lab's deterministic mock embeddings, so
// embedding throughput here is the index's cost, not a model's.
//
// Every profile is a marked disposable folder (HarnessProfile) removed at
// the end; nothing reads the person's own profile.
namespace Lab::Perf
{
struct Options
{
    QList<int> scales{1000, 10000, 100000};
    int queries = 200;            // retrieval and assembly samples per scale
    int conversationMessages = 2000;
    int libraryFiles = 400;
    int dimensions = 768;
    QString workDirectory;        // scratch
    bool keepProfiles = false;    // leave the databases for inspection
};

// -> {ok, error, record}; record: {schema, runId, host, scales: [{memories,
//    insert, index, retrieval{keyword, semantic}, assembly, formation,
//    duplicates, review, startup, databaseBytes, peakRssBytes}]}
[[nodiscard]] QVariantMap run(const Options &options);

QString save(const QString &root, const QVariantMap &record);
[[nodiscard]] QString describe(const QVariantMap &record);

// Budgets measured on this sprint's hardware (LAB.md). -> one line per
// breach; empty when every measured value is within its budget.
[[nodiscard]] QStringList budgetBreaches(const QVariantMap &record);
}
