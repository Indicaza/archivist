#pragma once

#include "memory_store.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

// Finding the memories that matter for a request (MEMORY.md, "Retrieval").
// Keyword search (FTS5 over subject and content) plus optional vectors from
// the shared embedding index, ranked by how much of the request a memory
// covers, then importance, confidence, origin and age. Only memories the
// reader may read are ever looked at (Memory::readableSql). Superseded
// memories are history: left out unless the request asks about the past,
// and then labelled with what replaced them.
namespace Memory
{
struct SearchPolicy
{
    int limit = 12;
    // Below this share of the request's terms a memory is not relevant.
    double minimumCoverage = 0.34;
    // auto: superseded memories only when the request asks about the past.
    // always / never: for experiments.
    QString history = QStringLiteral("auto");
    // Kinds to search; empty means every kind.
    QStringList kinds;
    // Inferred and summary memories count for less than what the person
    // said or what happened.
    double inferredWeight = 0.7;
    double semanticWeight = 0.35; // share of the score from vector similarity when a query vector is given
    // Which vectors are comparable with the query vector (the embedding
    // index's model identity; see Retrieval::EmbeddingConfig).
    QString embeddingModel;
    int embeddingDimensions = 0;
    int embeddingInputVersion = 0;
    // A current hit that names something since renamed ("depends on the
    // Ripple queue" after "the Ripple queue is now called Tidewire") brings
    // the rename along, at most three, so the answer can use today's name.
    bool followRenames = true;
};

struct Hit
{
    QVariantMap memory;
    double score = 0;
    QString reason;
    bool historical = false;      // superseded, included because the request asks about the past
    QString replacedBy;           // content of what superseded it, when historical
    QString replacedAt;           // when it stopped holding
    // A current memory a newer, explicit change may have overtaken without
    // replacing it (another slot: "is dark" then "is now light"; a role's
    // holder who "is now the producer"; a relation turned round). Kept
    // current, quoted with the change, so neither reads as certain.
    QString mayHaveChangedBy;
    QString mayHaveChangedAt;
};

struct SearchResult
{
    QList<Hit> hits;
    QVariantMap diagnostics; // {terms, candidates, considered, historyIncluded, ms}
};

// Content terms of a request: lower case, stop words dropped, identifiers kept.
[[nodiscard]] QStringList queryTerms(const QString &text);
// "used to", "before", "originally", "what was", "history of" ...
[[nodiscard]] bool asksAboutThePast(const QString &text);
// "when did we", "last time", "what did we discuss" ...: the request is about
// episodes, so episodic memories are searched too.
[[nodiscard]] bool asksAboutEpisodes(const QString &text);

[[nodiscard]] SearchResult search(
    CoreDatabase &database,
    const QString &query,
    const Reader &reader,
    const SearchPolicy &policy = {},
    const QVector<float> &queryVector = {}
);

// Active memories formed from any of these messages and from none of
// `excluded`, readable by `reader`, most important first. Used when a
// conversation's older messages no longer fit: what was remembered from them
// takes their place (compaction without losing the details).
[[nodiscard]] QList<Hit> formedFrom(CoreDatabase &database, const QStringList &messageIds, const QStringList &excluded, const Reader &reader, int limit);

// The person's standing preferences ("Please call me Captain from now on",
// "always answer in metric"): active procedural preferences they stated
// themselves, readable by `reader`, newest first. They hold for every
// request, so they are offered whatever the request's words are.
[[nodiscard]] QList<Hit> standingPreferences(CoreDatabase &database, const Reader &reader, int limit);

// The text a model receives for one memory: what it is, where it came from,
// and when it held. Never phrased as an instruction.
[[nodiscard]] QString render(const Hit &hit);
}
