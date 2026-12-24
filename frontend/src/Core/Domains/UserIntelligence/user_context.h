#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantMap>

// The one contract that turns the active Hat, the person's global
// preferences and approved learned knowledge into model context. Chat runs
// (both compiler paths) and delegated tasks use it; background work
// (librarians, embeddings, indexing) never calls it.
//
// Layers stay apart:
//   Agent identity     AgentBehavior::compile, untouched
//   authored           `instructions`: the person's own words, global then
//                      the Hat's, framed as preferences that refine style
//                      and collaboration, never the Agent's identity
//   learned            `observations`: approved observations as a quoted
//                      user-role note, data rather than instructions
//
// Nothing is sent from another Hat. Suggested (unreviewed), rejected and
// archived observations are never sent.
namespace UserContext
{
enum class Purpose
{
    Conversation, // a chat reply in the person's conversation
    Delegated,    // a task an Agent was given: no About me, no learned notes,
                  // and only when the Hat allows sharing with delegates
};

struct Budget
{
    int authoredTokens = 700;
    int learnedTokens = 350;
    int maxObservations = 8;
};

struct Prepared
{
    QString hatId;
    QString hatName;
    // Appended to the system instructions after the Agent's own. "" when the
    // person wrote nothing that applies.
    QString instructions;
    // A user-role message sent just before the current request (Context
    // Compilers v1/v2). "" when no approved observation applies.
    QString observations;
    // The same notes one by one, best first, for Context Assembly v3, which
    // budgets each as reference material (Context::Kind::Memory) in the one
    // ledger. `noteIds` are the observation ids, `notes` their text.
    QStringList noteIds;
    QStringList notes;
    // Inspectable record: {hatId, hatName, purpose, budget, usedTokens,
    // items [{id, source, scope, section | category, origin, confidence,
    // tokens, status: included | omitted, reason, excerpt}]}
    QVariantMap manifest;

    [[nodiscard]] bool empty() const { return instructions.isEmpty() && observations.isEmpty(); }
};

// `task` is the current request (or the assignment), used only to rank
// learned observations by relevance. hatId "" sends global preferences only.
[[nodiscard]] Prepared prepare(CoreDatabase &database, const QString &hatId, Purpose purpose, const QString &task, const Budget &budget = {});

// The envelope tag of the observations message.
inline const QString observationsTag = QStringLiteral("archivist-user-observations");
}
