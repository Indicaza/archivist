#include "agent_tasks.h"

#include "task_contracts.h"
#include "task_lifecycle.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

const QString taskColumns = QStringLiteral(
    "id, root_task_id, parent_task_id, depth, agent_id, agent_version_id, idempotency_key, title, "
    "contract_version, assignment_json, permissions_json, status, status_reason, paused_from, result_json, "
    "checkpoint_json, attempt, max_attempts, budget_limit_micros, budget_reserved_micros, "
    "budget_allocated_micros, spent_charged_micros, spent_estimated_micros, spent_confirmed_micros, "
    "input_tokens, output_tokens, origin_chat_id, library_id, created_at, updated_at, started_at, finished_at, "
    "harness_run_id, member_id, hat_id, worktree_library_id"
);

[[noreturn]] void refuse(const QString &code, const QString &message, QVariantMap details = {})
{
    details.insert(QStringLiteral("code"), code);
    throw CoreError(message, details);
}

QString toJson(const QVariant &value)
{
    if (value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList) {
        return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(value.toList())).toJson(QJsonDocument::Compact));
    }
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(value.toMap())).toJson(QJsonDocument::Compact));
}

QVariant fromJson(const QVariant &text)
{
    if (isNullish(text)) {
        return QVariant::fromValue(nullptr);
    }
    const QJsonDocument document = QJsonDocument::fromJson(text.toString().toUtf8());
    if (document.isArray()) {
        return document.array().toVariantList();
    }
    return document.object().toVariantMap();
}

QVariant nullableNumber(const QVariant &value)
{
    return value.isNull() || !value.isValid() ? QVariant::fromValue(nullptr) : QVariant(value.toLongLong());
}

// Runs `work` in a transaction unless one is already open on the connection.
template<typename Work>
auto atomically(CoreDatabase &database, Work &&work) -> decltype(work())
{
    if (database.inTransaction()) {
        return work();
    }
    return database.transaction(std::forward<Work>(work));
}

QStringList dependencyIds(CoreDatabase &database, const QString &taskId)
{
    QStringList ids;
    for (const QVariantMap &row :
         database.prepare(QStringLiteral("SELECT depends_on_task_id FROM agent_task_dependencies WHERE task_id = ? "
                                         "ORDER BY depends_on_task_id"))
             .bind(1, taskId)
             .all()) {
        ids.append(row.value(QStringLiteral("depends_on_task_id")).toString());
    }
    return ids;
}

QVariantMap mapTask(CoreDatabase &database, const QVariantMap &row)
{
    const QVariant limit = nullableNumber(row.value(QStringLiteral("budget_limit_micros")));
    const qint64 reserved = row.value(QStringLiteral("budget_reserved_micros")).toLongLong();
    const qint64 allocated = row.value(QStringLiteral("budget_allocated_micros")).toLongLong();
    const qint64 charged = row.value(QStringLiteral("spent_charged_micros")).toLongLong();
    const QVariant available = limit.typeId() == QMetaType::Nullptr
        ? QVariant::fromValue(nullptr)
        : QVariant(limit.toLongLong() - charged - reserved - allocated);
    const QString id = row.value(QStringLiteral("id")).toString();

    QVariantList dependsOn;
    for (const QString &dependency : dependencyIds(database, id)) {
        dependsOn.append(dependency);
    }

    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("rootTaskId"), row.value(QStringLiteral("root_task_id"))},
        {QStringLiteral("parentTaskId"), nullable(row.value(QStringLiteral("parent_task_id")))},
        {QStringLiteral("depth"), row.value(QStringLiteral("depth")).toInt()},
        {QStringLiteral("agentId"), row.value(QStringLiteral("agent_id"))},
        {QStringLiteral("agentVersionId"), row.value(QStringLiteral("agent_version_id"))},
        {QStringLiteral("idempotencyKey"), nullable(row.value(QStringLiteral("idempotency_key")))},
        {QStringLiteral("title"), row.value(QStringLiteral("title"))},
        {QStringLiteral("assignment"), fromJson(row.value(QStringLiteral("assignment_json")))},
        {QStringLiteral("permissions"), fromJson(row.value(QStringLiteral("permissions_json")))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("statusReason"), nullable(row.value(QStringLiteral("status_reason")))},
        {QStringLiteral("pausedFrom"), nullable(row.value(QStringLiteral("paused_from")))},
        {QStringLiteral("result"), fromJson(row.value(QStringLiteral("result_json")))},
        {QStringLiteral("checkpoint"), fromJson(row.value(QStringLiteral("checkpoint_json")))},
        {QStringLiteral("attempt"), row.value(QStringLiteral("attempt")).toInt()},
        {QStringLiteral("maxAttempts"), row.value(QStringLiteral("max_attempts")).toInt()},
        {QStringLiteral("dependsOn"), dependsOn},
        {QStringLiteral("budget"),
         QVariantMap{
             {QStringLiteral("limitMicros"), limit},
             {QStringLiteral("reservedMicros"), reserved},
             {QStringLiteral("allocatedMicros"), allocated},
             {QStringLiteral("chargedMicros"), charged},
             {QStringLiteral("estimatedMicros"), row.value(QStringLiteral("spent_estimated_micros")).toLongLong()},
             {QStringLiteral("confirmedMicros"), row.value(QStringLiteral("spent_confirmed_micros")).toLongLong()},
             {QStringLiteral("availableMicros"), available},
         }},
        {QStringLiteral("usage"),
         QVariantMap{
             {QStringLiteral("inputTokens"), row.value(QStringLiteral("input_tokens")).toLongLong()},
             {QStringLiteral("outputTokens"), row.value(QStringLiteral("output_tokens")).toLongLong()},
         }},
        {QStringLiteral("originChatId"), nullable(row.value(QStringLiteral("origin_chat_id")))},
        {QStringLiteral("libraryId"), nullable(row.value(QStringLiteral("library_id")))},
        {QStringLiteral("worktreeLibraryId"), nullable(row.value(QStringLiteral("worktree_library_id")))},
        {QStringLiteral("harnessRunId"), nullable(row.value(QStringLiteral("harness_run_id")))},
        {QStringLiteral("memberId"), nullable(row.value(QStringLiteral("member_id")))},
        // The Hat of the conversation the work came from, fixed at creation:
        // switching Hats never changes a task that is already assigned.
        {QStringLiteral("hatId"), nullable(row.value(QStringLiteral("hat_id")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
        {QStringLiteral("startedAt"), nullable(row.value(QStringLiteral("started_at")))},
        {QStringLiteral("finishedAt"), nullable(row.value(QStringLiteral("finished_at")))},
    };
}

QVariantList mapTasks(CoreDatabase &database, const QList<QVariantMap> &rows)
{
    QVariantList tasks;
    for (const QVariantMap &row : rows) {
        tasks.append(mapTask(database, row));
    }
    return tasks;
}

QString statusOf(const QVariantMap &task)
{
    return task.value(QStringLiteral("status")).toString();
}

QString idOf(const QVariantMap &task)
{
    return task.value(QStringLiteral("id")).toString();
}

QVariantMap budgetOf(const QVariantMap &task)
{
    return task.value(QStringLiteral("budget")).toMap();
}

bool hasLimit(const QVariantMap &task)
{
    return budgetOf(task).value(QStringLiteral("limitMicros")).typeId() != QMetaType::Nullptr;
}

qint64 availableOf(const QVariantMap &task)
{
    return budgetOf(task).value(QStringLiteral("availableMicros")).toLongLong();
}

void appendEvent(CoreDatabase &database, const QString &taskId, const QString &type, const QVariantMap &payload = {})
{
    const int sequence =
        database.prepare(QStringLiteral("SELECT COALESCE(MAX(sequence), 0) + 1 FROM agent_task_events WHERE task_id = ?"))
            .bind(1, taskId)
            .scalar()
            .toInt();

    database
        .prepare(QStringLiteral("INSERT INTO agent_task_events (id, task_id, sequence, event_type, payload_json) "
                                "VALUES (?, ?, ?, ?, ?)"))
        .bind(1, newId())
        .bind(2, taskId)
        .bind(3, sequence)
        .bind(4, type)
        .bind(5, toJson(payload))
        .run();
}

// The task and every task beneath it, deepest first.
QVariantList subtree(CoreDatabase &database, const QString &taskId)
{
    return mapTasks(
        database,
        database
            .prepare(QStringLiteral(
                         "WITH RECURSIVE below(id) AS (SELECT ? UNION ALL "
                         "SELECT t.id FROM agent_tasks t JOIN below b ON t.parent_task_id = b.id) "
                         "SELECT %1 FROM agent_tasks WHERE id IN (SELECT id FROM below) ORDER BY depth DESC, created_at DESC"
            )
                         .arg(taskColumns))
            .bind(1, taskId)
            .all()
    );
}

QVariantMap pinnedPolicy(CoreDatabase &database, const QVariantMap &task)
{
    const auto version = AgentVersions::versionById(database, task.value(QStringLiteral("agentVersionId")).toString());
    if (!version) {
        return AgentPolicy::defaults();
    }
    const QVariantMap definition = version->value(QStringLiteral("definition")).toMap();
    return AgentPolicy::fromStored(toJson(definition.value(QStringLiteral("policy")).toMap()));
}

// "met" when every dependency completed, "broken" when one failed or was
// cancelled, "pending" otherwise.
QString dependencyState(CoreDatabase &database, const QString &taskId)
{
    bool pending = false;
    for (const QString &id : dependencyIds(database, taskId)) {
        const auto dependency = AgentTasks::taskById(database, id);
        const QString status = dependency ? statusOf(*dependency) : TaskLifecycle::failed;
        if (status == TaskLifecycle::failed || status == TaskLifecycle::cancelled) {
            return QStringLiteral("broken");
        }
        pending = pending || status != TaskLifecycle::completed;
    }
    return pending ? QStringLiteral("pending") : QStringLiteral("met");
}

void moveTo(CoreDatabase &database, const QVariantMap &task, const QString &to, const QString &reason);

int unfinishedChildren(CoreDatabase &database, const QString &taskId)
{
    return database
        .prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE parent_task_id = ? "
                                "AND status NOT IN ('completed', 'failed', 'cancelled')"))
        .bind(1, taskId)
        .scalar()
        .toInt();
}

