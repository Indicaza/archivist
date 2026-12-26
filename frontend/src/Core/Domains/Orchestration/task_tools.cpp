#include "task_tools.h"

#include "agent_tasks.h"
#include "task_lifecycle.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace
{
constexpr int maximumListed = 30;
constexpr int maximumEvents = 12;
// $1,000 in cents: a cap above this is almost certainly a mistake.
constexpr int maximumBudgetCents = 100000;

const QStringList &steerActions()
{
    static const QStringList actions{
        QStringLiteral("pause"),
        QStringLiteral("resume"),
        QStringLiteral("cancel"),
        QStringLiteral("answer"),
        QStringLiteral("accept"),
        QStringLiteral("request_changes"),
    };
    return actions;
}

const QStringList &listFilters()
{
    static const QStringList filters{QStringLiteral("unfinished"), QStringLiteral("all")};
    return filters;
}

[[noreturn]] void refuse(const QString &message)
{
    throw ToolError(QStringLiteral("permission_denied"), message);
}

CoreDatabase &database(const Context &context)
{
    if (!context.database) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("The task tools need a database."));
    }
    return *context.database;
}

// Runs a task operation, turning its CoreError into a tool error the model
// can act on (the refusal's code travels in details).
template <typename Operation>
auto attempt(Operation operation) -> decltype(operation())
{
    try {
        return operation();
    } catch (const CoreError &error) {
        throw ToolError(
            QStringLiteral("execution_failed"),
            error.message(),
            {{QStringLiteral("code"), error.details().value(QStringLiteral("code"))}}
        );
    }
}

// The Agent this run speaks as, read from the run itself; it must hold
// tasks.delegate (the runtime checked too, but a tool is never the only guard).
QVariantMap runAgent(const Context &context)
{
    CoreDatabase &db = database(context);
    const QString agentId =
        db.prepare(QStringLiteral("SELECT agent_id FROM ai_runs WHERE id = ?")).bind(1, context.runId).scalar().toString();
    const auto agent = agentId.isEmpty() ? std::nullopt : AgentRepository::agentById(db, agentId);
    if (!agent) {
        refuse(QStringLiteral("This conversation's Agent could not be found."));
    }
    const QVariantMap policy = agent->value(QStringLiteral("policy")).toMap();
    if (!policy.value(QStringLiteral("permissions")).toStringList().contains(AgentPolicy::tasksDelegate)) {
        refuse(QStringLiteral("This conversation's Agent isn't allowed to assign tasks (tasks.delegate)."));
    }
    return *agent;
}

// A task assigned from this Chat, or one under such a task. Others are not
// this conversation's to read or steer.
QVariantMap chatTask(const Context &context, const QString &taskId)
{
    CoreDatabase &db = database(context);
    const auto task = AgentTasks::taskById(db, taskId);
    if (task) {
        const auto root = AgentTasks::taskById(db, task->value(QStringLiteral("rootTaskId")).toString());
        if (root && root->value(QStringLiteral("originChatId")).toString() == context.chatId) {
            return *task;
        }
    }
    throw ToolError(
        QStringLiteral("execution_failed"),
        QStringLiteral("No task %1 was assigned from this conversation.").arg(taskId),
        {{QStringLiteral("code"), QStringLiteral("TASK_NOT_FOUND")}}
    );
}

QString latestQuestion(CoreDatabase &db, const QString &taskId)
{
    QString question;
    for (const QVariant &value : AgentTasks::events(db, taskId)) {
        const QVariantMap event = value.toMap();
        if (event.value(QStringLiteral("eventType")).toString() == QLatin1String("task.input_requested")) {
            question = event.value(QStringLiteral("payload")).toMap().value(QStringLiteral("question")).toString();
        }
    }
    return question;
}

QString agentName(CoreDatabase &db, const QString &agentId)
{
    const auto agent = AgentRepository::agentById(db, agentId);
    return agent ? agent->value(QStringLiteral("name")).toString() : QString();
}

