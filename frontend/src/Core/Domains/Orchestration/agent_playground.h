#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>

// The Agent playground: try an Agent on a sample assignment before giving it
// real work. See "The playground (1e)" in ORCHESTRATION.md.
//
// A trial is an ordinary task (agent_tasks.h), so it runs on the task
// runner with the Agent's pinned version and is recorded like any other,
// but it is held tighter than real work:
//
//   permissions   at most library.read and models.paid: it can't propose
//                 edits, arrange the workspace or assign tasks
//   money         always capped, at most maximumLimitMicros
//   attempts      one; a failed trial is shown, not retried
//   review        none: its result is for the person to read
//
// A trial belongs to no Chat and no Library.
namespace AgentPlayground
{
inline constexpr qint64 defaultLimitMicros = 100000; // US$0.10
inline constexpr qint64 maximumLimitMicros = 2000000; // US$2.00

[[nodiscard]] QStringList permissions();

// -> the task, queued. Throws CoreError (INVALID_ASSIGNMENT, BUDGET_REFUSED,
// AGENT_UNAVAILABLE, ...) with a reason a person can act on.
QVariantMap start(
    CoreDatabase &database,
    const QString &agentId,
    const QString &objective,
    const QString &doneWhen,
    qint64 limitMicros = defaultLimitMicros
);

// What the editor shows about a trial: the task's id, status, statusReason,
// attempt, result, budget and usage, plus the last error and how long it ran.
[[nodiscard]] QVariantMap trial(CoreDatabase &database, const QString &taskId);
}