// What finishing a task sets off: money still held for it is charged, what
// it didn't spend goes back to its parent, and tasks waiting on it move on.
void finished(CoreDatabase &database, const QString &taskId)
{
    const QVariantMap task = AgentTasks::requireTask(database, taskId);

    // Money still held means a request was in flight when the task ended
    // (cancelled or failed mid-request). The provider may have billed for
    // it, so it is charged as an unconfirmed estimate rather than released.
    const qint64 inFlight =
        database
            .prepare(QStringLiteral("SELECT COALESCE(SUM(amount_micros), 0) FROM agent_task_reservations "
                                    "WHERE task_id = ? AND status = 'open'"))
            .bind(1, taskId)
            .scalar()
            .toLongLong();
    if (inFlight > 0) {
        database
            .prepare(QStringLiteral("UPDATE agent_task_reservations SET status = 'settled', closed_at = %1 "
                                    "WHERE task_id = ? AND status = 'open'")
                         .arg(nowSql))
            .bind(1, taskId)
            .run();
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET budget_reserved_micros = 0, "
                                    "spent_charged_micros = spent_charged_micros + ?, "
                                    "spent_estimated_micros = spent_estimated_micros + ? WHERE id = ?"))
            .bind(1, inFlight)
            .bind(2, inFlight)
            .bind(3, taskId)
            .run();
        appendEvent(database, taskId, QStringLiteral("budget.charged_in_flight"), {{QStringLiteral("amountMicros"), inFlight}});
    }

    const QVariant parentId = task.value(QStringLiteral("parentTaskId"));
    if (parentId.typeId() != QMetaType::Nullptr && hasLimit(task)) {
        const auto parent = AgentTasks::taskById(database, parentId.toString());
        if (parent && hasLimit(*parent)) {
            // The parent held this task's whole cap; now it holds only what
            // the subtree actually spent (its sub-tasks are finished too).
            const QVariantMap budget = budgetOf(AgentTasks::requireTask(database, taskId));
            const qint64 cap = budget.value(QStringLiteral("limitMicros")).toLongLong();
            const qint64 spent = budget.value(QStringLiteral("chargedMicros")).toLongLong()
                + budget.value(QStringLiteral("allocatedMicros")).toLongLong();
            database
                .prepare(QStringLiteral("UPDATE agent_tasks SET budget_allocated_micros = "
                                        "MAX(0, budget_allocated_micros - ? + ?), updated_at = %1 WHERE id = ?")
                             .arg(nowSql))
                .bind(1, cap)
                .bind(2, spent)
                .bind(3, parentId.toString())
                .run();
            appendEvent(
                database,
                parentId.toString(),
                QStringLiteral("budget.returned"),
                {{QStringLiteral("childTaskId"), taskId},
                 {QStringLiteral("spentMicros"), spent},
                 {QStringLiteral("returnedMicros"), std::max<qint64>(0, cap - spent)}}
            );
        }
    }

    // A parent that parked until its delegated work finished continues once
    // the last sub-task is done (its next round reads their results).
    if (parentId.typeId() != QMetaType::Nullptr) {
        const auto parent = AgentTasks::taskById(database, parentId.toString());
        if (parent && statusOf(*parent) == TaskLifecycle::waitingDependencies
            && unfinishedChildren(database, parentId.toString()) == 0
            && dependencyState(database, parentId.toString()) == QStringLiteral("met")) {
            appendEvent(database, parentId.toString(), QStringLiteral("task.delegates_finished"), {{QStringLiteral("lastChildTaskId"), taskId}});
            moveTo(database, *parent, TaskLifecycle::queued, QStringLiteral("delegates_finished"));
        }
    }

    // Tasks waiting on this one.
    for (const QVariantMap &row :
         database.prepare(QStringLiteral("SELECT task_id FROM agent_task_dependencies WHERE depends_on_task_id = ?"))
             .bind(1, taskId)
             .all()) {
        const auto dependent = AgentTasks::taskById(database, row.value(QStringLiteral("task_id")).toString());
        if (!dependent || statusOf(*dependent) != TaskLifecycle::waitingDependencies) {
            continue; // a paused dependent re-checks when it resumes
        }
        const QString state = dependencyState(database, idOf(*dependent));
        if (state == QStringLiteral("met")) {
            moveTo(database, *dependent, TaskLifecycle::queued, QStringLiteral("dependencies_met"));
        } else if (state == QStringLiteral("broken")) {
            moveTo(database, *dependent, TaskLifecycle::failed, QStringLiteral("dependency_failed:%1").arg(taskId));
        }
    }
}

// The one place a status changes: a compare-and-set on the status the
// caller saw, so two callers can't both move the same task.
void moveTo(CoreDatabase &database, const QVariantMap &task, const QString &to, const QString &reason)
{
    const QString from = statusOf(task);
    const QString taskId = idOf(task);

    if (!TaskLifecycle::canMove(from, to)) {
        refuse(
            QStringLiteral("INVALID_TRANSITION"),
            QStringLiteral("A %1 task can't become %2.").arg(from, to),
            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("from"), from}, {QStringLiteral("to"), to}}
        );
    }

    database
        .prepare(QStringLiteral(
                     "UPDATE agent_tasks SET status = ?, status_reason = ?, "
                     "paused_from = CASE WHEN ? = 'paused' THEN ? ELSE NULL END, "
                     "started_at = CASE WHEN ? = 'running' THEN COALESCE(started_at, %1) ELSE started_at END, "
                     "finished_at = CASE WHEN ? IN ('completed', 'failed', 'cancelled') THEN %1 ELSE NULL END, "
                     "updated_at = %1 WHERE id = ? AND status = ?"
        )
                     .arg(nowSql))
        .bind(1, to)
        .bind(2, reason.isEmpty() ? QVariant() : QVariant(reason))
        .bind(3, to)
        .bind(4, from)
        .bind(5, to)
        .bind(6, to)
        .bind(7, taskId)
        .bind(8, from)
        .run();

    if (database.changes() != 1) {
        refuse(
            QStringLiteral("INVALID_TRANSITION"),
            QStringLiteral("The task changed before it could become %1.").arg(to),
            {{QStringLiteral("taskId"), taskId}}
        );
    }

    appendEvent(
        database,
        taskId,
        QStringLiteral("task.status"),
        {{QStringLiteral("from"), from}, {QStringLiteral("to"), to}, {QStringLiteral("reason"), reason}}
    );

    if (TaskLifecycle::isTerminal(to)) {
        finished(database, taskId);
    }
}

