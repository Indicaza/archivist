#pragma once

#include "context_contracts.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantList>

// Reranking reference candidates before assembly (CONTEXT_ASSEMBLY.md,
// "Reranking"). Retrievers score on their own scales (BM25, cosine, memory
// relevance), so their scores can't be compared across kinds. A reranker
// scores every Library, Wiki and memory candidate against the request on one
// scale, 0 to 1, and then:
//
//   low relevance    candidates far below the best one are left out
//   near duplicates  the same text found twice through different sources
//                    (a memory restating a document, two chunks of copies)
//                    is sent once, the better-scoring copy
//   other context    a statement tied to another place or setting than the
//                    one asked about ("at the market stall" for a question
//                    about the shop) yields to a statement about the same
//                    subject that names no setting at all
//
// Nothing is ranked by kind: a memory can outrank a document and the other
// way round. The order within a kind follows the reranked score.
//
// Two rerankers share the contract: the deterministic one in this file
// (term coverage, phrases, settings), and a cross-encoder model on this
// computer reached over HTTP (llama.cpp's /v1/rerank), whose scores
// replace the coverage score while the deterministic checks still apply.
namespace Context::Rerank
{
inline constexpr int contractVersion = 1;
inline const QString deterministicId = QStringLiteral("deterministic");
inline constexpr int deterministicVersion = 1;

namespace Omission
{
inline const QString lowRelevance = QStringLiteral("low-relevance");
inline const QString nearDuplicate = QStringLiteral("near-duplicate");
inline const QString otherContext = QStringLiteral("other-context");
}

struct Judgement
{
    double score = 0;          // 0..1
    double coverage = 0;       // share of the request's content words it covers
    QStringList settings;      // the settings it is tied to ("market stall")
    bool otherSetting = false; // tied to a setting the request doesn't name, while the request names one
};

// The request's settings: "in the shop", "at the Lisbon office", "for the
// pro tier" -> {"shop", "lisbon office", "pro tier"}.
[[nodiscard]] QStringList settingsOf(const QString &text);

[[nodiscard]] QList<Judgement> deterministic(const QString &request, const QList<SearchCandidate> &candidates);

struct Policy
{
    double relativeFloor = 0.3;   // dropped below this share of the best score
    double absoluteFloor = 0.08;  // and always below this
    double nearDuplicate = 0.8;   // word-trigram overlap at which two candidates are one
    bool preferNeutralSetting = true;
};

struct Outcome
{
    QList<SearchCandidate> kept;                  // reranked: score = the reranked score
    QList<QPair<SearchCandidate, QString>> dropped; // with an Omission reason above
    QVariantList trace;                           // per candidate, for the Inspector
};

// queries: the request first, then any planner queries; a candidate scores
// its best against any of them. modelScores: a cross-encoder's scores in
// candidate order (empty: the deterministic score is used). Only Library,
// Wiki and memory candidates are touched; any other kind passes through.
// Word coverage can't refute a match found by meaning or by a deliberate
// hop, so semantic, hybrid, linked and compaction candidates are never
// left out for low relevance (near duplicates and other settings still are).
[[nodiscard]] Outcome apply(const QStringList &queries, const QList<SearchCandidate> &candidates, const QList<double> &modelScores, const Policy &policy);
[[nodiscard]] bool foundByMeaning(const SearchCandidate &candidate);

// The cross-encoder exchange (llama.cpp / Jina style):
// {model, query, documents[], top_n} -> {results: [{index, relevance_score}]}.
[[nodiscard]] QJsonObject crossEncoderRequest(const QString &model, const QString &request, const QList<SearchCandidate> &candidates);
// Scores in candidate order, squashed to 0..1; empty with error set when
// the answer doesn't cover every candidate.
[[nodiscard]] QList<double> parseCrossEncoder(const QByteArray &body, int count, QString *error);
[[nodiscard]] bool isReranked(Kind kind);
}
