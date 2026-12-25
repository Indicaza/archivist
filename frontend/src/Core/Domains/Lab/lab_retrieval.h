#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

// The retrieval benchmark (LAB.md, "Retrieval benchmark"): keyword, semantic
// and hybrid Library search over the Lab datasets' Libraries, with real
// vectors from an embedding model on this computer.
//
// It builds each dataset's snapshot profile with the production code
// (Lab::Fixtures), indexes every chunk through the production embedding
// client and config (prefixes included), and searches with
// Retrieval::searchLibrary, the function chats use. Queries come from
// lab/datasets/archivist-retrieval; each names the files that answer it and
// files that must not outrank them (outdated versions). Only a loopback
// server is accepted, so a run costs nothing.
namespace Lab::RetrievalBench
{
struct Options
{
    QString queriesPath;  // archivist-retrieval/queries.json
    QString datasetsRoot; // folder holding the datasets the queries name
    QUrl baseUrl;         // .../v1, loopback only
    QString model = QStringLiteral("nomic-embed-text-v1.5");
    int dimensions = 768;
    int k = 3;
    // Also index and search without the model's prefixes, to measure them.
    bool comparePrefixes = true;
    QString workDirectory; // scratch; removed afterwards
};

// -> {ok, error, record}; record: {schema, runId, queries{sha256, count},
//    model{requested, dimensions}, variants{<name>: {modes{keyword|semantic|hybrid:
//    {summary, byStyle, queries[]}}, embedding{requests, inputs, tokens}}}}
[[nodiscard]] QVariantMap run(const Options &options);

QString save(const QString &root, const QVariantMap &record);
[[nodiscard]] QString describe(const QVariantMap &record);
}