QVariantMap requireStatus(CoreDatabase &database, const QString &taskId, const QStringList &allowed, const QString &action)
{
    const QVariantMap task = AgentTasks::requireTask(database, taskId);
    if (!allowed.contains(statusOf(task))) {
        refuse(
            QStringLiteral("INVALID_TRANSITION"),
            QStringLiteral("Can't %1 a %2 task.").arg(action, statusOf(task)),
            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("status"), statusOf(task)}}
        );
    }
    return task;
}

void charge(CoreDatabase &database, const QString &taskId, const QVariantMap &usage, const QString &reservationId)
{
    const QVariant estimatedValue = usage.value(QStringLiteral("estimatedMicros"));
    const QVariant confirmedValue = usage.value(QStringLiteral("confirmedMicros"));
    const bool confirmed = confirmedValue.isValid() && !isNullish(confirmedValue);
    const qint64 estimated = std::max<qint64>(0, estimatedValue.toLongLong());
    const qint64 confirmedAmount = confirmed ? std::max<qint64>(0, confirmedValue.toLongLong()) : 0;
    const qint64 charged = confirmed ? confirmedAmount : estimated;
    const qint64 inputTokens = std::max<qint64>(0, usage.value(QStringLiteral("inputTokens")).toLongLong());
    const qint64 outputTokens = std::max<qint64>(0, usage.value(QStringLiteral("outputTokens")).toLongLong());

    if (!estimatedValue.isValid() || isNullish(estimatedValue)) {
        refuse(QStringLiteral("BUDGET_REFUSED"), QStringLiteral("Usage needs an estimated cost, even when it is 0."));
    }

    database
        .prepare(QStringLiteral(
                     "UPDATE agent_tasks SET spent_charged_micros = spent_charged_micros + ?, "
                     "spent_estimated_micros = spent_estimated_micros + ?, "
                     "spent_confirmed_micros = spent_confirmed_micros + ?, input_tokens = input_tokens + ?, "
                     "output_tokens = output_tokens + ?, updated_at = %1 WHERE id = ?"
        )
                     .arg(nowSql))
        .bind(1, charged)
        .bind(2, estimated)
        .bind(3, confirmedAmount)
        .bind(4, inputTokens)
        .bind(5, outputTokens)
        .bind(6, taskId)
        .run();

    appendEvent(
        database,
        taskId,
        QStringLiteral("task.usage"),
        {{QStringLiteral("reservationId"), reservationId.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(reservationId)},
         {QStringLiteral("chargedMicros"), charged},
         {QStringLiteral("estimatedMicros"), estimated},
         {QStringLiteral("confirmedMicros"), confirmed ? QVariant(confirmedAmount) : QVariant::fromValue(nullptr)},
         {QStringLiteral("inputTokens"), inputTokens},
         {QStringLiteral("outputTokens"), outputTokens},
         {QStringLiteral("provider"), usage.value(QStringLiteral("provider")).toString()},
         {QStringLiteral("model"), usage.value(QStringLiteral("model")).toString()},
         // provider: the tokens are the provider's count; estimate: it
         // reported none and Archivist estimated them (a cancelled or
         // interrupted request charges its reservation the same way).
         {QStringLiteral("tokenSource"), usage.value(QStringLiteral("tokenSource")).toString().isEmpty() ? QStringLiteral("estimate") : usage.value(QStringLiteral("tokenSource")).toString()}}
    );

    const QVariantMap task = AgentTasks::requireTask(database, taskId);
    if (hasLimit(task) && availableOf(task) < 0) {
        appendEvent(database, taskId, QStringLiteral("budget.exceeded"), {{QStringLiteral("availableMicros"), availableOf(task)}});
        if (statusOf(task) == TaskLifecycle::running) {
            moveTo(database, task, TaskLifecycle::waitingInput, QStringLiteral("budget_exhausted"));
        }
    }
}

QStringList toStrings(const QVariant &value)
{
    QStringList strings;
    for (const QVariant &item : value.toList()) {
        strings.append(item.toString());
    }
    return strings;
}

QVariantList toList(const QStringList &values)
{
    QVariantList list;
    for (const QString &value : values) {
        list.append(value);
    }
    return list;
}

// `runtime`: the runtime itself attaches the task (a review the harness
// requires), not the parent's Agent, so the parent needn't be running or hold
// tasks.delegate. Every size limit still applies.
void checkDelegation(CoreDatabase &database, const QVariantMap &parent, bool runtime)
{
    const AgentTasks::Limits hard = AgentTasks::limits();
    const QString parentId = idOf(parent);
    const int depth = parent.value(QStringLiteral("depth")).toInt() + 1;

    if (runtime && TaskLifecycle::isTerminal(statusOf(parent))) {
        refuse(QStringLiteral("DELEGATION_REFUSED"), QStringLiteral("A finished task can't take on more work."));
    }

    if (!runtime && statusOf(parent) != TaskLifecycle::running) {
        refuse(
            QStringLiteral("DELEGATION_REFUSED"),
            QStringLiteral("Only a running task can delegate; this one is %1.").arg(statusOf(parent))
        );
    }

    if (!runtime && !toStrings(parent.value(QStringLiteral("permissions"))).contains(AgentPolicy::tasksDelegate)) {
        refuse(QStringLiteral("DELEGATION_REFUSED"), QStringLiteral("The parent task isn't allowed to delegate (tasks.delegate)."));
    }

    if (depth > hard.maxDepth) {
        refuse(QStringLiteral("DELEGATION_REFUSED"), QStringLiteral("Tasks can't be nested more than %1 levels deep.").arg(hard.maxDepth));
    }

    // Every ancestor's Agent bounds how far below it work may go.
    QVariantMap ancestor = parent;
    while (true) {
        const int distance = depth - ancestor.value(QStringLiteral("depth")).toInt();
        const int allowed = pinnedPolicy(database, ancestor).value(QStringLiteral("maxDelegationDepth")).toInt();
        // A runtime-attached task (a review the harness requires) wasn't
        // chosen by any ancestor's Agent, so their delegation depth doesn't
        // bound it; the hard depth limit above still does.
        if (!runtime && distance > allowed) {
            refuse(
                QStringLiteral("DELEGATION_REFUSED"),
                QStringLiteral("Task \"%1\" allows delegation %2 level(s) below it.")
                    .arg(ancestor.value(QStringLiteral("title")).toString())
                    .arg(allowed)
            );
        }
        const QVariant up = ancestor.value(QStringLiteral("parentTaskId"));
        if (up.typeId() == QMetaType::Nullptr) {
            break;
        }
        ancestor = AgentTasks::requireTask(database, up.toString());
    }

    const int children =
        database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE parent_task_id = ?"))
            .bind(1, parentId)
            .scalar()
            .toInt();
    const int childCap = runtime
        ? hard.maxChildrenPerTask
        : std::min(hard.maxChildrenPerTask, pinnedPolicy(database, parent).value(QStringLiteral("maxDelegatedTasks")).toInt());
    if (children >= childCap) {
        refuse(
            QStringLiteral("DELEGATION_REFUSED"),
            QStringLiteral("This task already delegated %1 of the %2 tasks it may.").arg(children).arg(childCap)
        );
    }

    const int treeSize =
        database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE root_task_id = ?"))
            .bind(1, parent.value(QStringLiteral("rootTaskId")))
            .scalar()
            .toInt();
    if (treeSize >= hard.maxTasksPerTree) {
        refuse(
            QStringLiteral("DELEGATION_REFUSED"),
            QStringLiteral("This piece of work already has %1 tasks, the most one may have.").arg(hard.maxTasksPerTree)
        );
    }
}
}

