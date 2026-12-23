#pragma once

#include <QString>
#include <QVariant>
#include <QVariantMap>
#include <optional>

// The structured messages work moves in: what a task asks for and what it
// returns. Agents exchange these instead of conversation transcripts, so a
// coordinator can tell what each task is for, what it needs, and whether it
// actually succeeded.
//
// Both are versioned. Input may omit `contract` and `version`; a newer
// version than this build understands is refused rather than half-read.
// Unknown keys are dropped. Errors name the field ("acceptanceCriteria[2]").
//
// Assignment v1
//   title                short label (required)
//   objective            what done looks like, in words (required)
//   context[]            notes the assignee needs (not a transcript)
//   references[]         {kind: file|artifact|task|decision|note|tool_call, ref, summary}
//   constraints[]        rules the work must keep
//   role                 the part the assignee plays ("reviewer")
//   ownership[]          what it owns while it works (paths, components)
//   dependsOn[]          task ids that must complete first
//   capabilities[]       capability or tool ids it expects to use
//   permissions[]        permission ids (agent_policy.h); absent = inherit
//   budget               {limitMicros, maxAttempts}
//   deliverables[]       {name, kind, description}
//   acceptanceCriteria[] how success is checked (at least one)
//   reviewRequired       the result is reviewed before it counts
//
// Result v1
//   summary              the work completed (required)
//   decisions[]          choices made and why
//   artifacts[]          {kind, ref, summary} produced; kind tool_call cites an
//                        executor record by call id (task_executor.h)
//   verification[]       {check, outcome: passed|failed|skipped, details}
//   outstandingIssues[]  what is still wrong or unknown
//   followUps[]          work it suggests next
//   acceptance[]         {criterion, met, evidence}, one per assignment criterion
//   acceptanceMet        computed: every criterion met (output only)
namespace TaskContracts
{
inline const QString assignmentContract = QStringLiteral("archivist.task.assignment");
inline const QString resultContract = QStringLiteral("archivist.task.result");
inline constexpr int assignmentVersion = 1;
inline constexpr int resultVersion = 1;

[[nodiscard]] std::optional<QVariantMap> assignment(const QVariant &value, QString *error = nullptr);
[[nodiscard]] std::optional<QVariantMap> result(const QVariant &value, QString *error = nullptr);

// Why `result` does not answer `assignment` (a criterion with no acceptance
// entry), or empty when it does.
[[nodiscard]] QString unansweredCriteria(const QVariantMap &assignment, const QVariantMap &result);
}
