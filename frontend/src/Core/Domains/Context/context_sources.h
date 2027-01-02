#pragma once

#include "Core/Database/core_database.h"
#include "context_contracts.h"
#include "Core/Domains/Memory/memory_retrieval.h"
#include "Core/Domains/Retrieval/hybrid_retrieval.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// The database side of Context Assembly v3: turns stored Chat messages,
// attachments and retrieval results into ContextItems and SearchCandidates.
// It reads; it never decides what fits. Future retrievers (semantic search,
// Wiki pages, memories) add a function here that returns SearchCandidates.
namespace ContextSources
{
// One stored message: {id, role, content, createdAt}.
struct StoredMessage
{
    QString id;
    QString role;
    QString content;
    QString createdAt;
};

[[nodiscard]] Context::ContextItem currentRequest(const QString &chatId, const StoredMessage &message);

// Messages before the current one, newest first (order 0 = newest). Blank
// messages and the current message are left out.
[[nodiscard]] QList<Context::ContextItem> history(const QString &chatId, const QList<StoredMessage> &messages, const QString &currentMessageId);

struct Attachments
{
    QList<Context::ContextItem> items;
    QList<QPair<Context::ContextItem, QString>> unavailable;
    QStringList warnings;
    QSet<QString> libraryIds;
};

// Reads each attached file. A file longer than `perFileTokens` (estimated) is
// cut to that size and marked truncated; budgeting happens in the assembler.
[[nodiscard]] Attachments attachments(CoreDatabase &database, const QString &chatId, int perFileTokens);

struct Retrieval
{
    QList<Context::SearchCandidate> candidates;
    QStringList warnings;
    // How the retriever ran (mode, timings, counts); empty for plain FTS.
    QVariantMap diagnostics;
    // Candidates a filter took out, with the omission reason the Context
    // Inspector shows (see setAsideHistorical).
    QList<QPair<Context::SearchCandidate, QString>> setAside;
};

// Marks Library candidates from historical documents
// (LibraryRetrieval::isHistoricalDocument; attribute
// document-status="historical"). Unless `keep` (the request asks
// about the past) or nothing current was found, they are moved to
// `setAside` with the omission reason Context::Omission::historical, so an
// outdated price list never sits beside the current one unasked.
void setAsideHistorical(CoreDatabase &database, Retrieval &retrieval, bool keep);

// Bounded document hops for a dependency question ("which components are
// affected"): for the best `maxSeeds` retrieved files, the documents of the
// same Library that name what a seed is about (its file name, e.g. "granary"
// for granary.md) and are not retrieved yet, at most `maxLinked` in all, one
// hop, scored below their seed. Same Library search, so the same access
// rules; producer "library-linked", reason names the seed.
[[nodiscard]] Retrieval linkedEvidence(CoreDatabase &database, const QString &libraryId, const QString &query,
                                       const QList<Context::SearchCandidate> &seeds, int maxSeeds = 3, int maxLinked = 3,
                                       bool setAsideHistorical = false);

// Library full-text search as SearchCandidates. With `setAsideHistorical`,
// documents kept for history only go to `setAside` whenever a current one
// matches (LibraryRetrieval::SearchOptions).
[[nodiscard]] Retrieval libraryEvidence(CoreDatabase &database, const QString &libraryId, const QString &query, int limit, bool setAsideHistorical = false);

// Hybrid Library search (FTS5 + semantic vectors, fused; see
// Core/Domains/Retrieval/RETRIEVAL.md) as SearchCandidates. Same kind, source
// type and chunk ids as libraryEvidence(), so de-duplication, scope and
// citations work unchanged; `score` is the fused score and `reason` names
// the signals. With an empty `queryVector` it is keyword search alone.
[[nodiscard]] Retrieval hybridLibraryEvidence(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &query,
    const QVector<float> &queryVector,
    const ::Retrieval::HybridPolicy &policy,
    int limit
);

// Living Wiki pages and claims of the Library (see
// Core/Domains/Knowledge/KNOWLEDGE.md) as WikiKnowledge candidates: FTS5 plus
// semantic vectors when `queryVector` is set. Each carries its verification
// status, confidence, freshness and the original passages it rests on, and
// is quoted as an interpretation, never as a source.
[[nodiscard]] Retrieval wikiKnowledge(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &query,
    const QVector<float> &queryVector,
    const ::Retrieval::HybridPolicy &policy,
    int limit
);

// Older Chat messages that share distinctive terms with the query: the
// current chat, and with acrossChats what Memory::recallableMessageSql lets
// the reader see in others (ContextCompilers::searchChatMessages, which also
// keeps device-only text from an external reader). `history` keeps
// statements whose memories were all replaced.
[[nodiscard]] Retrieval conversationRecall(CoreDatabase &database, const QString &query, int limit, const Memory::Reader &reader, bool acrossChats, bool history);

// Persistent memories the reader may read (Core/Domains/Memory/MEMORY.md) as
// Memory candidates: FTS5 plus vectors when `queryVector` is set, scope
// filtered in SQL, superseded memories only when the request asks about the
// past. Each carries its kind, origin, validity and sources.
[[nodiscard]] Retrieval memories(
    CoreDatabase &database,
    const QString &query,
    const Memory::Reader &reader,
    const Memory::SearchPolicy &policy,
    const QVector<float> &queryVector = {}
);

// The person's standing preferences (Memory::standingPreferences) as Memory
// candidates, producer "memory-standing": they apply to every request, so
// word coverage never drops them (Context::Rerank).
[[nodiscard]] Retrieval standingPreferences(CoreDatabase &database, const Memory::Reader &reader, int limit);

// Structured compaction (CONTEXT_ASSEMBLY.md, "Compaction"): one reference
// item standing in for the person's messages that did not fit, oldest
// first, one line per message: what they asked or said, its date and the
// message it came from, so the original can be found again (conversation
// recall, the Inspector). Built only from the original messages, never
// from an earlier digest, so nothing is summarized twice; messages that
// formed a memory (coveredMessageIds) are left to that memory. Credentials
// and personal details are left out (Memory::Admission::redacted). The
// assistant's replies are counted, never quoted: a model's earlier claim is
// not evidence. Empty when nothing is left to say.
[[nodiscard]] Retrieval conversationDigest(const QString &chatId, const QList<StoredMessage> &omitted, const QSet<QString> &coveredMessageIds, int maxLines = 24);

// Device-only material (MEMORY.md, "Where memories may go"): a personal
// memory, or recalled message text that Memory::Admission::mayLeaveDevice
// refuses. Decided from the item itself, so a later stage that rebuilds or
// re-ranks items can't lose it.
[[nodiscard]] bool deviceOnly(Context::Kind kind, const QString &content, const QVariantMap &attributes);
// Drops device-only candidates when the reply goes off this computer;
// returns how many were dropped.
int keepForDestination(QList<Context::SearchCandidate> &candidates, bool external);

// Memories formed from these (omitted) messages of the conversation, as
// Memory candidates (Memory::formedFrom).
[[nodiscard]] Retrieval conversationMemories(
    CoreDatabase &database,
    const QStringList &omittedMessageIds,
    const QStringList &includedMessageIds,
    const Memory::Reader &reader,
    int limit
);
}
