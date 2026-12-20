#include "agent_playground.h"

#include "agent_tasks.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/core_error.h"

namespace
{
[[noreturn]] void refuse(const QString &code, const QString &message)
{
    throw CoreError(message, {{QStringLiteral("code"), code}});
}

QString titleFor(const QString &objective)
{
    QString title = objective.simplified();
    if (title.size() > 60) {
        title = title.left(59).trimmed() + QStringLiteral("…");
    }
    return QStringLiteral("Try: ") + title;
}
}

namespace AgentPlayground
{
QStringList permissions()
{
    return {AgentPolicy::libraryRead, AgentPolicy::modelsPaid};
}

QVariantMap start(CoreDatabase &database, const QString &agentId, const QString &objective, const QString &doneWhen, qint64 limitMicros)
{
    const QString goal = objective.trimmed();
    if (goal.isEmpty()) {
        refuse(QStringLiteral("INVALID_ASSIGNMENT"), QStringLiteral("Write what the Agent should try."));
    }
    if (goal.size() > 4000) {
        refuse(QStringLiteral("INVALID_ASSIGNMENT"), QStringLiteral("Keep the sample assignment under 4,000 characters."));
    }
    if (limitMicros <= 0 || limitMicros > maximumLimitMicros) {
        refuse(
            QStringLiteral("BUDGET_REFUSED"),
            QStringLiteral("A trial's cap must be more than $0 and at most $%1.").arg(double(maximumLimitMicros) / 1000000.0, 0, 'f', 2)
        );
    }

    const QString criterion = doneWhen.trimmed().isEmpty() ? QStringLiteral("The answer does what was asked.") : doneWhen.trimmed().left(500);
    const QVariantMap assignment{
        {QStringLiteral("title"), titleFor(goal)},
        {QStringLiteral("objective"), goal},
        {QStringLiteral("context"),
         QVariantList{QStringLiteral("This is a trial run in the Agent playground. A person will read your result; nothing you produce is applied.")}},
        {QStringLiteral("acceptanceCriteria"), QVariantList{criterion}},
        {QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), limitMicros}, {QStringLiteral("maxAttempts"), 1}}},
        {QStringLiteral("reviewRequired"), false},
    };

    return AgentTasks::createTask(
               database,
               {
                   {QStringLiteral("agentId"), agentId},
                   {QStringLiteral("assignment"), assignment},
                   {QStringLiteral("ceilingPermissions"), permissions()},
               }
    )
        .value(QStringLiteral("task"))
        .toMap();
}

QVariantMap trial(CoreDatabase &database, const QString &taskId)
{
    const QVariantMap task = AgentTasks::requireTask(database, taskId);
    QVariantMap view{
        {QStringLiteral("id"), task.value(QStringLiteral("id"))},
        {QStringLiteral("agentId"), task.value(QStringLiteral("agentId"))},
        {QStringLiteral("title"), task.value(QStringLiteral("title"))},
        {QStringLiteral("status"), task.value(QStringLiteral("status"))},
        {QStringLiteral("statusReason"), task.value(QStringLiteral("statusReason"))},
        {QStringLiteral("attempt"), task.value(QStringLiteral("attempt"))},
        {QStringLiteral("result"), task.value(QStringLiteral("result"))},
        {QStringLiteral("budget"), task.value(QStringLiteral("budget"))},
        {QStringLiteral("usage"), task.value(QStringLiteral("usage"))},
        {QStringLiteral("permissions"), task.value(QStringLiteral("permissions"))},
        {QStringLiteral("startedAt"), task.value(QStringLiteral("startedAt"))},
        {QStringLiteral("finishedAt"), task.value(QStringLiteral("finishedAt"))},
        {QStringLiteral("lastError"), task.value(QStringLiteral("checkpoint")).toMap().value(QStringLiteral("lastError"))},
    };
    return view;
}
}
