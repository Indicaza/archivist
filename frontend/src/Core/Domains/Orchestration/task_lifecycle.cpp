#include "task_lifecycle.h"

#include <QHash>

namespace TaskLifecycle
{
QStringList statuses()
{
    return {queued, running, waitingDependencies, waitingInput, paused, reviewing, completed, failed, cancelled};
}

bool isStatus(const QString &status)
{
    return statuses().contains(status);
}

bool isTerminal(const QString &status)
{
    return status == completed || status == failed || status == cancelled;
}

QStringList nextStatuses(const QString &from)
{
    static const QHash<QString, QStringList> moves{
        // started, held back, stopped before it ran, or held for a person
        // because it can't start (no budget left, no known price)
        {queued, {running, waitingDependencies, waitingInput, paused, cancelled}},
        // a dependency completed (queued) or failed (failed)
        {waitingDependencies, {queued, paused, failed, cancelled}},
        // queued again: a retry, a recovery after a crash, or a redirect
        {running, {queued, waitingDependencies, waitingInput, paused, reviewing, completed, failed, cancelled}},
        // answered (queued) or refused (failed)
        {waitingInput, {queued, paused, failed, cancelled}},
        // resume returns to the state it was paused from (agent_tasks paused_from)
        {paused, {queued, waitingDependencies, waitingInput, reviewing, cancelled}},
        // accepted (completed), changes requested (queued), rejected (failed)
        {reviewing, {completed, queued, paused, failed, cancelled}},
    };
    return moves.value(from);
}

bool canMove(const QString &from, const QString &to)
{
    return nextStatuses(from).contains(to);
}
}