// Enough to talk about a task: no assignment body, no events.
QVariantMap summary(CoreDatabase &db, const QVariantMap &task)
{
    const QVariantMap budget = task.value(QStringLiteral("budget")).toMap();
    const QString status = task.value(QStringLiteral("status")).toString();
    QVariantMap entry{
        {QStringLiteral("id"), task.value(QStringLiteral("id"))},
        {QStringLiteral("title"), task.value(QStringLiteral("title"))},
        {QStringLiteral("agentId"), task.value(QStringLiteral("agentId"))},
        {QStringLiteral("agentName"), agentName(db, task.value(QStringLiteral("agentId")).toString())},
        {QStringLiteral("parentTaskId"), task.value(QStringLiteral("parentTaskId"))},
        {QStringLiteral("status"), status},
        {QStringLiteral("statusReason"), task.value(QStringLiteral("statusReason"))},
        {QStringLiteral("attempt"), task.value(QStringLiteral("attempt"))},
        {QStringLiteral("maxAttempts"), task.value(QStringLiteral("maxAttempts"))},
        {QStringLiteral("budget"),
         QVariantMap{
             {QStringLiteral("limitMicros"), budget.value(QStringLiteral("limitMicros"))},
             {QStringLiteral("spentMicros"), budget.value(QStringLiteral("chargedMicros"))},
         }},
        {QStringLiteral("updatedAt"), task.value(QStringLiteral("updatedAt"))},
    };
    if (status == TaskLifecycle::waitingInput) {
        const QString reason = task.value(QStringLiteral("statusReason")).toString();
        if (reason == QLatin1String("question")) {
            entry.insert(QStringLiteral("question"), latestQuestion(db, task.value(QStringLiteral("id")).toString()));
        } else {
            // approval_required, budget_exhausted, price_unknown: a person's call.
            entry.insert(QStringLiteral("needsPerson"), true);
        }
    }
    const QVariantMap result = task.value(QStringLiteral("result")).toMap();
    if (!result.isEmpty()) {
        entry.insert(QStringLiteral("resultSummary"), result.value(QStringLiteral("summary")));
        entry.insert(QStringLiteral("acceptanceMet"), result.value(QStringLiteral("acceptanceMet")));
    }
    return entry;
}

QStringList stringList(const QVariantMap &map, const QString &key, int maximumItems, int maximumLength)
{
    const QVariant value = map.value(key);
    if (value.typeId() != QMetaType::QVariantList && value.typeId() != QMetaType::QStringList) {
        invalid(key, QStringLiteral("Expected array."));
    }
    const QVariantList items = value.toList();
    if (items.size() > maximumItems) {
        invalid(key, QStringLiteral("At most %1 items.").arg(maximumItems));
    }
    QStringList list;
    for (int index = 0; index < items.size(); ++index) {
        const QString path = QStringLiteral("%1[%2]").arg(key).arg(index);
        if (items.at(index).typeId() != QMetaType::QString) {
            invalid(path, QStringLiteral("Expected string."));
        }
        const QString text = items.at(index).toString().trimmed();
        if (text.isEmpty() || text.size() > maximumLength) {
            invalid(path, QStringLiteral("Expected 1 to %1 characters.").arg(maximumLength));
        }
        list.append(text);
    }
    return list;
}

QVariantMap arraySchema(int maximumItems, int maximumLength, const QString &description)
{
    return {
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), stringSchema(1, maximumLength)},
        {QStringLiteral("maxItems"), maximumItems},
        {QStringLiteral("description"), description},
    };
}

QVariantMap booleanSchema(const QString &description)
{
    return {{QStringLiteral("type"), QStringLiteral("boolean")}, {QStringLiteral("description"), description}};
}

// ---- tasks_assign ----

const QStringList &assignKeys()
{
    static const QStringList keys{
        QStringLiteral("agent"),
        QStringLiteral("title"),
        QStringLiteral("objective"),
        QStringLiteral("acceptanceCriteria"),
        QStringLiteral("context"),
        QStringLiteral("constraints"),
        QStringLiteral("budgetCents"),
        QStringLiteral("reviewRequired"),
    };
    return keys;
}

QVariantMap parseAssign(const QVariant &input)
{
    const QVariantMap map = strictObject(input, assignKeys());
    const QStringList criteria = stringList(map, QStringLiteral("acceptanceCriteria"), 12, 500);
    if (criteria.isEmpty()) {
        invalid(QStringLiteral("acceptanceCriteria"), QStringLiteral("Give at least one acceptance criterion."));
    }
    return {
        {QStringLiteral("agent"), stringField(map, QStringLiteral("agent"), 1, 200, true)},
        {QStringLiteral("title"), stringField(map, QStringLiteral("title"), 1, 160, true)},
        {QStringLiteral("objective"), stringField(map, QStringLiteral("objective"), 1, 4000, true)},
        {QStringLiteral("acceptanceCriteria"), criteria},
        {QStringLiteral("context"), stringList(map, QStringLiteral("context"), 20, 4000)},
        {QStringLiteral("constraints"), stringList(map, QStringLiteral("constraints"), 20, 1000)},
        {QStringLiteral("budgetCents"), intField(map, QStringLiteral("budgetCents"), 0, maximumBudgetCents)},
        {QStringLiteral("reviewRequired"), boolField(map, QStringLiteral("reviewRequired"))},
    };
}

