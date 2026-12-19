#include "agent_draft_tool.h"

#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/core_error.h"

#include <QJsonDocument>
#include <QJsonObject>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace
{
const QStringList &textKeys()
{
    static const QStringList keys{
        QStringLiteral("name"),
        QStringLiteral("description"),
        QStringLiteral("jobTitle"),
        QStringLiteral("mission"),
        QStringLiteral("personality"),
        QStringLiteral("voice"),
        QStringLiteral("doctrine"),
        QStringLiteral("responseStyle"),
        QStringLiteral("systemInstructions"),
    };
    return keys;
}

const QStringList &listKeys()
{
    static const QStringList keys{
        QStringLiteral("expertise"),
        QStringLiteral("responsibilities"),
        QStringLiteral("successCriteria"),
        QStringLiteral("limitations"),
        QStringLiteral("permissions"),
    };
    return keys;
}

const QStringList &verbosities()
{
    static const QStringList values{QStringLiteral("concise"), QStringLiteral("balanced"), QStringLiteral("detailed")};
    return values;
}

QStringList allKeys()
{
    return textKeys() + listKeys() + QStringList{QStringLiteral("verbosity")};
}

int maximumLength(const QString &key)
{
    if (key == QLatin1String("name")) {
        return 120;
    }
    if (key == QLatin1String("jobTitle")) {
        return 200;
    }
    return key == QLatin1String("systemInstructions") || key == QLatin1String("doctrine") ? 8000 : 2000;
}

QStringList strings(const QVariantMap &map, const QString &key, const QStringList &allowed = {})
{
    const QVariant value = map.value(key);
    if (value.typeId() != QMetaType::QVariantList && value.typeId() != QMetaType::QStringList) {
        invalid(key, QStringLiteral("Expected array."));
    }
    const QVariantList items = value.toList();
    if (items.size() > 20) {
        invalid(key, QStringLiteral("At most 20 items."));
    }
    QStringList list;
    for (int index = 0; index < items.size(); ++index) {
        const QString path = QStringLiteral("%1[%2]").arg(key).arg(index);
        if (items.at(index).typeId() != QMetaType::QString) {
            invalid(path, QStringLiteral("Expected string."));
        }
        const QString text = items.at(index).toString().trimmed();
        if (text.isEmpty() || text.size() > 500) {
            invalid(path, QStringLiteral("Expected 1 to 500 characters."));
        }
        if (!allowed.isEmpty() && !allowed.contains(text)) {
            invalid(path, QStringLiteral("Unknown permission \"%1\".").arg(text));
        }
        if (!list.contains(text)) {
            list.append(text);
        }
    }
    return list;
}

QVariantMap parse(const QVariant &input)
{
    const QVariantMap map = strictObject(input, allKeys());
    QVariantMap parsed;
    for (const QString &key : textKeys()) {
        parsed.insert(key, stringField(map, key, key == QLatin1String("name") ? 1 : 0, maximumLength(key), true, key == QLatin1String("name") ? std::nullopt : std::optional<QString>(QString())));
    }
    for (const QString &key : listKeys()) {
        parsed.insert(key, key == QLatin1String("permissions") ? strings(map, key, AgentPolicy::permissionIds()) : strings(map, key));
    }
    parsed.insert(
        QStringLiteral("verbosity"),
        map.contains(QStringLiteral("verbosity")) ? enumField(map, QStringLiteral("verbosity"), verbosities()) : QStringLiteral("balanced")
    );
    return parsed;
}

// The proposal as AgentRepository::createAgent's input: empty fields left
// out, so the editor shows them empty rather than blank strings.
QVariantMap createInput(const QVariantMap &input)
{
    const auto text = [&](const QString &key) { return input.value(key).toString(); };
    const auto put = [](QVariantMap &target, const QString &key, const QVariant &value) {
        const bool empty = value.typeId() == QMetaType::QString ? value.toString().isEmpty() : value.toList().isEmpty();
        if (!empty) {
            target.insert(key, value);
        }
    };

    QVariantMap agent{{QStringLiteral("name"), text(QStringLiteral("name"))}};
    put(agent, QStringLiteral("description"), text(QStringLiteral("description")));
    put(agent, QStringLiteral("doctrine"), text(QStringLiteral("doctrine")));
    put(agent, QStringLiteral("systemInstructions"), text(QStringLiteral("systemInstructions")));

    QVariantMap identity;
    put(identity, QStringLiteral("personality"), text(QStringLiteral("personality")));
    put(identity, QStringLiteral("voice"), text(QStringLiteral("voice")));
    if (!identity.isEmpty()) {
        agent.insert(QStringLiteral("identity"), identity);
    }

    QVariantMap profession;
    put(profession, QStringLiteral("jobTitle"), text(QStringLiteral("jobTitle")));
    put(profession, QStringLiteral("mission"), text(QStringLiteral("mission")));
    for (const QString &key : {QStringLiteral("expertise"), QStringLiteral("responsibilities"), QStringLiteral("successCriteria"), QStringLiteral("limitations")}) {
        put(profession, key, input.value(key));
    }
    if (!profession.isEmpty()) {
        agent.insert(QStringLiteral("profession"), profession);
    }

    QVariantMap output;
    put(output, QStringLiteral("responseStyle"), text(QStringLiteral("responseStyle")));
    if (text(QStringLiteral("verbosity")) != QLatin1String("balanced")) {
        output.insert(QStringLiteral("verbosity"), text(QStringLiteral("verbosity")));
    }
    if (!output.isEmpty()) {
        agent.insert(QStringLiteral("outputContract"), output);
    }

    // Only the permissions; the person sets budget and limits in the editor.
    const QStringList permissions = input.value(QStringLiteral("permissions")).toStringList();
    if (!permissions.isEmpty()) {
        agent.insert(QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), permissions}});
    }
    return agent;
}

