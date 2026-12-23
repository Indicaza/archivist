#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Running a harness (harness_spec.h): binding its members to Agent
// identities, starting the coordinator's task, enforcing its connections
// while the tasks run, and the record an observer reads afterwards.
//
//   launch      validates bindings, builds or reuses each member's Agent,
//               locks the versions, records the run, and queues the root
//               task. The same harness and member keep the same Agent
//               across runs, so an identity survives a model change. An
//               existing Agent must be able to run the graph as written
//               (permissions, delegation depth, paid provider) under the
//               version it is locked to, or the launch is refused.
//
// Permissions: every task in a run holds the intersection of its pinned
// version's policy, its parent task's permissions and its member's declared
// permissions (AgentTasks::createTask ceilingPermissions). Delegation,
// review, a new version or a restart can only keep or narrow them.
//
// Limits: every task counts against limits.maxTasks, reviews included; a
// delegation is admitted only when the run can also hold every review round
// it may need. Money flows down: the run's cap bounds the root, each task's
// cap is carved from its parent's, and a review is paid from the reviewed
// task's cap. A review that can't be created rejects the result
// (review_unavailable) instead of passing it unreviewed.
//   delegate    the agents_delegate tool: a task may delegate only along a
//               delegates connection from its member. The sub-task runs the
//               target member's locked version, inherits only permissions
//               both hold, reads only a Library in the target's memory
//               scope, and is held for review when someone reviews the
//               target. Repeating a delegation returns the same sub-task.
//   reconcile   review gates, enforced by the runtime: a result from a
//               reviewed member waits in reviewing while the reviewer runs
//               as a sub-task; the reviewer's verdict accepts it, asks for
//               changes (up to maxRounds) or rejects it. Idempotent, so the
//               task runner calls it every tick and after a crash.
//   report      the run as data: members, tasks, results with provenance,
//               executor records and events.
//
// The coordinator doesn't poll: when it ends a round with delegated work
// unfinished, the runner parks it (AgentTasks::awaitDelegates) and the last
// sub-task finishing queues it again; its next round gets the results
// through delegateResults().
namespace HarnessRuns
{
struct LaunchOptions
{
    // agents/personalities, for members built from a personality.
    QString personalityDirectory;
    // {scope: libraryId} for the spec's libraries.
    QVariantMap bindings;
    QString modelCachePath;
    // The same key returns the run it started instead of a second one.
    QString idempotencyKey;
    // A member's Agent edited in the Agent editor since the harness last
    // ran it: false (default) refuses the launch (PERSONALITY_DIVERGED);
    // true replaces the edit with the file's definition. The edit stays a
    // recorded version in the Agent's history either way.
    bool replaceEditorChanges = false;
};

// -> {run, rootTask, created}. Throws CoreError (code HARNESS_INVALID,
// HARNESS_BINDING, PERSONALITY_MISMATCH, PERSONALITY_DIVERGED or a task
// error).
QVariantMap launch(CoreDatabase &database, const QVariantMap &spec, const LaunchOptions &options);

// {id, harnessId, revision, specHash, spec, bindings, rootTaskId, createdAt,
// members [{memberId, agentId, agentVersionId, personalityId,
// personalityVersion, personalityHash}]}
[[nodiscard]] std::optional<QVariantMap> runById(CoreDatabase &database, const QString &runId);

// The delegates connections leaving the task's member, each with the
// target's {memberId, name}. Empty outside a harness.
[[nodiscard]] QVariantList delegatesOf(CoreDatabase &database, const QVariantMap &task);

[[nodiscard]] QString delegateToolDescription();
[[nodiscard]] QVariantMap delegateToolSchema();
// Runs agents_delegate for a running task. Throws CoreError when refused.
// -> {taskId, to, status, created, reviewRequired}
QVariantMap delegate(CoreDatabase &database, const QVariantMap &task, const QVariant &input, const QString &callId);
[[nodiscard]] QVariantMap delegateSummary(const QVariantMap &output);

// Prompt sections for a task in a harness: who it works with and what they
// can do, and (when it continues after delegating) what came back, with
// executor evidence kept apart from what the delegates claim. Empty
// outside a harness / when nothing came back.
[[nodiscard]] QString collaborators(CoreDatabase &database, const QVariantMap &task);
[[nodiscard]] QString delegateResults(CoreDatabase &database, const QVariantMap &task);

// Applies review gates, in every run or only in `runId`. Returns how many
// tasks it moved or created.
int reconcile(CoreDatabase &database, const QString &runId = {});

// The run for the person who started it: tasks, results, executor records
// and their events as observableEvents() (no free text in event payloads).
[[nodiscard]] QVariantMap report(CoreDatabase &database, const QString &runId);
}
