#pragma once

#include <QString>
#include <QStringList>

// The states a task moves through, and the moves allowed between them.
//
//   queued                 ready; waits for a worker to start it
//   running                a worker is on it (one attempt)
//   waiting_dependencies   another task must complete first
//   waiting_input          needs a person: an approval, an answer, more budget
//   paused                 a person paused it (or an ancestor)
//   reviewing              its result waits for review before it counts
//   completed, failed, cancelled   terminal: nothing moves out of them
//
// Every move is recorded as a task.status event (agent_tasks.h).
namespace TaskLifecycle
{
inline const QString queued = QStringLiteral("queued");
inline const QString running = QStringLiteral("running");
inline const QString waitingDependencies = QStringLiteral("waiting_dependencies");
inline const QString waitingInput = QStringLiteral("waiting_input");
inline const QString paused = QStringLiteral("paused");
inline const QString reviewing = QStringLiteral("reviewing");
inline const QString completed = QStringLiteral("completed");
inline const QString failed = QStringLiteral("failed");
inline const QString cancelled = QStringLiteral("cancelled");

[[nodiscard]] QStringList statuses();
[[nodiscard]] bool isStatus(const QString &status);
[[nodiscard]] bool isTerminal(const QString &status);
[[nodiscard]] QStringList nextStatuses(const QString &from);
[[nodiscard]] bool canMove(const QString &from, const QString &to);
}