QVariantMap draft(const QVariantMap &input, Context &context)
{
    if (!context.database) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("Drafting an Agent needs the database."));
    }

    QVariantMap proposal;
    try {
        proposal = AgentRepository::draftAgent(*context.database, createInput(input));
    } catch (const CoreError &error) {
        // The model can fix its proposal and try again.
        throw ToolError(QStringLiteral("execution_failed"), error.message());
    }

    return {
        {QStringLiteral("draft"), proposal},
        {QStringLiteral("link"), AgentDraftTool::linkPrefix + context.executionId},
        {QStringLiteral("saved"), false},
        {QStringLiteral("note"),
         QStringLiteral("Nothing was created. Summarise the Agent in a few lines and offer the link as a Markdown link, "
                        "for example [Review in the Agent editor](%1). The person edits it there and creates it, or "
                        "closes it.")
             .arg(AgentDraftTool::linkPrefix + context.executionId)},
    };
}

QVariantMap textSchema(const QString &key, const QString &description)
{
    return stringSchema(key == QLatin1String("name") ? 1 : 0, maximumLength(key), description);
}

QVariantMap listSchema(const QString &description, const QStringList &values = {})
{
    return {
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), values.isEmpty() ? stringSchema(1, 500) : enumSchema(values)},
        {QStringLiteral("maxItems"), 20},
        {QStringLiteral("description"), description},
    };
}

QList<AITools::Definition> draftTools()
{
    QStringList permissionHelp;
    for (const QVariant &entry : AgentPolicy::permissionCatalog()) {
        const QVariantMap permission = entry.toMap();
        permissionHelp.append(permission.value(QStringLiteral("id")).toString() + QStringLiteral(": ")
                              + permission.value(QStringLiteral("summary")).toString());
    }

    return {{
        AgentDraftTool::toolId,
        QStringLiteral("Draft Agent"),
        QStringLiteral(
            "Propose a new Agent when the person asks to create, design or set up one. Nothing is saved: the result has a "
            "link that opens the Agent editor filled in, where the person reviews, changes and creates it. Write the "
            "profile from what they asked for: a short name, a one-line description, a job title, the mission, "
            "personality and voice, a working doctrine, expertise, responsibilities, success criteria and limitations (one "
            "idea per item), and how it answers. Use \"\" or [] for anything they gave no basis for; don't invent "
            "credentials or private details. permissions: what it may do on a task, only as much as the role needs ("
            "%1). After the call, summarise it briefly and offer the link."
        )
            .arg(permissionHelp.join(QStringLiteral("; "))),
        AITools::readOnlyPermission,
        AITools::agentsMode,
        objectSchema(
            {
                {QStringLiteral("name"), textSchema(QStringLiteral("name"), QStringLiteral("Short name, like \"Security Reviewer\"."))},
                {QStringLiteral("description"), textSchema(QStringLiteral("description"), QStringLiteral("One line: what it's for."))},
                {QStringLiteral("jobTitle"), textSchema(QStringLiteral("jobTitle"), QString())},
                {QStringLiteral("mission"), textSchema(QStringLiteral("mission"), QString())},
                {QStringLiteral("personality"), textSchema(QStringLiteral("personality"), QString())},
                {QStringLiteral("voice"), textSchema(QStringLiteral("voice"), QString())},
                {QStringLiteral("doctrine"), textSchema(QStringLiteral("doctrine"), QStringLiteral("Principles it works by."))},
                {QStringLiteral("responseStyle"), textSchema(QStringLiteral("responseStyle"), QString())},
                {QStringLiteral("systemInstructions"), textSchema(QStringLiteral("systemInstructions"), QStringLiteral("Explicit rules, if any."))},
                {QStringLiteral("expertise"), listSchema(QString())},
                {QStringLiteral("responsibilities"), listSchema(QString())},
                {QStringLiteral("successCriteria"), listSchema(QString())},
                {QStringLiteral("limitations"), listSchema(QStringLiteral("What it must not do or claim."))},
                {QStringLiteral("permissions"), listSchema(QStringLiteral("Permission ids."), AgentPolicy::permissionIds())},
                {QStringLiteral("verbosity"), enumSchema(verbosities())},
            },
            allKeys()
        ),
        parse,
        draft,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("name"), QStringLiteral("jobTitle"), QStringLiteral("permissions")}); },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("name"), output.value(QStringLiteral("draft")).toMap().value(QStringLiteral("name"))},
                {QStringLiteral("link"), output.value(QStringLiteral("link"))},
                {QStringLiteral("saved"), false},
            };
        },
    }};
}
} // namespace

namespace AgentDraftTool
{
void registerAgentDraftTool()
{
    AITools::registerToolFamily(draftTools);
}

std::optional<QVariantMap> draftFromExecution(CoreDatabase &database, const QString &executionId)
{
    const auto row = database
                         .prepare(QStringLiteral("SELECT output_json FROM ai_tool_executions WHERE id = ? AND tool_id = ? "
                                                 "AND status = 'completed'"))
                         .bind(1, executionId)
                         .bind(2, toolId)
                         .one();
    if (!row) {
        return std::nullopt;
    }
    const QVariantMap output =
        QJsonDocument::fromJson(row->value(QStringLiteral("output_json")).toString().toUtf8()).object().toVariantMap();
    const QVariantMap proposal = output.value(QStringLiteral("draft")).toMap();
    if (proposal.isEmpty()) {
        return std::nullopt;
    }
    return proposal;
}
}