// The assignee, by id or by name (case-insensitive). Archived Agents can't
// take work.
QVariantMap resolveAgent(CoreDatabase &db, const QString &reference)
{
    QVariantList byName;
    for (const QVariant &value : AgentRepository::activeAgents(db)) {
        const QVariantMap agent = value.toMap();
        if (agent.value(QStringLiteral("id")).toString() == reference) {
            return agent;
        }
        if (agent.value(QStringLiteral("name")).toString().compare(reference, Qt::CaseInsensitive) == 0) {
            byName.append(agent);
        }
    }
    if (byName.size() == 1) {
        return byName.first().toMap();
    }
    throw ToolError(
        QStringLiteral("invalid_input"),
        byName.isEmpty() ? QStringLiteral("No active Agent is called \"%1\". tasks_list returns the Agents.").arg(reference)
                         : QStringLiteral("Several Agents are called \"%1\": use its id from tasks_list.").arg(reference)
    );
}

QVariantMap assign(const QVariantMap &input, Context &context)
{
    CoreDatabase &db = database(context);
    const QVariantMap assigner = runAgent(context);
    const QVariantMap policy = assigner.value(QStringLiteral("policy")).toMap();
    const QStringList ceiling = policy.value(QStringLiteral("permissions")).toStringList();
    const QStringList approvals = policy.value(QStringLiteral("approvalRequired")).toStringList();
    const QVariantMap assignee = resolveAgent(db, input.value(QStringLiteral("agent")).toString());

    // A person approves first when the assigning Agent's policy says so:
    // for every delegation, or for one that may spend on a paid model.
    const QStringList assigneePermissions =
        assignee.value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList();
    const bool paid = assigneePermissions.contains(AgentPolicy::modelsPaid) && ceiling.contains(AgentPolicy::modelsPaid);
    const bool requiresApproval =
        approvals.contains(AgentPolicy::tasksDelegate) || (paid && approvals.contains(AgentPolicy::modelsPaid));

    QVariantMap assignment{
        {QStringLiteral("title"), input.value(QStringLiteral("title"))},
        {QStringLiteral("objective"), input.value(QStringLiteral("objective"))},
        {QStringLiteral("acceptanceCriteria"), input.value(QStringLiteral("acceptanceCriteria"))},
        {QStringLiteral("context"), input.value(QStringLiteral("context"))},
        {QStringLiteral("constraints"), input.value(QStringLiteral("constraints"))},
        {QStringLiteral("reviewRequired"), input.value(QStringLiteral("reviewRequired"))},
    };
    const int cents = input.value(QStringLiteral("budgetCents")).toInt();
    if (cents > 0) {
        assignment.insert(QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), qint64(cents) * 10000}});
    }

    // The same call twice in one run (a retried round) is one task.
    const QByteArray canonical = QJsonDocument(QJsonObject::fromVariantMap(input)).toJson(QJsonDocument::Compact);
    const QString key = QStringLiteral("chat-run:%1:%2").arg(
        context.runId,
        QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex().left(32))
    );

    const QVariantMap created = attempt([&] {
        return AgentTasks::createTask(
            db,
            {
                {QStringLiteral("agentId"), assignee.value(QStringLiteral("id"))},
                {QStringLiteral("assignment"), assignment},
                {QStringLiteral("idempotencyKey"), key},
                {QStringLiteral("originChatId"), context.chatId},
                // The task works under the Hat this run was pinned to.
                {QStringLiteral("originRunId"), context.runId},
                {QStringLiteral("libraryId"), context.libraryId.isEmpty() ? QVariant() : QVariant(context.libraryId)},
                {QStringLiteral("ceilingPermissions"), ceiling},
                {QStringLiteral("requiresApproval"), requiresApproval},
            }
        );
    });

    const QVariantMap task = created.value(QStringLiteral("task")).toMap();
    QString note;
    if (requiresApproval) {
        note = QStringLiteral("Held until the person approves it. Tell them it is waiting for their approval.");
    } else {
        note = QStringLiteral("Queued; it runs in the background. Use tasks_get to follow it.");
    }
    return {
        {QStringLiteral("task"), summary(db, task)},
        {QStringLiteral("created"), created.value(QStringLiteral("created"))},
        {QStringLiteral("permissions"), task.value(QStringLiteral("permissions"))},
        {QStringLiteral("note"), note},
    };
}

