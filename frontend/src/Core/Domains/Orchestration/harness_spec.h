#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Harness-as-code: a small, versioned, declarative description of a fixed
// organisation of Agents (archivist.harness, version 1). See
// AGENT_FOUNDATION.md beside this file and agents/README.md at the
// repository root for the authoring guide and an example.
//
//   contract       "archivist.harness" (optional)
//   version        1 (optional; a newer one is refused, not half-read)
//   id             lowercase letters, digits and - ("review-loop")
//   revision       the author's version of this harness, at least 1
//   title          optional
//   coordinator    the member that receives the objective
//   objective      Assignment v1 (task_contracts.h): what the run must achieve
//   libraries      {scope: {description}}: memory scopes, bound to real
//                  Libraries when the harness is launched
//   limits         {budgetMicros (the root task's cap, or null), maxTasks}
//   members[]      each one Agent identity:
//     id             the member's handle in this harness ("worker")
//     name           display name (optional; defaults to the id)
//     agentId        an existing Agent, or
//     personality    {id, version, sha256?} a file in agents/personalities,
//     engine         {provider, model, maxOutputTokens?, temperature?}
//                    (with personality: the harness builds the Agent)
//     agentVersion   with agentId: lock to this recorded version
//     permissions[]  agent_policy.h ids this member may hold
//     memory         {libraries: [scope]}: the scopes it may read
//     budgetMicros   cap for each task it takes, or null
//     maxAttempts    1..5 (default 1)
//   connections[]  {from, to, kind, capabilities[], share, budgetMicros, maxRounds}
//     kind           delegates (from may assign work to to)
//                    reviews   (from reviews every result to produces; the
//                               runtime holds the result until it does)
//                    informs   reserved: refused in version 1, because
//                               nothing executes it yet
//     capabilities   what to advertises to from (tool ids, skills): shown
//                    to from so it knows what to ask for
//     share          result | result_and_evidence (default): what flows back
//     budgetMicros   reviews: cap for each review task (default: the
//                    reviewer's budgetMicros)
//     maxRounds      reviews: change requests before a result is rejected
//                    (1..3, default 2)
//
// Rules: member ids are unique; the coordinator is never delegated to;
// delegation is acyclic; a member that delegates holds tasks.delegate; a
// delegate's permissions are within its delegator's (delegation can't widen
// them); a reviewed member is someone's delegate and has one reviewer; every
// memory scope is declared under libraries; a paid engine needs models.paid,
// a member budget and a run budget; no budget exceeds the run's; every
// member is reachable from the coordinator; and the deepest task (reviews
// included) fits AgentTasks::limits().maxDepth. Unknown keys are refused,
// so a typo never silently does nothing, and a harness that validates is
// one the runtime can execute as written.
namespace HarnessSpec
{
inline const QString contractName = QStringLiteral("archivist.harness");
inline constexpr int contractVersion = 1;
inline constexpr int maximumMembers = 16;

inline const QString delegates = QStringLiteral("delegates");
inline const QString reviews = QStringLiteral("reviews");
inline const QString informs = QStringLiteral("informs");

// The normalized spec (every default filled in) plus specHash, the SHA-256
// of its canonical JSON. Errors name the field ("members[2].engine.model").
[[nodiscard]] std::optional<QVariantMap> parse(const QVariant &value, QString *error = nullptr);
// parse() over JSON text.
[[nodiscard]] std::optional<QVariantMap> parseJson(const QByteArray &json, QString *error = nullptr);

[[nodiscard]] QVariantMap member(const QVariantMap &spec, const QString &memberId);
// Connections of `kind` leaving / reaching a member.
[[nodiscard]] QVariantList connectionsFrom(const QVariantMap &spec, const QString &memberId, const QString &kind = {});
[[nodiscard]] QVariantList connectionsTo(const QVariantMap &spec, const QString &memberId, const QString &kind = {});
// The reviews connection for a member's results, if it has a reviewer.
[[nodiscard]] std::optional<QVariantMap> reviewerOf(const QVariantMap &spec, const QString &memberId);
// The longest chain of delegates connections below a member (0: it doesn't
// delegate). Its Agent must allow delegation that deep.
[[nodiscard]] int delegationDepth(const QVariantMap &spec, const QString &memberId);
// Each reachable member's deepest task level below the objective (the
// coordinator is 0; a reviewer sits one below what it reviews). Members
// missing from it are unreachable.
[[nodiscard]] QHash<QString, int> taskDepths(const QVariantMap &spec);
}
