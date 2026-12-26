#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

// Compiler strategies for Context Assembly v3 (CONTEXT_ASSEMBLY.md,
// "Strategies"). All three share the same contracts, sources, assembler and
// budget; they differ only in how retrieval is planned:
//
//   static    deterministic retrieval with the request as the query
//   assisted  one bounded model call plans retrieval first: search queries
//             (rewritten so they stand alone, split into parts), which
//             sources matter, whether the past is asked about
//   adaptive  static, and assisted only when deterministic probes say the
//             request needs it (a reference to earlier context, several
//             parts, dependency questions, weak retrieval)
//
// A plan can only add search queries and choose among the sources the
// static compiler already reads. It never adds instructions, never changes
// access scope, Hats, permissions or budgets, and is validated before use.
// Any failure falls back to the static plan.
namespace Context
{
namespace Strategy
{
inline const QString staticStrategy = QStringLiteral("static");
inline const QString assisted = QStringLiteral("assisted");
inline const QString adaptive = QStringLiteral("adaptive");
}

struct Plan
{
    bool valid = false;
    QStringList queries;      // at most maxPlanQueries, each standalone
    bool needsLibrary = true;
    bool needsMemory = true;
    bool needsWiki = true;
    bool asksAboutPast = false;
    QString rationale;        // one short line, for the Inspector; never sent to the answering model
    QStringList dropped;      // what validation removed, and why
};

// The planner's input and output format. Bump it when either changes; the
// manifest and the Lab record it with the planner's provider and model.
inline constexpr int plannerContractVersion = 1;
inline constexpr int maxPlanQueries = 3;
inline constexpr int maxPlanQueryLength = 160;
inline constexpr int plannerMaxOutputTokens = 300;

// The planner's system text and its one user message (the request and the
// last few turns, quoted as data).
[[nodiscard]] QString plannerInstructions();
[[nodiscard]] QString plannerInput(const QString &request, const QStringList &recentTurns, const QStringList &availableSources);

// Parses and validates a planner reply. Anything malformed gives an invalid
// plan (and the static fallback); fields beyond the limits are dropped.
[[nodiscard]] Plan parsePlan(const QString &reply);

// What the adaptive strategy looks at before deciding, all deterministic.
struct Signals
{
    QString request;
    int conversationMessages = 0;
    double bestEvidenceScore = 0; // the static retrieval's best Library candidate (0 when none)
    int evidenceCandidates = 0;
    int memoryCandidates = 0;
};

struct Escalation
{
    bool escalate = false;
    QStringList reasons;
};

[[nodiscard]] Escalation shouldEscalate(const Signals &probe);

// "which components are affected", "what depends on", "downstream",
// "compare", "relationship between" ...: the answer spans documents that
// refer to each other.
[[nodiscard]] bool asksAboutDependencies(const QString &request);

// For the manifest: {strategy, escalated, reasons, plan {queries, needs, asksAboutPast, rationale, dropped}, fallback}.
[[nodiscard]] QVariantMap describe(const QString &strategy, const Escalation &escalation, const Plan &plan, const QString &fallback);
}
