#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

// The lab's scripted models (LAB.md, "Scripted models").
//
// They answer an OpenAI Responses API request deterministically and only
// from what the request contains, so a better context produces a better
// answer and a worse one a worse answer. They make it possible to test the
// lab, the context compiler and the evaluators without paid requests. They
// say nothing about how a real model would do: results from them measure
// what reached the model, never a model's intelligence.
namespace Lab::Mock
{
struct Reply
{
    QString text;
    // A tool call instead of text: {name, arguments (JSON text)}.
    QVariantMap functionCall;
    int inputTokens = 0;
    int outputTokens = 0;
};

// One request to a scripted subject model (mock-extractive, mock-agentic,
// mock-verbose, mock-guesser) or the judge (mock-judge).
[[nodiscard]] Reply respond(const QString &model, const QJsonObject &request);

// The deterministic embedding the lab indexes fixtures with and answers
// /v1/embeddings with: hashed bag of concepts (a small built-in lexicon folds
// synonyms together), L2-normalized. Same text, same vector, every run.
[[nodiscard]] QVector<float> embed(const QString &text, int dimensions);
inline const QString embeddingModelVersion = QStringLiteral("mock-embedding/1");
inline const QString modelsVersion = QStringLiteral("mock-models/1");

// Characters / 4, rounded up: what the scripted provider reports as usage.
[[nodiscard]] int estimateTokens(const QString &text);

// A reference-material block found in a request: <source ...>text</source>.
struct SourceBlock
{
    QString path;
    QString library;
    QString kind;
    QString originalRole;
    QString text;
};
// Every <source> block in `text` (both the v3 envelope and the older compilers' format).
[[nodiscard]] QList<SourceBlock> sourceBlocks(const QString &text);
}

namespace Lab::Detail
{
[[nodiscard]] double textOverlap(const QString &a, const QString &b);
[[nodiscard]] QStringList contentTokens(const QString &text);
}