// ---- tasks_list / tasks_get ----

QVariantMap list(const QVariantMap &input, Context &context)
{
    CoreDatabase &db = database(context);
    const QVariantMap assigner = runAgent(context);
    const bool unfinishedOnly = input.value(QStringLiteral("filter")).toString() == QLatin1String("unfinished");

    QVariantList tasks;
    for (const QVariant &value : AgentTasks::chatTasks(db, context.chatId, 200)) {
        const QVariantMap task = value.toMap();
        if (unfinishedOnly && TaskLifecycle::isTerminal(task.value(QStringLiteral("status")).toString())) {
            continue;
        }
        tasks.append(summary(db, task));
        if (tasks.size() >= maximumListed) {
            break;
        }
    }

    QVariantList agents;
    for (const QVariant &value : AgentRepository::activeAgents(db)) {
        const QVariantMap agent = value.toMap();
        if (agent.value(QStringLiteral("id")) == assigner.value(QStringLiteral("id"))) {
            continue;
        }
        const QVariantMap generation = agent.value(QStringLiteral("generation")).toMap();
        agents.append(QVariantMap{
            {QStringLiteral("id"), agent.value(QStringLiteral("id"))},
            {QStringLiteral("name"), agent.value(QStringLiteral("name"))},
            {QStringLiteral("role"), agent.value(QStringLiteral("role"))},
            {QStringLiteral("provider"), generation.value(QStringLiteral("provider"))},
            {QStringLiteral("model"), generation.value(QStringLiteral("model"))},
        });
    }

    return {{QStringLiteral("tasks"), tasks}, {QStringLiteral("agents"), agents}};
}

QVariantMap get(const QVariantMap &input, Context &context)
{
    CoreDatabase &db = database(context);
    runAgent(context);
    const QVariantMap task = chatTask(context, input.value(QStringLiteral("taskId")).toString());
    const QString taskId = task.value(QStringLiteral("id")).toString();

    QVariantMap detail = summary(db, task);
    detail.insert(QStringLiteral("assignment"), task.value(QStringLiteral("assignment")));
    detail.insert(QStringLiteral("result"), task.value(QStringLiteral("result")));
    detail.insert(QStringLiteral("dependsOn"), task.value(QStringLiteral("dependsOn")));

    QVariantList children;
    for (const QVariant &child : AgentTasks::childTasks(db, taskId)) {
        children.append(summary(db, child.toMap()));
    }
    detail.insert(QStringLiteral("subTasks"), children);

    const QVariantList all = AgentTasks::events(db, taskId);
    QVariantList recent;
    for (qsizetype index = std::max<qsizetype>(0, all.size() - maximumEvents); index < all.size(); ++index) {
        const QVariantMap event = all.at(index).toMap();
        recent.append(QVariantMap{
            {QStringLiteral("eventType"), event.value(QStringLiteral("eventType"))},
            {QStringLiteral("payload"), event.value(QStringLiteral("payload"))},
            {QStringLiteral("createdAt"), event.value(QStringLiteral("createdAt"))},
        });
    }
    detail.insert(QStringLiteral("recentEvents"), recent);
    return {{QStringLiteral("task"), detail}};
}

// ---- tasks_steer ----

QVariantMap parseSteer(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("taskId"), QStringLiteral("action"), QStringLiteral("message")});
    const QString action = enumField(map, QStringLiteral("action"), steerActions());
    const QString message = stringField(map, QStringLiteral("message"), 0, 4000, true, QString());
    if ((action == QLatin1String("answer") || action == QLatin1String("request_changes")) && message.isEmpty()) {
        invalid(QStringLiteral("message"), QStringLiteral("%1 needs a message.").arg(action));
    }
    return {
        {QStringLiteral("taskId"), stringField(map, QStringLiteral("taskId"), 1, 64, true)},
        {QStringLiteral("action"), action},
        {QStringLiteral("message"), message},
    };
}

