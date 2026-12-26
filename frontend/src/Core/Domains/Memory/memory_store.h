#pragma once

#include "Core/Database/core_database.h"

#include <QSet>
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
// property, content, statementType, sensitivity, formedBy, derived, origin,
// status, reviewStatus, importance, confidence, validFrom, validUntil,
// supersededBy, revision, previousId, sources[], retention, expiresAt,
// accessCount, lastAccessedAt, createdAt, updatedAt}
//
// Ownership and visibility are separate. agentId is who formed it (its
// owner). hatId, libraryId and chatId each restrict who may read it, for
// every scope: a memory formed in a Library's conversation is read only in
// that Library, whoever its owner. The scope then says who, inside those
// restrictions: agent (its owner only), hat (any Agent under the Hat),
// library (any Agent in the Library), user (any Agent), shared (any Agent,
// once approved).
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
    // What is read goes to a model off this computer (a cloud provider, or
    // a "local" endpoint whose address is another machine). Personal
    // memories, and any whose text Admission::mayLeaveDevice refuses, are
    // then not readable at all: not as results, history, replacements or
    // stand-ins for compacted turns. AIProvider::staysOnDevice decides.
    bool external = false;
};

// The deterministic access rule, the same one the SQL applies. An
// assistant can never widen it.
[[nodiscard]] bool readable(const QVariantMap &memory, const Reader &reader);
// The same rule as an SQL condition over table alias `m`, with the reader's
// values bound to :agent, :hat, :library, :chat.
[[nodiscard]] QString readableSql();
void bindReader(SqliteStatement &statement, const Reader &reader);

namespace StatementType
{
inline const QString fact = QStringLiteral("fact");
inline const QString decision = QStringLiteral("decision");
inline const QString preference = QStringLiteral("preference");
inline const QString plan = QStringLiteral("plan");
inline const QString observation = QStringLiteral("observation");
inline const QString assumption = QStringLiteral("assumption");
inline const QString hypothetical = QStringLiteral("hypothetical");
inline const QString inference = QStringLiteral("inference");
inline const QString fiction = QStringLiteral("fiction"); // true in a story or a game, not in the world
}
[[nodiscard]] const QStringList &statementTypes();

struct NewMemory
{
    QString kind = Kind::semantic;
    QString scope = Scope::agent;
    QString agentId;
    QString hatId;
    QString libraryId;
    QString chatId;
    QString subject;
    // What it says about the subject (Memory::Identity::inferProperty when
    // empty). Memories replace each other only within subject + property.
    QString property;
    QString content;
    QString statementType = StatementType::fact;
    QString origin = Origin::person;
    QString formedBy = QStringLiteral("static"); // static | local-ai | cloud-ai | person
    QString reviewStatus = QStringLiteral("unreviewed");
    double importance = 0.5;
    double confidence = 0.5;
    QString validFrom; // ISO time; empty means now
    QVariantList sources; // [{type: "chat-message", chatId, messageId} | {type: "run", runId} | ...]
    // Generated from its sources (a summary): losing any source removes it.
    bool derived = false;
    // The person asked to remember it in so many words: lifts a suppression
    // recorded before the request.
    bool explicitRequest = false;
    // Who wrote the text, for Admission::admit.
    bool personAuthored = false;
};

// Normalized topic for supersession: lower case, articles and possessives
// dropped, punctuation folded ("The Atlas release train" -> "atlas release train").
[[nodiscard]] QString normalizeSubject(const QString &subject);

struct Remembered
{
    QVariantMap memory; // empty when refused or suppressed
    // "created", "merged" (the same text already current in this place:
    // its sources grew, nothing else), "superseded" (created, and it
    // replaced what held before in its slot), "refused" (Admission said
    // no: a credential, or a personal detail formed automatically) or
    // "suppressed" (the person forgot it).
    QString outcome;
    QStringList supersededIds;
};

// Stores a memory. Admission first (memory_admission.h). The same text
// already current in the same place is merged, never duplicated. In its
// slot (subject + property), memories form a timeline ordered by
// valid_from: each holds until the next one, the last is current, so
// out-of-order statements, repeats and returns to an earlier value
// ("Heron", "Raven", "Heron") end with exactly one current memory and
// every earlier interval kept. Throws CoreError on invalid input.
Remembered remember(CoreDatabase &database, const NewMemory &memory);

[[nodiscard]] QVariantMap memory(CoreDatabase &database, const QString &id);

// filter: scope, agentId, hatId, libraryId, chatId, kind, origin,
// reviewStatus, since (learned at or after, ISO 8601), status ("active" by
// default; "all" for everything), query (substring), limit (200).
[[nodiscard]] QVariantList list(CoreDatabase &database, const QVariantMap &filter = {});
// {active, superseded, archived} under the same filter (status ignored).
[[nodiscard]] QVariantMap counts(CoreDatabase &database, const QVariantMap &filter = {});
// What current memories exist to filter by: {agents, hats, libraries,
// kinds, origins: [{id, count}]}, largest first.
[[nodiscard]] QVariantMap facets(CoreDatabase &database);
// What holds now in place of a replaced memory: the current memory of its
// slot, never one set aside or rejected. Empty when nothing does.
[[nodiscard]] QString currentReplacement(CoreDatabase &database, const QString &id);
// The chain of revisions and supersessions around a memory, oldest first.
[[nodiscard]] QVariantList history(CoreDatabase &database, const QString &id);

