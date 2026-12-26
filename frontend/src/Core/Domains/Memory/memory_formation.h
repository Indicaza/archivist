#pragma once

#include "memory_store.h"

#include <QList>
#include <QString>
#include <QVariantMap>

// Forming memories from finished conversations (MEMORY.md, "Formation").
//
// Deterministic and local: no model call, nothing leaves the computer. It
// reads only the person's own messages (an assistant's reply is never a
// source of fact) and keeps what is worth keeping:
//
//   semantic    "remember that ...", "for the record ...", "X is Y",
//               "X is now Y", "we decided ...", "X was renamed to Y"
//   procedural  "from now on ...", "always ...", "never ...", "whenever ..."
//   working     "the plan is ...", "next step ...", "let's ..." in this chat
//   episodic    one dated line per conversation: its subject and decisions
//
// Small talk, questions, hedged guesses and credentials are left out.
// Memories are written in the Agent's scope under the conversation's Hat,
// exactly where cross-conversation recall already reaches, so forming them
// never widens what an Agent could see.
namespace Memory
{
struct Message
{
    QString id;
    QString role;
    QString content;
    QString createdAt;
};

struct Conversation
{
    QString chatId;
    QString title;
    QString agentId;
    QString hatId;
    QString libraryId;
    QList<Message> messages; // oldest first
};

struct Candidate
{
    NewMemory memory;
    QString rule; // which pattern formed it, for tests and the inspector
};

// What would be remembered from these messages. Pure: no database.
[[nodiscard]] QList<Candidate> extract(const Conversation &conversation);

// A short sentence that should never be stored (passwords, keys, tokens).
[[nodiscard]] bool looksLikeCredential(const QString &text);

struct FormationResult
{
    int read = 0;       // messages read
    int created = 0;
    int merged = 0;
    int superseded = 0;
    int skipped = 0;   // refused by admission, or forgotten before
    QStringList memoryIds;
};

// The conversation's unread messages outside formation pauses, grouped by
// owner (Agent + Hat). Messages written during a pause are marked read here
// and never returned. Empty when remembering is off.
struct Batch
{
    QString chatId;
    QList<Conversation> owners;
    QStringList messageIds; // every unread message, owned or not
    int owned = 0;
};
[[nodiscard]] Batch collect(CoreDatabase &database, const QString &chatId);

// Stores candidates[i] for batch.owners[i] (each through remember(), so
// through Admission), refreshes each owner's episode and marks the batch
// read. A strategy forms the candidates; this is the one place they land.
FormationResult store(CoreDatabase &database, const Batch &batch, const QList<QList<Candidate>> &candidates);

// collect + extract + store: the static strategy.
// Reads the conversation's unread messages (messages.memory_read_at), stores
// what extract() keeps, refreshes the conversation's episodic memory, and
// marks the messages read. Without an Agent, nothing is formed (there is no
// owner) and nothing is marked.
FormationResult formFromChat(CoreDatabase &database, const QString &chatId);

// The conversation's episodic memory for one owner, written in place from
// its opening message and its decisions (memory_store.h refreshSummary).
// Withheld messages (memory_store.h withheldMessageSql) are never quoted, a
// title that names what they said is left out, and a summary with nothing
// left to say is removed.
void refreshEpisode(CoreDatabase &database, const Conversation &conversation);
// Rebuilds the summaries these conversations already have, for each owner
// (after a memory built from them was forgotten, archived, rejected,
// corrected or restored). Creates none.
void refreshEpisodes(CoreDatabase &database, const QStringList &chatIds);

// Whether memory formation is on for this profile
// (user_profile.settings_json.memoryEnabled, on unless turned off).
[[nodiscard]] bool formationEnabled(CoreDatabase &database);
void setFormationEnabled(CoreDatabase &database, bool enabled);
}
