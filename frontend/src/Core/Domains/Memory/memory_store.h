#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Persistent memory (MEMORY.md): what Archivist remembers across
// conversations. Every memory has an owner and an access scope, a kind, its
// provenance, when it held, whether something newer replaced it, and how far
// it can be trusted. This file owns every SQL statement over `memories`.
//
// Record: {id, kind, scope, agentId, hatId, libraryId, chatId, subject,
// content, origin, status, reviewStatus, importance, confidence, validFrom,
// validUntil, supersededBy, revision, previousId, sources[], retention,
// expiresAt, accessCount, lastAccessedAt, createdAt, updatedAt}
namespace Memory
{
namespace Kind
{
inline const QString working = QStringLiteral("working");       // the current task: decisions and state of one conversation
inline const QString episodic = QStringLiteral("episodic");     // what happened, when: a conversation and its outcome
inline const QString semantic = QStringLiteral("semantic");     // durable facts and decisions
inline const QString procedural = QStringLiteral("procedural"); // how to do things: workflows, rules, lessons
}

namespace Scope
{
inline const QString agent = QStringLiteral("agent");
inline const QString hat = QStringLiteral("hat");
inline const QString user = QStringLiteral("user");
inline const QString library = QStringLiteral("library");
inline const QString shared = QStringLiteral("shared");
}

namespace Origin
{
inline const QString person = QStringLiteral("person");     // the person said it
inline const QString observed = QStringLiteral("observed"); // what happened
inline const QString inferred = QStringLiteral("inferred"); // an AI's conclusion: never verified by being remembered
inline const QString summary = QStringLiteral("summary");   // generated from other records
}

inline constexpr int contentLimit = 600;

[[nodiscard]] const QStringList &kinds();
[[nodiscard]] const QStringList &scopes();
[[nodiscard]] const QStringList &origins();

// Who is reading: the executing Agent, the run's Hat, the conversation's
// Library and the conversation itself. Every read is filtered by it.
struct Reader
{
    QString agentId;
    QString hatId;
    QString libraryId;
    QString chatId;
};

// The deterministic access rule, the same one the SQL applies. An
// assistant can never widen it.
[[nodiscard]] bool readable(const QVariantMap &memory, const Reader &reader);
// The same rule as an SQL condition over table alias `m`, with the reader's
// values bound to :agent, :hat, :library, :chat.
[[nodiscard]] QString readableSql();
void bindReader(SqliteStatement &statement, const Reader &reader);

struct NewMemory
{
    QString kind = Kind::semantic;
    QString scope = Scope::agent;
    QString agentId;
    QString hatId;
    QString libraryId;
    QString chatId;
    QString subject;
    QString content;
    QString origin = Origin::person;
    QString reviewStatus = QStringLiteral("unreviewed");
    double importance = 0.5;
    double confidence = 0.5;
    QString validFrom; // ISO time; empty means now
    QVariantList sources; // [{type: "chat-message", chatId, messageId} | {type: "run", runId} | ...]
};

// Normalized topic for supersession: lower case, articles and possessives
// dropped, punctuation folded ("The Atlas release train" -> "atlas release train").
[[nodiscard]] QString normalizeSubject(const QString &subject);

struct Remembered
{
    QVariantMap memory;
    // "created", "merged" (same content already remembered in this scope:
    // its sources grew, nothing else) or "superseded" (created, and it
    // replaced older memories with the same subject).
    QString outcome;
    QStringList supersededIds;
};

// Stores a memory. The same content in the same scope is merged, never
// duplicated; a newer memory about the same subject in the same scope
// supersedes the older one (kept, marked, with valid_until). Throws
// CoreError on invalid input.
Remembered remember(CoreDatabase &database, const NewMemory &memory);

[[nodiscard]] QVariantMap memory(CoreDatabase &database, const QString &id);

// filter: scope, agentId, hatId, libraryId, kind, origin, status ("active"
// by default; "all" for everything), query (substring), limit (200).
[[nodiscard]] QVariantList list(CoreDatabase &database, const QVariantMap &filter = {});
// The chain of revisions and supersessions around a memory, oldest first.
[[nodiscard]] QVariantList history(CoreDatabase &database, const QString &id);

// Curation: groups of current memories of one Library that say nearly the
// same thing under different subjects (so supersession did not join them):
// same kind, same reader (scope, agent, Hat), word overlap >= `threshold`.
// Read-only; the person decides which to keep. Each group lists the newest
// first. Bounded: the newest `limit` memories are compared.
struct DuplicateGroup
{
    QStringList memoryIds;
    QString content; // the newest one's text
    double overlap = 0;
};
[[nodiscard]] QList<DuplicateGroup> duplicates(CoreDatabase &database, const QString &libraryId, double threshold = 0.8, int limit = 400);

// The person corrects a memory: a new revision (origin "person", approved)
// supersedes it; the old one stays in history.
QVariantMap correct(CoreDatabase &database, const QString &id, const QString &content);
void archive(CoreDatabase &database, const QString &id);
void restore(CoreDatabase &database, const QString &id);
// approved | rejected | unreviewed. A rejected memory never reaches a model.
void review(CoreDatabase &database, const QString &id, const QString &reviewStatus);
// Deletes it and every derived trace (search row, semantic index source).
void forget(CoreDatabase &database, const QString &id);
// Forgets every memory formed from these messages (a deleted message or
// chat). Memories with other sources keep them and lose only these.
int forgetDerivedFrom(CoreDatabase &database, const QStringList &messageIds);
// Records that memories reached a model.
void noteAccess(CoreDatabase &database, const QStringList &ids);

// Counts for the inspector: {total, active, superseded, archived, byKind{}, byScope{}, byOrigin{}},
// for one Hat's memories when hatId is given.
[[nodiscard]] QVariantMap stats(CoreDatabase &database, const QString &hatId = {});

[[nodiscard]] QString contentHash(const QString &content);
}