QVariantMap steer(const QVariantMap &input, Context &context)
{
    CoreDatabase &db = database(context);
    runAgent(context);
    const QVariantMap task = chatTask(context, input.value(QStringLiteral("taskId")).toString());
    const QString taskId = task.value(QStringLiteral("id")).toString();
    const QString action = input.value(QStringLiteral("action")).toString();
    const QString message = input.value(QStringLiteral("message")).toString();

    if (action == QLatin1String("answer")) {
        const QString reason = task.value(QStringLiteral("statusReason")).toString();
        if (task.value(QStringLiteral("status")).toString() == TaskLifecycle::waitingInput && reason != QLatin1String("question")) {
            // Approval, budget and pricing holds are the person's.
            refuse(QStringLiteral("This task is waiting for the person (%1), not for an answer.").arg(reason));
        }
    }
    // Cancelling throws work away and accepting makes a result count: only
    // on a turn the person sent, never in an automated run.
    if ((action == QLatin1String("cancel") || action == QLatin1String("accept")) && !context.workspaceExplicit) {
        refuse(QStringLiteral("Only the person can %1 a task outside their own turn.").arg(action));
    }

    const QVariantMap updated = attempt([&]() -> QVariantMap {
        if (action == QLatin1String("pause")) {
            return AgentTasks::pause(db, taskId, message);
        }
        if (action == QLatin1String("resume")) {
            return AgentTasks::resume(db, taskId);
        }
        if (action == QLatin1String("cancel")) {
            return AgentTasks::cancel(db, taskId, message);
        }
        if (action == QLatin1String("answer")) {
            return AgentTasks::provideInput(db, taskId, message);
        }
        if (action == QLatin1String("accept")) {
            return AgentTasks::acceptResult(db, taskId, message);
        }
        return AgentTasks::requestChanges(db, taskId, message);
    });
    return {{QStringLiteral("action"), action}, {QStringLiteral("task"), summary(db, updated)}};
}

QVariantMap taskSummaryOutput(const QVariantMap &output)
{
    const QVariantMap task = output.value(QStringLiteral("task")).toMap();
    return {
        {QStringLiteral("taskId"), task.value(QStringLiteral("id"))},
        {QStringLiteral("status"), task.value(QStringLiteral("status"))},
        {QStringLiteral("statusReason"), task.value(QStringLiteral("statusReason"))},
    };
}

