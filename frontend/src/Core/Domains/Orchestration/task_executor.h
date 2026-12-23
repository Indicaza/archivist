#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

// Capability-aware tool execution for delegated tasks: the tools a task's
// Agent is offered, running them, and the executor record a result can cite
// as evidence.
//
// What a task may call follows from what it was granted, checked here on
// every call and never left to the prompt:
//
//   library.read     the read-only Library tools (list_directory,
//                    search_filenames, search_library, read_file,
//                    read_file_range, read_file_ranges), only when the task
//                    has a Library: its memory scope. No other Library is
//                    reachable.
//   tasks.delegate   agents_delegate, only inside a harness run and only to
//                    the members its connections name (harness_runs.h)
//
// Proposal tools, workspace tools and the Chat's tasks_* tools are never
// offered to a task: proposals and the workspace belong to a conversation a
// person is watching (see AGENT_FOUNDATION.md for when that changes).
//
// Every call is recorded in agent_task_tool_calls with the tool's own
// output summary and a SHA-256 of the full output, never the content, and
// as tool.* task events. The full output goes back to the model only.
namespace TaskExecutor
{
inline const QString delegateTool = QStringLiteral("agents_delegate");

struct Call
{
    QString callId;
    QString name;
    // Raw JSON text, as the provider sent it.
    QString arguments;
};

// [{name, description, parameters, permission}] for this task, sorted.
[[nodiscard]] QVariantList toolsFor(CoreDatabase &database, const QVariantMap &task);

// Runs one call for a running task in round `round`.
// -> {ok, tool, recordId, result} or {ok: false, tool, recordId, error {code, message}}.
// A refused call (not granted, unknown) is recorded as refused, not run.
QVariantMap execute(
    CoreDatabase &database,
    const QVariantMap &task,
    int round,
    const Call &call,
    const std::function<bool()> &cancelled = {}
);

// The round number after the task's last recorded one (rounds count across
// attempts and continuations, so a call id is never reused).
[[nodiscard]] int nextRound(CoreDatabase &database, const QString &taskId);

// The executor's record for a task, oldest first: {id, attempt, round,
// callId, toolId, permission, status, input, outputSummary, outputSha256,
// errorCode, errorMessage, startedAt, completedAt, durationMs}.
[[nodiscard]] QVariantList records(CoreDatabase &database, const QString &taskId);

// The task's result with each artifact and verification entry marked by
// where it came from:
//   provenance "executor"  matches a completed call Archivist ran for this
//                           task (recordId, toolId, outputSha256 attached)
//   provenance "asserted"  only the model says so
// An artifact matches by {kind: "tool_call", ref: <call id or record id>},
// or by a Library path a completed read of this task returned.
// -> {result, executorRecords, verifiedArtifacts, assertedArtifacts}
[[nodiscard]] QVariantMap provenance(CoreDatabase &database, const QString &taskId);
}