namespace AgentTasks
{
Limits limits()
{
    return {};
}

QVariantMap createTask(CoreDatabase &database, const QVariantMap &input)
{
    return atomically(database, [&]() -> QVariantMap {
        const QString key = input.value(QStringLiteral("idempotencyKey")).toString().trimmed();

        if (!key.isEmpty()) {
            const auto existing =
                database.prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE idempotency_key = ?").arg(taskColumns))
                    .bind(1, key)
                    .one();
            if (existing) {
                return {{QStringLiteral("task"), mapTask(database, *existing)}, {QStringLiteral("created"), false}};
            }
        }

        QString reason;
        const auto assignment = TaskContracts::assignment(input.value(QStringLiteral("assignment")), &reason);
        if (!assignment) {
            refuse(QStringLiteral("INVALID_ASSIGNMENT"), reason);
        }

        const QString agentId = input.value(QStringLiteral("agentId")).toString();
        const auto agent = isUuid(agentId) ? AgentRepository::agentById(database, agentId) : std::nullopt;
        if (!agent || !isNullish(agent->value(QStringLiteral("archivedAt")))) {
            refuse(QStringLiteral("AGENT_UNAVAILABLE"), QStringLiteral("The Agent doesn't exist or is archived."));
        }
        const QString agentName = agent->value(QStringLiteral("name")).toString();

        // The version that will run decides what the task may do: a harness
        // locks it, otherwise the task pins the Agent's latest definition.
        // Authorizing against the Agent's current row while executing a
        // locked version would let the two disagree.
        QVariantMap version;
        const QString lockedVersionId = input.value(QStringLiteral("agentVersionId")).toString();
        if (!lockedVersionId.isEmpty()) {
            const auto locked = AgentVersions::versionById(database, lockedVersionId);
            if (!locked || locked->value(QStringLiteral("agentId")).toString() != agentId) {
                refuse(QStringLiteral("AGENT_UNAVAILABLE"), QStringLiteral("The locked Agent version doesn't belong to %1.").arg(agentName));
            }
            version = *locked;
        } else {
            version = AgentVersions::pin(database, agentId);
        }
        const QVariantMap definition = version.value(QStringLiteral("definition")).toMap();
        const QVariantMap policy = AgentPolicy::fromStored(toJson(definition.value(QStringLiteral("policy")).toMap()));

        std::optional<QVariantMap> parent;
        const QString parentId = input.value(QStringLiteral("parentTaskId")).toString();
        if (!parentId.isEmpty()) {
            parent = requireTask(database, parentId);
            checkDelegation(database, *parent, input.value(QStringLiteral("runtimeDelegation")).toBool());
        }

        // Permissions: never more than the pinned version's, the parent's or
        // the ceiling's. The ceiling is whoever assigns the task on someone's
        // behalf: the Agent behind a Chat, or the harness member the task
        // runs as. All three bound it at once.
        const QStringList agentPermissions = toStrings(policy.value(QStringLiteral("permissions")));
        const QVariant ceiling = input.value(QStringLiteral("ceilingPermissions"));
        QStringList parentPermissions = parent ? toStrings(parent->value(QStringLiteral("permissions"))) : AgentPolicy::permissionIds();
        if (ceiling.isValid() && !isNullish(ceiling)) {
            const QStringList bound = toStrings(ceiling);
            parentPermissions.erase(
                std::remove_if(parentPermissions.begin(), parentPermissions.end(), [&](const QString &id) { return !bound.contains(id); }),
                parentPermissions.end()
            );
        }
        QStringList permissions;
        const QVariant requested = assignment->value(QStringLiteral("permissions"));

        if (requested.typeId() == QMetaType::Nullptr) {
            for (const QString &id : agentPermissions) {
                if (parentPermissions.contains(id)) {
                    permissions.append(id);
                }
            }
        } else {
            for (const QString &id : toStrings(requested)) {
                if (!agentPermissions.contains(id)) {
                    refuse(
                        QStringLiteral("PERMISSION_REFUSED"),
                        QStringLiteral("%1 isn't allowed \"%2\".").arg(agentName, id)
                    );
                }
                if (!parentPermissions.contains(id)) {
                    refuse(
                        QStringLiteral("PERMISSION_REFUSED"),
                        QStringLiteral("Delegating can't grant \"%1\": the parent task or the assigner doesn't have it.").arg(id)
                    );
                }
                permissions.append(id);
            }
        }

        const QString provider = definition.value(QStringLiteral("generation")).toMap().value(QStringLiteral("provider")).toString();
        if (AIProvider::isPaid(provider) && !permissions.contains(AgentPolicy::modelsPaid)) {
            refuse(
                QStringLiteral("PERMISSION_REFUSED"),
                QStringLiteral("%1 uses a paid provider (%2), and this task isn't allowed paid models.").arg(agentName, provider)
            );
        }

        // Money: the Agent's per-task cap, then the parent's available budget.
        const QVariantMap budget = assignment->value(QStringLiteral("budget")).toMap();
        QVariant limit = budget.value(QStringLiteral("limitMicros"));
        const QVariant policyLimit = policy.value(QStringLiteral("taskBudgetMicros"));

        if (policyLimit.typeId() != QMetaType::Nullptr) {
            if (limit.typeId() == QMetaType::Nullptr) {
                limit = policyLimit;
            } else if (limit.toLongLong() > policyLimit.toLongLong()) {
                refuse(
                    QStringLiteral("BUDGET_REFUSED"),
                    QStringLiteral("%1 may spend at most %2 micro-USD on one task.").arg(agentName).arg(policyLimit.toLongLong())
                );
            }
        }

        if (parent && hasLimit(*parent)) {
            if (limit.typeId() == QMetaType::Nullptr) {
                refuse(
                    QStringLiteral("BUDGET_REFUSED"),
                    QStringLiteral("A task delegated from a capped task needs its own cap.")
                );
            }
            if (limit.toLongLong() > availableOf(*parent)) {
                refuse(
                    QStringLiteral("BUDGET_REFUSED"),
                    QStringLiteral("The parent task has %1 micro-USD available; this task asks for %2.")
                        .arg(availableOf(*parent))
                        .arg(limit.toLongLong()),
                    {{QStringLiteral("availableMicros"), availableOf(*parent)}}
                );
            }
        }

        if (permissions.contains(AgentPolicy::modelsPaid) && limit.typeId() == QMetaType::Nullptr) {
            refuse(QStringLiteral("BUDGET_REFUSED"), QStringLiteral("Set a spending cap before allowing paid models."));
        }

        const int policyAttempts = policy.value(QStringLiteral("maxAttempts")).toInt();
        const QVariant requestedAttempts = budget.value(QStringLiteral("maxAttempts"));
        const int maxAttempts = std::max(
            1,
            requestedAttempts.typeId() == QMetaType::Nullptr ? policyAttempts
                                                             : std::min(policyAttempts, requestedAttempts.toInt())
        );

        // Dependencies: earlier tasks in the same tree that can still finish.
        const QString taskId = newId();
        const QString rootId = parent ? parent->value(QStringLiteral("rootTaskId")).toString() : taskId;
        const QStringList dependsOn = toStrings(assignment->value(QStringLiteral("dependsOn")));
        bool waiting = false;

        for (const QString &dependencyId : dependsOn) {
            const auto dependency = taskById(database, dependencyId);
            if (!dependency || dependency->value(QStringLiteral("rootTaskId")).toString() != rootId) {
                refuse(
                    QStringLiteral("DEPENDENCY_REFUSED"),
                    QStringLiteral("A task can only wait on tasks in the same piece of work.")
                );
            }
            const QString status = statusOf(*dependency);
            if (status == TaskLifecycle::failed || status == TaskLifecycle::cancelled) {
                refuse(
                    QStringLiteral("DEPENDENCY_REFUSED"),
                    QStringLiteral("Task \"%1\" is %2, so nothing can wait on it.")
                        .arg(dependency->value(QStringLiteral("title")).toString(), status)
                );
            }
            waiting = waiting || status != TaskLifecycle::completed;
        }

        // A sub-task stays in its parent's harness run unless told otherwise.
        const QString harnessRunId = !input.value(QStringLiteral("harnessRunId")).toString().isEmpty()
            ? input.value(QStringLiteral("harnessRunId")).toString()
            : parent ? parent->value(QStringLiteral("harnessRunId")).toString() : QString();
        const QString memberId = input.value(QStringLiteral("memberId")).toString();
        // A sub-task works under its parent's Hat; a root task an AI run
        // delegated under the Hat that run was pinned to when it started;
        // otherwise under its conversation's. Never the Hat the person or
        // the conversation happens to wear now.
        QString hatId = parent ? parent->value(QStringLiteral("hatId")).toString() : QString();
        if (!parent && !input.value(QStringLiteral("originRunId")).toString().isEmpty()) {
            hatId = database.prepare(QStringLiteral("SELECT hat_id FROM ai_runs WHERE id = ?"))
                        .bind(1, input.value(QStringLiteral("originRunId")))
                        .scalar()
                        .toString();
        } else if (!parent && !isNullish(input.value(QStringLiteral("originChatId")))) {
            hatId = database.prepare(QStringLiteral("SELECT hat_id FROM chats WHERE id = ?"))
                        .bind(1, input.value(QStringLiteral("originChatId")))
                        .scalar()
                        .toString();
        }
        if (hatId == QStringLiteral("none")) {
            hatId.clear();
        }
        // A person approves it before it runs (the assigning Agent's policy
        // asked for that); otherwise it waits for dependencies or queues.
        const bool approval = input.value(QStringLiteral("requiresApproval")).toBool();
        const QString status = approval ? TaskLifecycle::waitingInput
            : waiting                   ? TaskLifecycle::waitingDependencies
                                        : TaskLifecycle::queued;

        database
            .prepare(QStringLiteral(
                "INSERT INTO agent_tasks (id, root_task_id, parent_task_id, depth, agent_id, agent_version_id, "
                "idempotency_key, title, contract_version, assignment_json, permissions_json, status, max_attempts, "
                "budget_limit_micros, origin_chat_id, library_id, status_reason, harness_run_id, member_id, hat_id) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
            ))
            .bind(1, taskId)
            .bind(2, rootId)
            .bind(3, parent ? QVariant(parentId) : QVariant())
            .bind(4, parent ? parent->value(QStringLiteral("depth")).toInt() + 1 : 0)
            .bind(5, agentId)
            .bind(6, version.value(QStringLiteral("id")))
            .bind(7, key.isEmpty() ? QVariant() : QVariant(key))
            .bind(8, assignment->value(QStringLiteral("title")))
            .bind(9, TaskContracts::assignmentVersion)
            .bind(10, toJson(*assignment))
            .bind(11, toJson(toList(permissions)))
            .bind(12, status)
            .bind(13, maxAttempts)
            .bind(14, limit.typeId() == QMetaType::Nullptr ? QVariant() : QVariant(limit.toLongLong()))
            .bind(15, isNullish(input.value(QStringLiteral("originChatId"))) ? QVariant() : input.value(QStringLiteral("originChatId")))
            .bind(16, isNullish(input.value(QStringLiteral("libraryId"))) ? QVariant() : input.value(QStringLiteral("libraryId")))
            .bind(17, approval ? QVariant(QStringLiteral("approval_required")) : QVariant())
            .bind(18, harnessRunId.isEmpty() ? QVariant() : QVariant(harnessRunId))
            .bind(19, memberId.isEmpty() ? QVariant() : QVariant(memberId))
            .bind(20, hatId.isEmpty() ? QVariant() : QVariant(hatId))
            .run();

        for (const QString &dependencyId : dependsOn) {
            database
                .prepare(QStringLiteral("INSERT OR IGNORE INTO agent_task_dependencies (task_id, depends_on_task_id) VALUES (?, ?)"))
                .bind(1, taskId)
                .bind(2, dependencyId)
                .run();
        }

        if (parent && hasLimit(*parent)) {
            database
                .prepare(QStringLiteral("UPDATE agent_tasks SET budget_allocated_micros = budget_allocated_micros + ?, "
                                        "updated_at = %1 WHERE id = ?")
                             .arg(nowSql))
                .bind(1, limit.toLongLong())
                .bind(2, parentId)
                .run();
        }

        if (parent) {
            appendEvent(
                database,
                parentId,
                QStringLiteral("task.delegated"),
                {{QStringLiteral("childTaskId"), taskId},
                 {QStringLiteral("agentId"), agentId},
                 {QStringLiteral("agentVersionId"), version.value(QStringLiteral("id"))},
                 {QStringLiteral("memberId"), memberId.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(memberId)},
                 {QStringLiteral("runtime"), input.value(QStringLiteral("runtimeDelegation")).toBool()},
                 {QStringLiteral("title"), assignment->value(QStringLiteral("title"))}}
            );
        }

        appendEvent(
            database,
            taskId,
            QStringLiteral("task.created"),
            {{QStringLiteral("status"), status},
             {QStringLiteral("agentVersion"), version.value(QStringLiteral("version"))},
             {QStringLiteral("permissions"), toList(permissions)},
             {QStringLiteral("limitMicros"), limit.typeId() == QMetaType::Nullptr ? QVariant::fromValue(nullptr) : limit},
             {QStringLiteral("agentId"), agentId},
             {QStringLiteral("agentVersionId"), version.value(QStringLiteral("id"))},
             {QStringLiteral("parentTaskId"), parent ? QVariant(parentId) : QVariant::fromValue(nullptr)},
             {QStringLiteral("harnessRunId"), harnessRunId.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(harnessRunId)},
             {QStringLiteral("memberId"), memberId.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(memberId)}}
        );

        return {{QStringLiteral("task"), requireTask(database, taskId)}, {QStringLiteral("created"), true}};
    });
}

std::optional<QVariantMap> taskById(CoreDatabase &database, const QString &taskId)
{
    const auto row =
        database.prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE id = ?").arg(taskColumns)).bind(1, taskId).one();
    return row ? std::optional<QVariantMap>(mapTask(database, *row)) : std::nullopt;
}

QVariantMap requireTask(CoreDatabase &database, const QString &taskId)
{
    const auto task = taskById(database, taskId);
    if (!task) {
        refuse(QStringLiteral("TASK_NOT_FOUND"), QStringLiteral("Task not found."), {{QStringLiteral("taskId"), taskId}});
    }
    return *task;
}

QVariantList taskTree(CoreDatabase &database, const QString &rootTaskId)
{
    return mapTasks(
        database,
        database
            .prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE root_task_id = ? ORDER BY depth ASC, created_at ASC, rowid ASC")
                         .arg(taskColumns))
            .bind(1, rootTaskId)
            .all()
    );
}