// Curation: groups of current memories of one Library that say nearly the
// same thing under different subjects (so supersession did not join them):
// same kind, same reader (scope, Agent, Hat, conversation), word overlap
// (shared words / all words) >= `threshold`. Read-only; the person decides
// which to keep. Each group lists the newest first. Every current memory of
// the Library is compared (`limit` > 0 compares only the newest that many);
// only pairs that share one of their rarest words are scored, which gives
// the same groups as scoring every pair.
struct DuplicateGroup
{
    QStringList memoryIds;
    QString content; // the newest one's text
    double overlap = 0;
};
// The words duplicates are compared by: lower-case, three letters or
// more, numbers and amounts kept.
[[nodiscard]] QSet<QString> contentWords(const QString &content);
[[nodiscard]] QList<DuplicateGroup> duplicates(CoreDatabase &database, const QString &libraryId, double threshold = 0.8, int limit = 0,
                                                   qint64 *pairsScored = nullptr);

// The person corrects a memory: a new revision (origin "person", approved)
// takes its place in the timeline over the same interval; the old one was
// wrong, so it is marked rejected and kept only as the revision's history.
QVariantMap correct(CoreDatabase &database, const QString &id, const QString &content);
// A derived summary (a conversation's episode) written in place: the one
// with the same subject and owner is updated (text and sources), not
// deleted and created again. Nothing happens when the text is unchanged or
// the summary was forgotten. Admission applies as in remember().
Remembered refreshSummary(CoreDatabase &database, const NewMemory &memory);

// Sets a memory aside (it is never read) and restores it; its slot's
// timeline is recomputed either way.
void archive(CoreDatabase &database, const QString &id);
void restore(CoreDatabase &database, const QString &id);
// approved | rejected | unreviewed. A rejected memory never reaches a model.
void review(CoreDatabase &database, const QString &id, const QString &reviewStatus);
// Deletes it, its earlier revisions and every derived trace (search row,
// semantic index source), and withholds its source messages (MEMORY.md,
// "Forgetting"): the summaries of those conversations are rebuilt without
// them, formation never reads them again and recall into other
// conversations skips them. The conversation itself is untouched.
void forget(CoreDatabase &database, const QString &id);
// An SQL condition over a message id column: the message is withheld from
// memory material, because a memory formed from it was forgotten, or is
// archived or rejected (for as long as it stays so).
[[nodiscard]] QString withheldMessageSql(const QString &messageIdColumn);
// Recall into another conversation (Memory/MEMORY.md, "Recall from other
// conversations"): an SQL condition over messages alias `msg` and chats
// alias `chat` saying whether `reader` may be shown that message outside
// its own conversation. Only what the person wrote (an assistant's reply
// may restate anything, so it never travels), owned by the reader's Agent
// and Hat, in a conversation with no Library or in the Library the reader
// may read now, not withheld, not in a conversation whose summary was
// forgotten or is archived or rejected, not written while remembering was off, and,
// unless `history` is bound to 1, not a statement every memory of which
// has since been replaced. Binds :agent, :hat, :library and :history
// (bindRecallReader).
[[nodiscard]] QString recallableMessageSql();
void bindRecallReader(SqliteStatement &statement, const Reader &reader, bool history);
// Whether automatic formation must skip this memory: forgotten before, in
// the same owner and place (exact text, or a conversation's summary).
[[nodiscard]] bool suppressed(CoreDatabase &database, const NewMemory &memory);

// ---- Remembering off ----------------------------------------------------
// Turning remembering off opens a pause; turning it on closes it. Messages
// written during a pause are never read by formation (facts, summaries,
// background or AI-assisted) unless the person includes the pause.
void openPause(CoreDatabase &database);
void closePause(CoreDatabase &database);
// [{id, startedAt, endedAt, includedAt}] newest first.
[[nodiscard]] QVariantList pauses(CoreDatabase &database);
// Retrospective: the pause's messages become unread so the next formation
// reads them. Returns how many messages.
int includePause(CoreDatabase &database, const QString &pauseId);
// An SQL condition over messages alias `msg`: written outside every pause
// that was not included.
[[nodiscard]] QString outsidePausesSql();

// Brings rows from older versions up to date (exact hashes, properties,
// summaries re-admitted). Idempotent; cheap when there is nothing to do.
// Returns how many rows changed.
int upgrade(CoreDatabase &database);
// Forgets every memory formed from these messages (a deleted message or
// chat). Memories with other sources keep them and lose only these.
int forgetDerivedFrom(CoreDatabase &database, const QStringList &messageIds);
// Records that memories reached a model.
void noteAccess(CoreDatabase &database, const QStringList &ids);

// Counts for the inspector: {total, active, superseded, archived, byKind{}, byScope{}, byOrigin{}},
// for one Hat's memories when hatId is given.
[[nodiscard]] QVariantMap stats(CoreDatabase &database, const QString &hatId = {});

[[nodiscard]] QString contentHash(const QString &content);
// The memory's slot timeline recomputed (see remember()).
void reconcileSlot(CoreDatabase &database, const QString &memoryId);
}
