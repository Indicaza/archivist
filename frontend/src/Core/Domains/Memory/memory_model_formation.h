#pragma once

#include "memory_formation.h"

#include <QList>
#include <QString>

// Model-assisted memory formation (MEMORY.md, "Formation strategies").
//
// One contract for every strategy. Static rules (memory_formation.h) and a
// model both produce Candidates; Memory::store() writes them, so admission,
// suppression, timelines and pauses are the same whoever formed them. This
// file is pure Core: the prompt, what the model may see, how its answer is
// validated, the person's settings and the daily budget. The request itself
// is made by the AI domain (ai_memory_formation.cpp), off the reply's path.
//
//   static    rules only (the default; no model, nothing leaves the device)
//   local     a model on this computer reads every new message
//   cloud     a provider's model reads them; needs consent and a daily budget
//   adaptive  rules first; a model reads only the messages the rules could
//             not handle (long or rambling ones), local unless cloud is
//             consented
//
// What the model may see is decided on the device: only the person's own
// messages (the reply before each one as context, never as a source),
// with credentials removed (Admission::redacted), and for a cloud model
// personal details removed too. Nothing is sent to find out whether it is
// sensitive.
//
// What the model returns is a proposal. Each item must quote the person's
// own words (evidence) from a message it was shown, most of its statement's
// words and every number and name in it must come from that message, and
// the quoted sentence must not be a question: a model's paraphrase can't
// introduce facts the person didn't state. Hypotheticals and the model's
// own inferences are dropped; what the person hedged becomes an assumption
// with low confidence.
namespace Memory::ModelFormation
{
inline constexpr int contractVersion = 1;
inline constexpr int maxCandidates = 10;

namespace Strategy
{
inline const QString staticRules = QStringLiteral("static");
inline const QString local = QStringLiteral("local");
inline const QString cloud = QStringLiteral("cloud");
inline const QString adaptive = QStringLiteral("adaptive");
}
[[nodiscard]] QStringList strategies();

// user_profile.settings_json.memoryFormation
struct Settings
{
    QString strategy = Strategy::staticRules;
    QString localModel;          // empty: the conversation's Agent model when it is local
    QString cloudModel;          // empty: no cloud formation
    // The destination the person consented to (AIProvider's provider id),
    // recorded with the time. Consent for one never covers another.
    QString cloudConsentProvider;
    QString cloudConsentedAt;
    int dailyRequestLimit = 40;  // model requests per UTC day, all strategies
    int maxInputCharacters = 6000;
    int maxOutputTokens = 700;
};
[[nodiscard]] Settings settings(CoreDatabase &database);
void setSettings(CoreDatabase &database, const Settings &settings);

// Requests and tokens per UTC day. Tokens the provider did not report stay
// unknown (-1), never zero.
struct Usage
{
    QString day;
    int requests = 0;
    int inputTokens = 0;
    int outputTokens = 0;
    int unreportedRequests = 0; // requests whose usage the provider never sent
};
[[nodiscard]] Usage usage(CoreDatabase &database);
// Takes one request from today's budget; false when it is spent.
[[nodiscard]] bool reserveRequest(CoreDatabase &database, const Settings &settings);
void recordUsage(CoreDatabase &database, int inputTokens, int outputTokens);

// The person's messages a model will read, as numbered entries.
struct Prepared
{
    QString text;                // the model's input
    QList<int> messageIndexes;   // entry n (1-based) -> index in conversation.messages
    int redacted = 0;            // messages with parts held back
    [[nodiscard]] bool isEmpty() const { return messageIndexes.isEmpty(); }
};
// only: indexes of conversation.messages to include (empty: every user message).
[[nodiscard]] Prepared input(const Conversation &conversation, bool leavesDevice, int maxCharacters, const QList<int> &only = {});
[[nodiscard]] QString instructions();
// Checked before each request is sent, not only when its answer is stored
// (MEMORY.md, "Late answers"): remembering still on, the conversation still
// in its Library, and every message the request carries still there,
// unchanged, outside every pause and not withheld. Empty when it may go;
// otherwise why not.
[[nodiscard]] QString whyNotSend(CoreDatabase &database, const Conversation &conversation, const Prepared &prepared);

// Adaptive: the person's messages the rules formed nothing from, leaving
// out short questions, thanks and one-liners. Indexes into
// conversation.messages.
[[nodiscard]] QList<int> needsModel(const Conversation &conversation, const QList<Candidate> &ruleCandidates);

// Validates the model's JSON against the conversation. Invalid items are
// dropped one by one (counted in rejected); an answer that isn't the JSON
// object at all sets error.
struct Parsed
{
    QList<Candidate> candidates;
    int proposed = 0;
    int rejected = 0;
    QStringList reasons; // why items were dropped, for the trace
    QString error;
};
[[nodiscard]] Parsed parse(const QString &text, const Conversation &conversation, const Prepared &prepared, const QString &formedBy);

// Rule candidates plus model candidates without repeating the same
// content (exact identity) or the same message and subject.
[[nodiscard]] QList<Candidate> merged(const QList<Candidate> &rules, const QList<Candidate> &model);
}