QVariantList childTasks(CoreDatabase &database, const QString &taskId)
{
    return mapTasks(
        database,
        database
            .prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE parent_task_id = ? ORDER BY created_at ASC, rowid ASC")
                         .arg(taskColumns))
            .bind(1, taskId)
            .all()
    );
}

QVariantList chatTasks(CoreDatabase &database, const QString &chatId, int limit)
{
    return mapTasks(
        database,
        database
            .prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE root_task_id IN "
                                    "(SELECT id FROM agent_tasks WHERE parent_task_id IS NULL AND origin_chat_id = ?) "
                                    "ORDER BY created_at DESC, rowid DESC LIMIT ?")
                         .arg(taskColumns))
            .bind(1, chatId)
            .bind(2, limit)
            .all()
    );
}

QVariantList unfinishedTasks(CoreDatabase &database)
{
    return mapTasks(
        database,
        database
            .prepare(QStringLiteral("SELECT %1 FROM agent_tasks WHERE status NOT IN ('completed', 'failed', 'cancelled') "
                                    "ORDER BY created_at ASC, rowid ASC")
                         .arg(taskColumns))
            .all()
    );
}

void recordEvent(CoreDatabase &database, const QString &taskId, const QString &eventType, const QVariantMap &payload)
{
    atomically(database, [&] {
        requireTask(database, taskId);
        appendEvent(database, taskId, eventType, payload);
        return 0;
    });
}

QVariantList events(CoreDatabase &database, const QString &taskId, int afterSequence)
{
    QVariantList list;
    for (const QVariantMap &row :
         database
             .prepare(QStringLiteral("SELECT id, task_id, sequence, event_type, payload_json, created_at "
                                     "FROM agent_task_events WHERE task_id = ? AND sequence > ? ORDER BY sequence ASC"))
             .bind(1, taskId)
             .bind(2, afterSequence)
             .all()) {
        list.append(QVariantMap{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("taskId"), row.value(QStringLiteral("task_id"))},
            {QStringLiteral("sequence"), row.value(QStringLiteral("sequence")).toInt()},
            {QStringLiteral("eventType"), row.value(QStringLiteral("event_type"))},
            {QStringLiteral("payload"), fromJson(row.value(QStringLiteral("payload_json")))},
            {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        });
    }
    return list;
}

