#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

// The formation benchmark (LAB.md, "Formation benchmark"): runs memory
// formation strategies over a dataset of short conversations
// (lab/datasets/archivist-formation) and scores what each would store.
//
// It exercises the production contract (Memory::extract for the rules,
// Memory::ModelFormation for the prompt, input and validation), not a copy.
// Models are reached only on this computer (a loopback OpenAI-compatible
// server such as llama.cpp or Ollama), so a run costs nothing; a remote URL
// is refused. Every record carries the contract version, a hash of the
// prompt, the dataset's hash and the model the server reported. Usage the
// server did not report is recorded as unknown, never as zero.
namespace Lab::Formation
{
struct Options
{
    QString datasetPath;
    QStringList strategies;  // static, local, adaptive
    QUrl baseUrl;            // .../v1, loopback only; needed for local and adaptive
    QString model;
    int repetitions = 1;
    int timeoutMs = 120000;  // per request
};

// -> {ok, error, record} ; record is what gets written:
// {schema, runId, dataset{id, split, sha256, cases}, contract{version, promptSha256},
//  model{requested, reported}, strategies{<name>: {summary, cases[]}}}
[[nodiscard]] QVariantMap run(const Options &options);

// Writes the record under <root>/formation/<runId>.json; returns the path.
QString save(const QString &root, const QVariantMap &record);

// The text report for a record.
[[nodiscard]] QString describe(const QVariantMap &record);
}
