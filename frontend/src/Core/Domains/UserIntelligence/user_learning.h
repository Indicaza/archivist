#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

// The opt-in learner's contract (USER_INTELLIGENCE.md#learning). It never
// runs per message: after a reply, a conversation whose Hat has learning on
// is read once enough new messages from the person have accumulated, in one
// bounded request through the conversation Agent's own provider. The AI
// runtime owns the request; this owns what is read, asked and kept.
namespace UserLearning
{
// New messages from the person before a pass is worth a request. A message
// that states a lasting preference or corrects the reply ("from now on",
// "too long") brings the pass forward.
inline constexpr int messagesPerPass = 6;
inline constexpr int maxMessages = 12;
inline constexpr int maxCharacters = 6000;
inline constexpr int maxObservations = 5;
inline constexpr int maxOutputTokens = 600;
// At most this much of what is already known goes with a pass.
inline constexpr int maxKnown = 20;
inline constexpr int maxKnownCharacters = 2400;

struct Pending
{
    QString chatId;
    QString hatId;
    // [{id, content, createdAt}] of the person's messages written under
    // hatId and not read yet, oldest first.
    QVariantList messages;
    bool signal = false; // a stated preference or a correction is among them
};

// What the person wrote in `chatId` under `hatId` (the Hat each message was
// written under, never the conversation's current one) and not read yet.
[[nodiscard]] Pending pending(CoreDatabase &database, const QString &chatId, const QString &hatId);
[[nodiscard]] bool worthAPass(const Pending &pending, bool force = false);
// The conversation of `hatId` with the most unread messages from the person,
// for "Learn now". chatId "" when there is none.
[[nodiscard]] Pending mostPending(CoreDatabase &database, const QString &hatId);

[[nodiscard]] QString instructions();
[[nodiscard]] QString input(const Pending &pending, const QVariantList &known);
// Validated observations [{category, content, confidence, evidence
// [{chatId, messageId}]}], at most maxObservations. Drops unknown
// categories, sensitive traits and anything without evidence.
[[nodiscard]] QVariantList parse(const QString &reply, const Pending &pending, QString *error = nullptr);
// Marks these messages read; other messages, and other Hats', are untouched.
void markRead(CoreDatabase &database, const Pending &pending);
}