namespace {

// Keys whose values are ids, hashes, counts, money, enums or model names:
// what an observer needs to follow a run. Anything else in a payload may
// be text a person or a model wrote (feedback, answers, titles, notes),
// which stays in the local history and never leaves as telemetry.
const QSet<QString> &observableKeys()
{
    static const QSet<QString> keys{
        QStringLiteral("acceptanceMet"),   QStringLiteral("agentId"),          QStringLiteral("agentVersion"),
        QStringLiteral("agentVersionId"),  QStringLiteral("amountMicros"),     QStringLiteral("artifactId"),
        QStringLiteral("attempt"),         QStringLiteral("availableMicros"),  QStringLiteral("callId"),
        QStringLiteral("chargedMicros"),   QStringLiteral("childTaskId"),      QStringLiteral("confirmedMicros"),
        QStringLiteral("contentSha256"),   QStringLiteral("continuation"),     QStringLiteral("durationMs"),
        QStringLiteral("errorCode"),       QStringLiteral("estimatedMicros"),  QStringLiteral("from"),
        QStringLiteral("harnessId"),       QStringLiteral("harnessRunId"),     QStringLiteral("inputTokens"),
        QStringLiteral("lastChildTaskId"), QStringLiteral("limitMicros"),      QStringLiteral("memberId"),
        QStringLiteral("model"),           QStringLiteral("outputBytes"),      QStringLiteral("outputSha256"),
        QStringLiteral("outputTokens"),    QStringLiteral("parentTaskId"),     QStringLiteral("pending"),
        QStringLiteral("pendingDelegates"), QStringLiteral("permissions"),     QStringLiteral("provider"),
        QStringLiteral("recordId"),        QStringLiteral("reservationId"),    QStringLiteral("reviewTaskId"),
        QStringLiteral("reviewer"),        QStringLiteral("revision"),         QStringLiteral("round"),
        QStringLiteral("runtime"),         QStringLiteral("specHash"),         QStringLiteral("status"),
        QStringLiteral("to"),              QStringLiteral("tokenSource"),      QStringLiteral("toolId"),
        QStringLiteral("tools"),           QStringLiteral("verdict"),          QStringLiteral("willRetry"),
    };
    return keys;
}

// A reason is kept only as its leading code ("review_unavailable: ..." ->
// "review_unavailable"); free-form reasons become a length.
QString reasonCode(const QString &reason)
{
    static const QRegularExpression code(QStringLiteral("^[a-z][a-z0-9_]{0,63}"));
    const QRegularExpressionMatch match = code.match(reason);
    if (!match.hasMatch()) {
        return {};
    }
    const QString head = match.captured(0);
    const QString rest = reason.mid(head.size());
    return rest.isEmpty() || rest.startsWith(QLatin1Char(':')) ? head : QString();
}

QVariantMap observablePayload(const QString &eventType, const QVariantMap &payload)
{
    QVariantMap out;
    for (auto it = payload.cbegin(); it != payload.cend(); ++it) {
        if (observableKeys().contains(it.key())) {
            out.insert(it.key(), it.value());
        } else if (it.key() == QStringLiteral("reason") && !reasonCode(it.value().toString()).isEmpty()) {
            out.insert(QStringLiteral("reason"), reasonCode(it.value().toString()));
        } else if (eventType == QStringLiteral("harness.started") && it.key() == QStringLiteral("members")) {
            QVariantList members;
            for (const QVariant &member : it.value().toList()) {
                const QVariantMap m = member.toMap();
                QVariantMap kept;
                for (const QString &key : {QStringLiteral("memberId"), QStringLiteral("agentId"), QStringLiteral("agentVersionId"),
                                           QStringLiteral("personalityId"), QStringLiteral("personalityVersion"), QStringLiteral("personalityHash")}) {
                    kept.insert(key, m.value(key));
                }
                members.append(kept);
            }
            out.insert(QStringLiteral("members"), members);
        } else if (it.value().typeId() == QMetaType::QString) {
            out.insert(it.key() + QStringLiteral("Chars"), it.value().toString().size());
        }
    }
    return out;
}

} // namespace

QVariantList observableEvents(CoreDatabase &database, const QString &taskId, int afterSequence)
{
    QVariantList list;
    for (const QVariant &value : events(database, taskId, afterSequence)) {
        QVariantMap event = value.toMap();
        event.insert(QStringLiteral("payload"), observablePayload(event.value(QStringLiteral("eventType")).toString(), event.value(QStringLiteral("payload")).toMap()));
        list.append(event);
    }
    return list;
}

QVariantMap pinnedAgent(CoreDatabase &database, const QString &taskId)
{
    const QVariantMap task = requireTask(database, taskId);
    const auto version = AgentVersions::versionById(database, task.value(QStringLiteral("agentVersionId")).toString());
    if (!version) {
        refuse(QStringLiteral("AGENT_UNAVAILABLE"), QStringLiteral("The task's Agent version is missing."));
    }
    return *version;
}

QVariantMap start(CoreDatabase &database, const QString &taskId)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::queued}, QStringLiteral("start"));

        // Nothing left to spend: a person decides (raise the cap, cancel).
        if (hasLimit(task) && availableOf(task) <= 0 && budgetOf(task).value(QStringLiteral("limitMicros")).toLongLong() > 0) {
            appendEvent(
                database,
                taskId,
                QStringLiteral("task.input_requested"),
                {{QStringLiteral("question"), QStringLiteral("This task has no budget left. Raise its cap or cancel it.")}}
            );
            moveTo(database, task, TaskLifecycle::waitingInput, QStringLiteral("budget_exhausted"));
            return requireTask(database, taskId);
        }

        // Continuing after delegated work finished, or after a deliberate
        // shutdown, is the same attempt, not a retry: nothing failed.
        QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
        const bool continuing = checkpoint.value(QStringLiteral("continuation")).toBool();
        moveTo(database, task, TaskLifecycle::running, continuing ? QStringLiteral("continuing") : QString());
        if (continuing) {
            checkpoint.remove(QStringLiteral("continuation"));
            database.prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ? WHERE id = ?"))
                .bind(1, toJson(checkpoint))
                .bind(2, taskId)
                .run();
        } else {
            database.prepare(QStringLiteral("UPDATE agent_tasks SET attempt = attempt + 1 WHERE id = ?")).bind(1, taskId).run();
        }
        return requireTask(database, taskId);
    });
}

QVariantMap awaitDelegates(CoreDatabase &database, const QString &taskId)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::running}, QStringLiteral("park"));
        const int pending = unfinishedChildren(database, taskId);
        if (pending == 0) {
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("The task has no unfinished sub-tasks to wait for."));
        }
        QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
        checkpoint.insert(QStringLiteral("continuation"), true);
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
            .bind(1, toJson(checkpoint))
            .bind(2, taskId)
            .run();
        appendEvent(database, taskId, QStringLiteral("task.awaiting_delegates"), {{QStringLiteral("pending"), pending}});
        moveTo(database, requireTask(database, taskId), TaskLifecycle::waitingDependencies, QStringLiteral("awaiting_delegates"));
        return requireTask(database, taskId);
    });
}

QVariantMap suspend(CoreDatabase &database, const QString &taskId, const QString &reason)
{
    return atomically(database, [&] {
        requireStatus(database, taskId, {TaskLifecycle::running}, QStringLiteral("suspend"));

        // A request in flight may already be billed.
        for (const QVariantMap &reservation :
             database
                 .prepare(QStringLiteral("SELECT id, amount_micros FROM agent_task_reservations WHERE task_id = ? AND status = 'open'"))
                 .bind(1, taskId)
                 .all()) {
            settle(
                database,
                reservation.value(QStringLiteral("id")).toString(),
                {{QStringLiteral("estimatedMicros"), reservation.value(QStringLiteral("amount_micros"))},
                 {QStringLiteral("note"), QStringLiteral("suspended: charged the reservation as an estimate")}}
            );
        }

        const QVariantMap task = requireTask(database, taskId);
        if (statusOf(task) != TaskLifecycle::running) {
            return task; // settling crossed the cap: it waits for a person
        }
        QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
        checkpoint.insert(QStringLiteral("continuation"), true);
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
            .bind(1, toJson(checkpoint))
            .bind(2, taskId)
            .run();
        const int pending = unfinishedChildren(database, taskId);
        appendEvent(database, taskId, QStringLiteral("task.suspended"), {{QStringLiteral("reason"), reason}, {QStringLiteral("pendingDelegates"), pending}});
        moveTo(
            database,
            requireTask(database, taskId),
            pending > 0 ? TaskLifecycle::waitingDependencies : TaskLifecycle::queued,
            pending > 0 ? QStringLiteral("awaiting_delegates") : (reason.isEmpty() ? QStringLiteral("suspended") : reason)
        );
        return requireTask(database, taskId);
    });
}

QVariantMap saveCheckpoint(CoreDatabase &database, const QString &taskId, const QVariantMap &checkpoint)
{
    return atomically(database, [&] {
        requireStatus(
            database,
            taskId,
            {TaskLifecycle::running, TaskLifecycle::waitingInput},
            QStringLiteral("checkpoint")
        );
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
            .bind(1, toJson(checkpoint))
            .bind(2, taskId)
            .run();
        appendEvent(database, taskId, QStringLiteral("task.checkpoint"), {{QStringLiteral("keys"), toList(checkpoint.keys())}});
        return requireTask(database, taskId);
    });
}