QList<AITools::Definition> taskTools()
{
    using AITools::readOnlyPermission;
    using AITools::safeLocalMutationPermission;
    using AITools::tasksMode;

    QList<AITools::Definition> tools;
    tools.append({
        QStringLiteral("tasks_assign"),
        QStringLiteral("Assign Agent Task"),
        QStringLiteral(
            "Assign a task to another Agent; it runs in the background and survives this conversation. Use it when the "
            "person asks for work to be handed off or done by an Agent. Write a self-contained assignment: the assignee "
            "sees only these fields, not this conversation. agent: an Agent's id or exact name from tasks_list. "
            "acceptanceCriteria: how success is checked, one per item. context, constraints: [] for none. budgetCents: a spending cap in US cents (0 = none; an Agent on a paid "
            "model needs one). The task gets at most this conversation's Agent's permissions. It may be held for the "
            "person's approval: say so when the note does."
        ),
        safeLocalMutationPermission, tasksMode,
        objectSchema(
            {
                {QStringLiteral("agent"), stringSchema(1, 200, QStringLiteral("Agent id or name."))},
                {QStringLiteral("title"), stringSchema(1, 160, QStringLiteral("Short label."))},
                {QStringLiteral("objective"), stringSchema(1, 4000, QStringLiteral("What done looks like."))},
                {QStringLiteral("acceptanceCriteria"), arraySchema(12, 500, QStringLiteral("At least one check."))},
                {QStringLiteral("context"), arraySchema(20, 4000, QStringLiteral("Notes the assignee needs."))},
                {QStringLiteral("constraints"), arraySchema(20, 1000, QStringLiteral("Rules the work must keep."))},
                {QStringLiteral("budgetCents"), integerSchema(0, maximumBudgetCents)},
                {QStringLiteral("reviewRequired"), booleanSchema(QStringLiteral("The result waits for review before it counts."))},
            },
            assignKeys()
        ),
        parseAssign,
        assign,
        [](const QVariantMap &input) {
            return pick(input, {QStringLiteral("agent"), QStringLiteral("title"), QStringLiteral("budgetCents"), QStringLiteral("reviewRequired")});
        },
        [](const QVariantMap &output) {
            QVariantMap summary = taskSummaryOutput(output);
            summary.insert(QStringLiteral("created"), output.value(QStringLiteral("created")));
            return summary;
        },
    });
    tools.append({
        QStringLiteral("tasks_list"),
        QStringLiteral("List Agent Tasks"),
        QStringLiteral(
            "The tasks assigned from this conversation (newest first, with their sub-tasks) and the Agents that can take "
            "one. filter: unfinished or all. A task with needsPerson is held for the person (approval, budget or "
            "pricing): tell them; you can't release it. Read-only."
        ),
        readOnlyPermission, tasksMode,
        objectSchema({{QStringLiteral("filter"), enumSchema(listFilters(), QStringLiteral("unfinished or all."))}}, {QStringLiteral("filter")}),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("filter")});
            return QVariantMap{
                {QStringLiteral("filter"),
                 map.contains(QStringLiteral("filter")) ? enumField(map, QStringLiteral("filter"), listFilters()) : QStringLiteral("unfinished")},
            };
        },
        list,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("filter")}); },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("taskCount"), output.value(QStringLiteral("tasks")).toList().size()},
                {QStringLiteral("agentCount"), output.value(QStringLiteral("agents")).toList().size()},
            };
        },
    });
    tools.append({
        QStringLiteral("tasks_get"),
        QStringLiteral("Get Agent Task"),
        QStringLiteral(
            "One task assigned from this conversation: its assignment, result (summary, decisions, verification, "
            "acceptance), sub-tasks, any question it asked, and recent events. Read-only."
        ),
        readOnlyPermission, tasksMode,
        objectSchema({{QStringLiteral("taskId"), stringSchema(1, 64, QStringLiteral("A task id from tasks_list."))}}, {QStringLiteral("taskId")}),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("taskId")});
            return QVariantMap{{QStringLiteral("taskId"), stringField(map, QStringLiteral("taskId"), 1, 64, true)}};
        },
        get,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("taskId")}); },
        taskSummaryOutput,
    });
    tools.append({
        QStringLiteral("tasks_steer"),
        QStringLiteral("Steer Agent Task"),
        QStringLiteral(
            "Change a task assigned from this conversation, when the person asks. pause and resume reach its sub-tasks; "
            "cancel ends it and its sub-tasks; answer replies to a question the task asked (message); accept or "
            "request_changes (message: what to change) settles a result waiting for review. message is \"\" when not "
            "needed. Approval, budget and pricing holds are the person's, not yours."
        ),
        safeLocalMutationPermission, tasksMode,
        objectSchema(
            {
                {QStringLiteral("taskId"), stringSchema(1, 64, QStringLiteral("A task id from tasks_list."))},
                {QStringLiteral("action"), enumSchema(steerActions())},
                {QStringLiteral("message"), stringSchema(0, 4000, QStringLiteral("The answer, feedback, note or reason; else \"\"."))},
            },
            {QStringLiteral("taskId"), QStringLiteral("action"), QStringLiteral("message")}
        ),
        parseSteer,
        steer,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("taskId"), QStringLiteral("action")}); },
        [](const QVariantMap &output) {
            QVariantMap summary = taskSummaryOutput(output);
            summary.insert(QStringLiteral("action"), output.value(QStringLiteral("action")));
            return summary;
        },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("tasks_assign"), AITools::Traits{.family = QStringLiteral("tasks"), .useWhen = QStringLiteral("Hand a bounded piece of work to another Agent."), .avoidWhen = QStringLiteral("Work you can finish in this reply."), .sideEffects = QStringLiteral("records"), .latency = QStringLiteral("fast"), .idempotent = false, .provenance = QStringLiteral("orchestration")}},
        {QStringLiteral("tasks_list"), AITools::Traits{.family = QStringLiteral("tasks"), .useWhen = QStringLiteral("See the tasks this conversation assigned."), .provenance = QStringLiteral("orchestration")}},
        {QStringLiteral("tasks_get"), AITools::Traits{.family = QStringLiteral("tasks"), .useWhen = QStringLiteral("Read one task: status, result and evidence."), .provenance = QStringLiteral("orchestration")}},
        {QStringLiteral("tasks_steer"), AITools::Traits{.family = QStringLiteral("tasks"), .useWhen = QStringLiteral("Pause, resume, cancel or redirect a task."), .sideEffects = QStringLiteral("records"), .idempotent = false, .provenance = QStringLiteral("orchestration")}},
    });
    return tools;
}
} // namespace

namespace TaskTools
{
void registerTaskTools()
{
    AITools::registerToolFamily(taskTools);
}
}
