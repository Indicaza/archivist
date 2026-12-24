#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Durable tasks: the unit of work Archivist and Agents assign, delegate,
// pause, cancel, review and pay for. See ORCHESTRATION.md beside this file.
//
// A task belongs to no Chat, window or panel: it lives in SQLite, so closing
// the conversation that started it doesn't stop it, and a restart recovers
// it (recoverInterrupted). Each one pins the Agent version it was assigned
// to, carries a validated assignment (task_contracts.h), and records every
// change as an event.
//
// The guards, enforced here rather than trusted to a prompt:
//
//   delegation   only a running task with tasks.delegate delegates; depth,
//                children per task and tasks per tree are capped, both by
//                each ancestor Agent's policy and by hard limits()
//   permissions  a sub-task gets at most its parent's permissions and its
//                own Agent's; asking for more is refused, never dropped
//   money        a sub-task's cap is carved out of its parent's available
//                budget; paid models need a cap; reservations hold money for
//                requests in flight (charged as an estimate if the task ends
//                with one open); unused money returns to the parent
//   retries      attempts are bounded by maxAttempts
//   duplicates   an idempotency key returns the existing task; start() is a
//                compare-and-set, so one task never runs twice at once
//   orphans      a task can't finish while sub-tasks are unfinished; cancel
//                and pause reach the whole subtree
//
// A task, as returned: id, rootTaskId, parentTaskId, depth, agentId,
// agentVersionId, idempotencyKey, title, assignment, permissions, status,
// statusReason, pausedFrom, result, checkpoint, attempt, maxAttempts,
// dependsOn[], budget {limitMicros, reservedMicros, allocatedMicros,
// chargedMicros, estimatedMicros, confirmedMicros, availableMicros},
// usage {inputTokens, outputTokens}, originChatId, libraryId, harnessRunId,
// memberId, createdAt,
// updatedAt, startedAt, finishedAt. Money is integer micro-USD; a null
// limit (and available) means no cap was set.
//
// Errors are CoreError with details.code: TASK_NOT_FOUND, INVALID_ASSIGNMENT,
// INVALID_RESULT, AGENT_UNAVAILABLE, DELEGATION_REFUSED, PERMISSION_REFUSED,
// BUDGET_REFUSED, BUDGET_EXHAUSTED, DEPENDENCY_REFUSED, INVALID_TRANSITION,
// CHILDREN_UNFINISHED, RESERVATION_NOT_FOUND.
namespace AgentTasks
{
struct Limits
{
    int maxDepth = 4;
    int maxChildrenPerTask = 16;
    int maxTasksPerTree = 64;
};

[[nodiscard]] Limits limits();

// input: agentId, assignment (TaskContracts v1), and optionally
// parentTaskId, idempotencyKey, originChatId, originRunId (the AI run
// that delegated it: a root task takes that run's pinned Hat), libraryId,
// ceilingPermissions (a permission ceiling from whoever assigns it: the
// Agent behind a Chat, or the harness member the task runs as) and
// requiresApproval (start in waiting_input, reason approval_required,
// until a person calls approve()). The task's permissions are the pinned
// version's policy, intersected with the parent's and the ceiling; the
// paid-provider check and the Agent's per-task cap also come from the
// pinned version, so authorization and execution always agree.
// agentVersionId locks the Agent version (else the latest is pinned).
// harnessRunId and memberId place it in a harness run (a sub-task inherits
// its parent's run). runtimeDelegation: the runtime attaches this sub-task
// itself (a review a harness connection requires), so the parent needn't be
// running or hold tasks.delegate; every size, permission and budget limit
// still applies. Never set from a model's input.
// -> {task, created}; created is false when idempotencyKey matched a task.
QVariantMap createTask(CoreDatabase &database, const QVariantMap &input);

[[nodiscard]] std::optional<QVariantMap> taskById(CoreDatabase &database, const QString &taskId);
QVariantMap requireTask(CoreDatabase &database, const QString &taskId);
// The tree the task belongs to, root first, then by creation.
[[nodiscard]] QVariantList taskTree(CoreDatabase &database, const QString &rootTaskId);
[[nodiscard]] QVariantList childTasks(CoreDatabase &database, const QString &taskId);
// Every task in the trees assigned from a Chat (root origin_chat_id), newest
// first, at most `limit`.
[[nodiscard]] QVariantList chatTasks(CoreDatabase &database, const QString &chatId, int limit = 50);
// Every unfinished task, oldest first.
[[nodiscard]] QVariantList unfinishedTasks(CoreDatabase &database);
// {id, taskId, sequence, eventType, payload, createdAt}
// Appends an event to a task's history (tool.*, round.*, harness.*). For
// the runtime's own records; payloads carry ids and facts, not content.
void recordEvent(CoreDatabase &database, const QString &taskId, const QString &eventType, const QVariantMap &payload = {});
[[nodiscard]] QVariantList events(CoreDatabase &database, const QString &taskId, int afterSequence = 0);
// The same events as an observer (the Observatory, an exported report)
// may see them: ids, hashes, counts, money, enums and model names only.
// Free text a person or model wrote (feedback, answers, notes, titles) is
// replaced by its length, and a reason by its leading code. events() is
// the local history the runtime reads; this is what leaves it.
[[nodiscard]] QVariantList observableEvents(CoreDatabase &database, const QString &taskId, int afterSequence = 0);
// The Agent definition the task runs with (its pinned version).
[[nodiscard]] QVariantMap pinnedAgent(CoreDatabase &database, const QString &taskId);

// Lifecycle. Each returns the task as it now is and refuses a move the
// lifecycle (task_lifecycle.h) doesn't allow.
// queued -> running, counting an attempt. A capped task with nothing left
// goes to waiting_input (budget_exhausted) instead; check the status.
QVariantMap start(CoreDatabase &database, const QString &taskId);
QVariantMap saveCheckpoint(CoreDatabase &database, const QString &taskId, const QVariantMap &checkpoint);
// running -> waiting_dependencies (awaiting_delegates) while sub-tasks it
// delegated are unfinished. Costs nothing while it waits: when the last one
// finishes the task is queued again (delegates_finished), and that start is
// a continuation of the same attempt, not a retry.
QVariantMap awaitDelegates(CoreDatabase &database, const QString &taskId);
// A deliberate shutdown's checkpoint: running -> queued (suspended), or
// waiting_dependencies when it has delegated work unfinished. Money held for
// a request in flight is charged as an estimate, and the next start
// continues the same attempt instead of counting a retry. Unlike crash
// recovery (recoverInterrupted), it never spends an attempt.
QVariantMap suspend(CoreDatabase &database, const QString &taskId, const QString &reason = {});
// running or queued -> waiting_input; `reason` defaults to "question".
QVariantMap requestInput(CoreDatabase &database, const QString &taskId, const QString &question, const QString &reason = {});
QVariantMap provideInput(CoreDatabase &database, const QString &taskId, const QString &answer);
// A person's approval of a task held with approval_required. Never offered
// to a model.
QVariantMap approve(CoreDatabase &database, const QString &taskId);
// running -> reviewing (reviewRequired) or completed. The result must answer
// every acceptance criterion, and every sub-task must be finished.
QVariantMap submitResult(CoreDatabase &database, const QString &taskId, const QVariantMap &result);
QVariantMap acceptResult(CoreDatabase &database, const QString &taskId, const QString &note = {});
// reviewing -> queued, with the feedback added to the checkpoint.
QVariantMap requestChanges(CoreDatabase &database, const QString &taskId, const QString &feedback);
QVariantMap rejectResult(CoreDatabase &database, const QString &taskId, const QString &reason);
// running -> queued while attempts remain, else failed.
QVariantMap failAttempt(CoreDatabase &database, const QString &taskId, const QString &code, const QString &message);
// The task and its unfinished subtree.
QVariantMap pause(CoreDatabase &database, const QString &taskId, const QString &reason = {});
QVariantMap resume(CoreDatabase &database, const QString &taskId);
QVariantMap cancel(CoreDatabase &database, const QString &taskId, const QString &reason = {});
// After a crash: running tasks go back to the queue while attempts remain
// (else fail), and money reserved for requests in flight is charged as an
// unconfirmed estimate, because the provider may have billed for them.
// Returns how many tasks it moved. With `harnessRunId`, only that run's
// tasks (a scoped runner never touches other work in the profile).
int recoverInterrupted(CoreDatabase &database, const QString &harnessRunId = {});

// Money. A reservation holds an upper estimate before a provider request;
// settle it with what the request cost. usage: estimatedMicros (required),
// confirmedMicros (when the provider reported a cost), inputTokens,
// outputTokens, provider, model. A running task whose spending crosses its
// cap moves to waiting_input (budget_exhausted).
// -> {reservationId, task}
QVariantMap reserve(CoreDatabase &database, const QString &taskId, qint64 amountMicros);
QVariantMap settle(CoreDatabase &database, const QString &reservationId, const QVariantMap &usage);
QVariantMap release(CoreDatabase &database, const QString &reservationId);
// Usage with nothing reserved (a local model, or a cost known afterwards).
QVariantMap recordUsage(CoreDatabase &database, const QString &taskId, const QVariantMap &usage);
}