QVariantMap requestInput(CoreDatabase &database, const QString &taskId, const QString &question, const QString &reason)
{
    return atomically(database, [&] {
        const QVariantMap task =
            requireStatus(database, taskId, {TaskLifecycle::running, TaskLifecycle::queued}, QStringLiteral("ask about"));
        appendEvent(database, taskId, QStringLiteral("task.input_requested"), {{QStringLiteral("question"), question}});
        moveTo(database, task, TaskLifecycle::waitingInput, reason.isEmpty() ? QStringLiteral("question") : reason);
        return requireTask(database, taskId);
    });
}

QVariantMap approve(CoreDatabase &database, const QString &taskId)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::waitingInput}, QStringLiteral("approve"));
        if (task.value(QStringLiteral("statusReason")).toString() != QStringLiteral("approval_required")) {
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("This task isn't waiting for approval."));
        }
        appendEvent(database, taskId, QStringLiteral("task.approved"));
        const QString state = dependencyState(database, taskId);
        moveTo(database, task, TaskLifecycle::queued, QStringLiteral("approved"));
        if (state != QStringLiteral("met")) {
            // Approved, but still waiting for (or broken by) a dependency.
            const QVariantMap queued = requireTask(database, taskId);
            moveTo(database, queued, TaskLifecycle::waitingDependencies, QStringLiteral("approved"));
            if (state == QStringLiteral("broken")) {
                moveTo(database, requireTask(database, taskId), TaskLifecycle::failed, QStringLiteral("dependency_failed"));
            }
        }
        return requireTask(database, taskId);
    });
}

QVariantMap provideInput(CoreDatabase &database, const QString &taskId, const QString &answer)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::waitingInput}, QStringLiteral("answer"));
        if (task.value(QStringLiteral("statusReason")).toString() == QStringLiteral("approval_required")) {
            // An answer is not an approval: only approve() releases it.
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("This task is waiting for approval, not an answer."));
        }
        appendEvent(database, taskId, QStringLiteral("task.input_provided"), {{QStringLiteral("answer"), answer}});

        // Keep the answer with the question in the checkpoint, so the next
        // attempt's prompt carries both (task_prompt.cpp).
        const QString question = database
                                     .prepare(QStringLiteral("SELECT payload_json FROM agent_task_events WHERE task_id = ? "
                                                             "AND event_type = 'task.input_requested' ORDER BY sequence DESC LIMIT 1"))
                                     .bind(1, taskId)
                                     .scalar()
                                     .toString();
        const QString asked = QJsonDocument::fromJson(question.toUtf8()).object().value(QStringLiteral("question")).toString();
        QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
        QVariantList answers = checkpoint.value(QStringLiteral("answers")).toList();
        answers.append(asked.isEmpty() ? answer : QStringLiteral("You asked: %1\nAnswer: %2").arg(asked, answer));
        checkpoint.insert(QStringLiteral("answers"), answers);
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
            .bind(1, toJson(checkpoint))
            .bind(2, taskId)
            .run();

        moveTo(database, requireTask(database, taskId), TaskLifecycle::queued, QStringLiteral("answered"));
        return requireTask(database, taskId);
    });
}

QVariantMap submitResult(CoreDatabase &database, const QString &taskId, const QVariantMap &resultInput)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::running}, QStringLiteral("submit a result for"));

        QString reason;
        const auto result = TaskContracts::result(resultInput, &reason);
        if (!result) {
            refuse(QStringLiteral("INVALID_RESULT"), reason);
        }

        const QVariantMap assignment = task.value(QStringLiteral("assignment")).toMap();
        const QString unanswered = TaskContracts::unansweredCriteria(assignment, *result);
        if (!unanswered.isEmpty()) {
            refuse(QStringLiteral("INVALID_RESULT"), unanswered);
        }

        const int unfinished =
            database
                .prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE parent_task_id = ? "
                                        "AND status NOT IN ('completed', 'failed', 'cancelled')"))
                .bind(1, taskId)
                .scalar()
                .toInt();
        if (unfinished > 0) {
            refuse(
                QStringLiteral("CHILDREN_UNFINISHED"),
                QStringLiteral("Finish or cancel this task's %1 unfinished sub-task(s) first.").arg(unfinished)
            );
        }

        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET result_json = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
            .bind(1, toJson(*result))
            .bind(2, taskId)
            .run();
        appendEvent(
            database,
            taskId,
            QStringLiteral("task.result"),
            {{QStringLiteral("acceptanceMet"), result->value(QStringLiteral("acceptanceMet"))}}
        );

        const bool review = assignment.value(QStringLiteral("reviewRequired")).toBool();
        moveTo(
            database,
            requireTask(database, taskId),
            review ? TaskLifecycle::reviewing : TaskLifecycle::completed,
            review ? QStringLiteral("awaiting_review") : QString()
        );
        return requireTask(database, taskId);
    });
}

QVariantMap acceptResult(CoreDatabase &database, const QString &taskId, const QString &note)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::reviewing}, QStringLiteral("accept"));
        appendEvent(database, taskId, QStringLiteral("review.accepted"), {{QStringLiteral("note"), note}});
        moveTo(database, task, TaskLifecycle::completed, QStringLiteral("accepted"));
        return requireTask(database, taskId);
    });
}

QVariantMap requestChanges(CoreDatabase &database, const QString &taskId, const QString &feedback)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::reviewing}, QStringLiteral("request changes on"));

        QVariantMap checkpoint = task.value(QStringLiteral("checkpoint")).toMap();
        QVariantList notes = checkpoint.value(QStringLiteral("reviewFeedback")).toList();
        notes.append(feedback);
        checkpoint.insert(QStringLiteral("reviewFeedback"), notes);

        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET checkpoint_json = ?, result_json = NULL, updated_at = %1 WHERE id = ?")
                         .arg(nowSql))
            .bind(1, toJson(checkpoint))
            .bind(2, taskId)
            .run();
        appendEvent(
            database,
            taskId,
            QStringLiteral("review.changes_requested"),
            {{QStringLiteral("feedback"), feedback}, {QStringLiteral("previousResult"), task.value(QStringLiteral("result"))}}
        );
        moveTo(database, requireTask(database, taskId), TaskLifecycle::queued, QStringLiteral("changes_requested"));
        return requireTask(database, taskId);
    });
}

QVariantMap rejectResult(CoreDatabase &database, const QString &taskId, const QString &reason)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::reviewing}, QStringLiteral("reject"));
        appendEvent(database, taskId, QStringLiteral("review.rejected"), {{QStringLiteral("reason"), reason}});
        moveTo(database, task, TaskLifecycle::failed, QStringLiteral("rejected"));
        return requireTask(database, taskId);
    });
}

QVariantMap failAttempt(CoreDatabase &database, const QString &taskId, const QString &code, const QString &message)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::running}, QStringLiteral("fail"));
        const int attempt = task.value(QStringLiteral("attempt")).toInt();
        const int maximum = task.value(QStringLiteral("maxAttempts")).toInt();
        const bool retry = attempt < maximum;

        appendEvent(
            database,
            taskId,
            QStringLiteral("task.attempt_failed"),
            {{QStringLiteral("attempt"), attempt},
             {QStringLiteral("maxAttempts"), maximum},
             {QStringLiteral("code"), code},
             {QStringLiteral("message"), message},
             {QStringLiteral("willRetry"), retry}}
        );
        moveTo(database, task, retry ? TaskLifecycle::queued : TaskLifecycle::failed, code);
        return requireTask(database, taskId);
    });
}

QVariantMap pause(CoreDatabase &database, const QString &taskId, const QString &reason)
{
    return atomically(database, [&] {
        const QVariantMap task = requireTask(database, taskId);
        if (TaskLifecycle::isTerminal(statusOf(task))) {
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("A %1 task can't be paused.").arg(statusOf(task)));
        }

        for (const QVariant &item : subtree(database, taskId)) {
            const QVariantMap member = item.toMap();
            const QString status = statusOf(member);
            if (!TaskLifecycle::isTerminal(status) && status != TaskLifecycle::paused) {
                moveTo(database, member, TaskLifecycle::paused, reason.isEmpty() ? QStringLiteral("paused") : reason);
            }
        }
        return requireTask(database, taskId);
    });
}

QVariantMap resume(CoreDatabase &database, const QString &taskId)
{
    return atomically(database, [&] {
        requireStatus(database, taskId, {TaskLifecycle::paused}, QStringLiteral("resume"));

        // Parents first, so a sub-task never resumes under a paused parent.
        QVariantList members = subtree(database, taskId);
        std::reverse(members.begin(), members.end());

        for (const QVariant &item : members) {
            const QVariantMap member = item.toMap();
            if (statusOf(member) != TaskLifecycle::paused) {
                continue;
            }

            const QString from = member.value(QStringLiteral("pausedFrom")).toString();
            QString to = TaskLifecycle::queued;
            if (from == TaskLifecycle::waitingInput || from == TaskLifecycle::reviewing) {
                to = from;
            } else if (from == TaskLifecycle::waitingDependencies) {
                const QString state = dependencyState(database, idOf(member));
                // A parent parked for its delegates keeps waiting for them;
                // finishing the last one queues it (finished()).
                to = state == QStringLiteral("met") && unfinishedChildren(database, idOf(member)) == 0
                    ? TaskLifecycle::queued
                    : TaskLifecycle::waitingDependencies;
            }

            moveTo(database, member, to, QStringLiteral("resumed"));

            if (to == TaskLifecycle::waitingDependencies
                && dependencyState(database, idOf(member)) == QStringLiteral("broken")) {
                moveTo(database, requireTask(database, idOf(member)), TaskLifecycle::failed, QStringLiteral("dependency_failed"));
            }
        }
        return requireTask(database, taskId);
    });
}

QVariantMap cancel(CoreDatabase &database, const QString &taskId, const QString &reason)
{
    return atomically(database, [&] {
        const QVariantMap task = requireTask(database, taskId);
        if (TaskLifecycle::isTerminal(statusOf(task))) {
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("The task is already %1.").arg(statusOf(task)));
        }

        // Deepest first, so each parent settles its children's money before
        // it finishes itself. Re-read each one: finishing a task can move
        // tasks that wait on it.
        for (const QVariant &item : subtree(database, taskId)) {
            const QVariantMap member = requireTask(database, idOf(item.toMap()));
            if (!TaskLifecycle::isTerminal(statusOf(member))) {
                moveTo(database, member, TaskLifecycle::cancelled, reason.isEmpty() ? QStringLiteral("cancelled") : reason);
            }
        }
        return requireTask(database, taskId);
    });
}

int recoverInterrupted(CoreDatabase &database, const QString &harnessRunId)
{
    return atomically(database, [&] {
        int moved = 0;

        for (const QVariantMap &row :
             database.prepare(QStringLiteral("SELECT id FROM agent_tasks WHERE status = 'running' AND (? = '' OR harness_run_id = ?) "
                                             "ORDER BY depth DESC"))
                 .bind(1, harnessRunId)
                 .bind(2, harnessRunId)
                 .all()) {
            const QString taskId = row.value(QStringLiteral("id")).toString();

            // Money in flight when the process died may have been spent.
            for (const QVariantMap &reservation :
                 database
                     .prepare(QStringLiteral("SELECT id, amount_micros FROM agent_task_reservations "
                                             "WHERE task_id = ? AND status = 'open'"))
                     .bind(1, taskId)
                     .all()) {
                settle(
                    database,
                    reservation.value(QStringLiteral("id")).toString(),
                    {{QStringLiteral("estimatedMicros"), reservation.value(QStringLiteral("amount_micros"))},
                     {QStringLiteral("note"), QStringLiteral("interrupted: charged the reservation as an estimate")}}
                );
            }

            const QVariantMap task = requireTask(database, taskId);
            if (statusOf(task) != TaskLifecycle::running) {
                ++moved; // settling crossed the cap and moved it to waiting_input
                continue;
            }

            const bool retry = task.value(QStringLiteral("attempt")).toInt() < task.value(QStringLiteral("maxAttempts")).toInt();
            appendEvent(database, taskId, QStringLiteral("task.recovered"), {{QStringLiteral("attempt"), task.value(QStringLiteral("attempt"))}, {QStringLiteral("willRetry"), retry}});
            moveTo(database, task, retry ? TaskLifecycle::queued : TaskLifecycle::failed, QStringLiteral("interrupted"));
            ++moved;
        }

        return moved;
    });
}

QVariantMap reserve(CoreDatabase &database, const QString &taskId, qint64 amountMicros)
{
    return atomically(database, [&] {
        const QVariantMap task = requireStatus(database, taskId, {TaskLifecycle::running}, QStringLiteral("reserve money for"));

        if (amountMicros < 0) {
            refuse(QStringLiteral("BUDGET_REFUSED"), QStringLiteral("A reservation can't be negative."));
        }

        if (hasLimit(task) && amountMicros > availableOf(task)) {
            refuse(
                QStringLiteral("BUDGET_EXHAUSTED"),
                QStringLiteral("The task has %1 micro-USD available; the request may cost up to %2.")
                    .arg(availableOf(task))
                    .arg(amountMicros),
                {{QStringLiteral("taskId"), taskId}, {QStringLiteral("availableMicros"), availableOf(task)}}
            );
        }

        const QString reservationId = newId();
        database
            .prepare(QStringLiteral("INSERT INTO agent_task_reservations (id, task_id, amount_micros) VALUES (?, ?, ?)"))
            .bind(1, reservationId)
            .bind(2, taskId)
            .bind(3, amountMicros)
            .run();
        database
            .prepare(QStringLiteral("UPDATE agent_tasks SET budget_reserved_micros = budget_reserved_micros + ?, "
                                    "updated_at = %1 WHERE id = ?")
                         .arg(nowSql))
            .bind(1, amountMicros)
            .bind(2, taskId)
            .run();
        appendEvent(
            database,
            taskId,
            QStringLiteral("budget.reserved"),
            {{QStringLiteral("reservationId"), reservationId}, {QStringLiteral("amountMicros"), amountMicros}}
        );

        return QVariantMap{{QStringLiteral("reservationId"), reservationId}, {QStringLiteral("task"), requireTask(database, taskId)}};
    });
}

namespace
{
QVariantMap closeReservation(CoreDatabase &database, const QString &reservationId, const QString &status)
{
    const auto reservation =
        database.prepare(QStringLiteral("SELECT task_id, amount_micros FROM agent_task_reservations WHERE id = ? AND status = 'open'"))
            .bind(1, reservationId)
            .one();
    if (!reservation) {
        refuse(QStringLiteral("RESERVATION_NOT_FOUND"), QStringLiteral("No open reservation with that id."));
    }

    database
        .prepare(QStringLiteral("UPDATE agent_task_reservations SET status = ?, closed_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, status)
        .bind(2, reservationId)
        .run();
    database
        .prepare(QStringLiteral("UPDATE agent_tasks SET budget_reserved_micros = MAX(0, budget_reserved_micros - ?), "
                                "updated_at = %1 WHERE id = ?")
                     .arg(nowSql))
        .bind(1, reservation->value(QStringLiteral("amount_micros")))
        .bind(2, reservation->value(QStringLiteral("task_id")))
        .run();
    return *reservation;
}
}

QVariantMap settle(CoreDatabase &database, const QString &reservationId, const QVariantMap &usage)
{
    return atomically(database, [&] {
        const QVariantMap reservation = closeReservation(database, reservationId, QStringLiteral("settled"));
        const QString taskId = reservation.value(QStringLiteral("task_id")).toString();
        charge(database, taskId, usage, reservationId);
        return requireTask(database, taskId);
    });
}

QVariantMap release(CoreDatabase &database, const QString &reservationId)
{
    return atomically(database, [&] {
        const QVariantMap reservation = closeReservation(database, reservationId, QStringLiteral("released"));
        const QString taskId = reservation.value(QStringLiteral("task_id")).toString();
        appendEvent(
            database,
            taskId,
            QStringLiteral("budget.released"),
            {{QStringLiteral("reservationId"), reservationId},
             {QStringLiteral("amountMicros"), reservation.value(QStringLiteral("amount_micros"))}}
        );
        return requireTask(database, taskId);
    });
}

QVariantMap recordUsage(CoreDatabase &database, const QString &taskId, const QVariantMap &usage)
{
    return atomically(database, [&] {
        const QVariantMap task = requireTask(database, taskId);
        if (TaskLifecycle::isTerminal(statusOf(task))) {
            refuse(QStringLiteral("INVALID_TRANSITION"), QStringLiteral("A %1 task can't record usage.").arg(statusOf(task)));
        }
        charge(database, taskId, usage, {});
        return requireTask(database, taskId);
    });
}
}
