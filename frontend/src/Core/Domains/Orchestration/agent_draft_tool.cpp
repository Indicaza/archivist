#include "agent_draft_tool.h"

#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Agents/agent_commands.h"
#include "Core/Domains/Agents/agent_draft_gateway.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_schemas.h"
#include "Core/Domains/Agents/personality_extensions.h"
#include "Core/core_error.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const QStringList &draftKeys()
{
    static const QStringList keys{
        QStringLiteral("name"),
        QStringLiteral("role"),
        QStringLiteral("personality"),
        QStringLiteral("instructions"),
        QStringLiteral("tuning"),
        QStringLiteral("permissions"),
    };
    return keys;
}

QVariantMap nullableNumber(const QString &description)
{
    return {
        {QStringLiteral("type"), QVariantList{QStringLiteral("number"), QStringLiteral("null")}},
        {QStringLiteral("minimum"), 0},
        {QStringLiteral("maximum"), 1},
        {QStringLiteral("description"), description},
    };
}

// tuning {extension: {dimension: 0..1 | null}} from the extension registry,
// so a new framework appears here without touching this tool.
QVariantMap tuningSchema()
{
    Map properties;
    QStringList extensionIds;
    for (const QVariant &item : PersonalityExtensions::catalog()) {
        const Map extension = item.toMap();
        Map dimensions;
        QStringList ids;
        for (const QVariant &entry : extension.value(QStringLiteral("dimensions")).toList()) {
            const Map dimension = entry.toMap();
            const QString id = dimension.value(QStringLiteral("id")).toString();
            ids.append(id);
            dimensions.insert(id, nullableNumber(QStringLiteral("%1: 0 %2, 1 %3; null leaves it neutral.")
                                                      .arg(dimension.value(QStringLiteral("title")).toString(),
                                                           dimension.value(QStringLiteral("lowLabel")).toString(),
                                                           dimension.value(QStringLiteral("highLabel")).toString())));
        }
        Map schema = objectSchema(dimensions, ids);
        schema.insert(QStringLiteral("type"), QVariantList{QStringLiteral("object"), QStringLiteral("null")});
        schema.insert(QStringLiteral("description"), extension.value(QStringLiteral("summary")));
        const QString id = extension.value(QStringLiteral("id")).toString();
        properties.insert(id, schema);
        extensionIds.append(id);
    }
    Map schema = objectSchema(properties, extensionIds);
    schema.insert(QStringLiteral("description"),
                  QStringLiteral("Optional fine tuning of the personality, only when the person asked for it or the character clearly calls for it. null for none."));
    schema.insert(QStringLiteral("type"), QVariantList{QStringLiteral("object"), QStringLiteral("null")});
    return schema;
}

QStringList permissionList(const Map &map)
{
    const QVariant value = map.value(QStringLiteral("permissions"));
    if (value.typeId() != QMetaType::QVariantList && value.typeId() != QMetaType::QStringList) {
        invalid(QStringLiteral("permissions"), QStringLiteral("Expected array."));
    }
    QStringList list;
    const List items = value.toList();
    for (int index = 0; index < items.size(); ++index) {
        const QString id = items.at(index).toString();
        if (!AgentPolicy::permissionIds().contains(id)) {
            invalid(QStringLiteral("permissions[%1]").arg(index), QStringLiteral("Unknown permission \"%1\".").arg(id));
        }
        if (!list.contains(id)) {
            list.append(id);
        }
    }
    return list;
}

// tuning as personality.extensions: an extension with any value set is
// enabled, the rest left out.
Map extensionsFrom(const QVariant &tuning)
{
    if (tuning.isNull() || !tuning.isValid()) {
        return {};
    }
    if (tuning.typeId() != QMetaType::QVariantMap) {
        invalid(QStringLiteral("tuning"), QStringLiteral("Expected an object or null."));
    }
    Map extensions;
    const Map given = tuning.toMap();
    for (auto entry = given.constBegin(); entry != given.constEnd(); ++entry) {
        const PersonalityExtension *extension = PersonalityExtensions::find(entry.key());
        if (!extension) {
            invalid(QStringLiteral("tuning.%1").arg(entry.key()), QStringLiteral("Unknown personality extension."));
        }
        if (entry.value().isNull()) {
            continue;
        }
        Map settings = extension->neutralSettings();
        Map traits = settings.value(QStringLiteral("traits")).toMap();
        bool any = false;
        const Map values = entry.value().toMap();
        for (auto value = values.constBegin(); value != values.constEnd(); ++value) {
            if (value.value().isNull()) {
                continue;
            }
            traits.insert(value.key(), value.value());
            any = true;
        }
        if (!any) {
            continue;
        }
        settings.insert(QStringLiteral("traits"), traits);
        settings.insert(QStringLiteral("enabled"), true);
        extensions.insert(entry.key(), settings);
    }
    QString error;
    const auto normalized = PersonalityExtensions::normalize(extensions, &error);
    if (!normalized) {
        invalid(QStringLiteral("tuning"), error);
    }
    return *normalized;
}

QVariantMap parseDraft(const QVariant &input)
{
    const Map map = strictObject(input, draftKeys());
    return {
        {QStringLiteral("name"), stringField(map, QStringLiteral("name"), 1, 120, true)},
        {QStringLiteral("role"), stringField(map, QStringLiteral("role"), 0, AgentSchemas::maximumRoleLength, true, QString())},
        {QStringLiteral("personality"), stringField(map, QStringLiteral("personality"), 0, 8000, true, QString())},
        {QStringLiteral("instructions"), stringField(map, QStringLiteral("instructions"), 0, 16000, true, QString())},
        {QStringLiteral("extensions"), extensionsFrom(map.value(QStringLiteral("tuning")))},
        {QStringLiteral("permissions"), permissionList(map)},
    };
}

// The proposal as a format 2 definition. Permissions are only a proposal:
// the person sees them in the editor and nothing is saved until they do.
QVariantMap createInput(const QVariantMap &input)
{
    Map agent{
        {QStringLiteral("name"), input.value(QStringLiteral("name"))},
        {QStringLiteral("role"), input.value(QStringLiteral("role"))},
        {QStringLiteral("personality"), Map{{QStringLiteral("text"), input.value(QStringLiteral("personality"))}, {QStringLiteral("extensions"), input.value(QStringLiteral("extensions"))}}},
        {QStringLiteral("instructions"), input.value(QStringLiteral("instructions"))},
    };
    const QStringList permissions = input.value(QStringLiteral("permissions")).toStringList();
    if (!permissions.isEmpty()) {
        agent.insert(QStringLiteral("policy"), Map{{QStringLiteral("permissions"), permissions}});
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

// ---- agents_edit -----------------------------------------------------------

Map call(const Map &request)
{
    const Map reply = AgentDrafts::Gateway::call(request);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        const QString code = reply.value(QStringLiteral("code")).toString();
        throw ToolError(code.isEmpty() ? QStringLiteral("execution_failed") : code,
                        reply.value(QStringLiteral("message")).toString().isEmpty() ? QStringLiteral("The Agent editor refused that.")
                                                                                    : reply.value(QStringLiteral("message")).toString());
    }
    return reply;
}

List commandsFrom(const QString &text)
{
    QJsonParseError error;
    const QJsonDocument parsed = QJsonDocument::fromJson(text.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !parsed.isArray()) {
        throw ToolError(QStringLiteral("invalid_input"),
                        QStringLiteral("commands must be a JSON array, such as [{\"op\":\"agent.set\",\"field\":\"role\",\"value\":\"Reviews pull requests\"}]."));
    }
    const List commands = parsed.array().toVariantList();
    if (commands.isEmpty() || commands.size() > 30) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("Send 1 to 30 commands in one edit."));
    }
    for (const QVariant &command : commands) {
        // What an Agent may do or spend is the person's to change, in the
        // editor; a conversation is never a way around that.
        if (AgentCommands::isSensitive(command.toMap())) {
            throw ToolError(QStringLiteral("permission_denied"),
                            QStringLiteral("Permissions, approvals, budgets and whole-definition replacements are set by the person in the editor, not from the conversation."));
        }
    }
    return commands;
}

QVariantMap parseEdit(const QVariant &input)
{
    const Map map = strictObject(input, {QStringLiteral("draft_id"), QStringLiteral("expected_revision"), QStringLiteral("commands")});
    return {
        {QStringLiteral("draft_id"), stringField(map, QStringLiteral("draft_id"), 1, 64, true)},
        {QStringLiteral("expected_revision"), intField(map, QStringLiteral("expected_revision"), 0, 1000000)},
        {QStringLiteral("commands"), stringField(map, QStringLiteral("commands"), 2, 60000)},
    };
}

QVariantMap edit(const QVariantMap &input, Context &context)
{
    const List commands = commandsFrom(input.value(QStringLiteral("commands")).toString());
    Map reply = call({
        {QStringLiteral("action"), QStringLiteral("edit")},
        {QStringLiteral("chatId"), context.chatId},
        {QStringLiteral("draftId"), input.value(QStringLiteral("draft_id"))},
        {QStringLiteral("expectedRevision"), input.value(QStringLiteral("expected_revision"))},
        {QStringLiteral("commands"), commands},
    });
    reply.insert(QStringLiteral("saved"), false);
    reply.insert(QStringLiteral("note"), QStringLiteral("The editor shows the change; nothing is saved until the person saves it."));
    return reply;
}

QString commandHelp()
{
    QStringList lines;
    for (const QVariant &item : AgentCommands::catalog()) {
        const Map entry = item.toMap();
        const QString op = entry.value(QStringLiteral("op")).toString();
        if (op == QStringLiteral("definition.replace")) {
            continue;
        }
        lines << QStringLiteral("%1 {%2}").arg(op, entry.value(QStringLiteral("fields")).toStringList().join(QStringLiteral(", ")));
    }
    return lines.join(QStringLiteral("; "));
}

QString extensionHelp()
{
    QStringList lines;
    for (const QVariant &item : PersonalityExtensions::catalog()) {
        const Map extension = item.toMap();
        QStringList dimensions;
        for (const QVariant &entry : extension.value(QStringLiteral("dimensions")).toList()) {
            dimensions << entry.toMap().value(QStringLiteral("id")).toString();
        }
        QStringList presets;
        for (const QVariant &entry : extension.value(QStringLiteral("presets")).toList()) {
            presets << entry.toMap().value(QStringLiteral("id")).toString();
        }
        lines << QStringLiteral("%1 (traits %2; presets %3)").arg(extension.value(QStringLiteral("id")).toString(), dimensions.join(QStringLiteral(", ")), presets.join(QStringLiteral(", ")));
    }
    return lines.join(QStringLiteral("; "));
}

QList<AITools::Definition> draftTools()
{
    QStringList permissionHelp;
    for (const QVariant &entry : AgentPolicy::permissionCatalog()) {
        const QVariantMap permission = entry.toMap();
        permissionHelp.append(permission.value(QStringLiteral("id")).toString() + QStringLiteral(": ")
                              + permission.value(QStringLiteral("summary")).toString());
    }

    QList<AITools::Definition> tools;
    tools.append({
        AgentDraftTool::toolId,
        QStringLiteral("Draft Agent"),
        QStringLiteral(
            "Propose a new Agent when the person asks to create, design or set up one. Nothing is saved: the result has a "
            "link that opens the Agent editor filled in, where the person reviews, changes and creates it. An Agent is a "
            "name, a role (one line: what it does), a personality (who it is: character, temperament, voice, background) "
            "and instructions (how it works: goals, procedure, rules, output format), in Markdown. Write only what they "
            "asked for or clearly implied; leave the rest \"\" and don't invent credentials or private details. tuning is "
            "optional. permissions: what it may do on a task, only as much as the role needs (%1). After the call, "
            "summarise it briefly and offer the link."
        )
            .arg(permissionHelp.join(QStringLiteral("; "))),
        AITools::readOnlyPermission,
        AITools::agentsMode,
        objectSchema(
            {
                {QStringLiteral("name"), stringSchema(1, 120, QStringLiteral("Short name, like \"Security Reviewer\"."))},
                {QStringLiteral("role"), stringSchema(0, AgentSchemas::maximumRoleLength, QStringLiteral("One line: what it does."))},
                {QStringLiteral("personality"), stringSchema(0, 8000, QStringLiteral("Who it is, in Markdown."))},
                {QStringLiteral("instructions"), stringSchema(0, 16000, QStringLiteral("How it works, in Markdown."))},
                {QStringLiteral("tuning"), tuningSchema()},
                {QStringLiteral("permissions"),
                 Map{{QStringLiteral("type"), QStringLiteral("array")},
                     {QStringLiteral("items"), enumSchema(AgentPolicy::permissionIds())},
                     {QStringLiteral("maxItems"), 20},
                     {QStringLiteral("description"), QStringLiteral("Permission ids.")}}},
            },
            draftKeys()
        ),
        parseDraft,
        draft,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("name"), QStringLiteral("role"), QStringLiteral("permissions")}); },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("name"), output.value(QStringLiteral("draft")).toMap().value(QStringLiteral("name"))},
                {QStringLiteral("link"), output.value(QStringLiteral("link"))},
                {QStringLiteral("saved"), false},
            };
        },
    });
    tools.append({
        AgentDraftTool::editToolId,
        QStringLiteral("Edit open Agent"),
        QStringLiteral(
            "Change the Agent open in the editor beside this conversation, with the same commands as its fields. Name the "
            "draft and the revision you read (from <agent-draft>); a stale revision is refused, so read the newest "
            "snapshot and try again. commands is a JSON array: %1. Extensions: %2. Permissions, approvals and budgets "
            "can't be changed here. Nothing is saved; the person saves."
        )
            .arg(commandHelp(), extensionHelp()),
        AITools::safeLocalMutationPermission,
        AITools::agentsMode,
        objectSchema(
            {
                {QStringLiteral("draft_id"), stringSchema(1, 64, QStringLiteral("The open draft's id."))},
                {QStringLiteral("expected_revision"), integerSchema(0, 1000000)},
                {QStringLiteral("commands"), stringSchema(2, 60000, QStringLiteral("A JSON array of commands."))},
            },
            {QStringLiteral("draft_id"), QStringLiteral("expected_revision"), QStringLiteral("commands")}
        ),
        parseEdit,
        edit,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("draft_id"), QStringLiteral("expected_revision")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("draftId"), QStringLiteral("revision"), QStringLiteral("summary"), QStringLiteral("saved")}); },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("agents_draft"), AITools::Traits{.family = QStringLiteral("agents"), .useWhen = QStringLiteral("The person asks for a new Agent: propose its definition."), .avoidWhen = QStringLiteral("Changing the draft already open: agents_edit."), .provenance = QStringLiteral("orchestration")}},
        {QStringLiteral("agents_edit"), AITools::Traits{.family = QStringLiteral("agents"), .useWhen = QStringLiteral("Change the Agent draft open in the editor beside this chat."), .avoidWhen = QStringLiteral("No draft is open: agents_draft."), .sideEffects = QStringLiteral("records"), .idempotent = false, .provenance = QStringLiteral("orchestration")}},
    });
    return tools;
}

// The open draft as the prompt sees it: ids, revision and the definition's
// behaviour (never its permissions as something to change).
QString snapshot(const QString &chatId)
{
    if (chatId.isEmpty() || !AgentDrafts::Gateway::installed()) {
        return {};
    }
    const Map reply = AgentDrafts::Gateway::call({{QStringLiteral("action"), QStringLiteral("snapshot")}, {QStringLiteral("chatId"), chatId}});
    return reply.value(QStringLiteral("ok")).toBool() ? reply.value(QStringLiteral("text")).toString() : QString();
}
} // namespace

namespace AgentDraftTool
{
void registerAgentDraftTool()
{
    AITools::registerToolFamily(draftTools);
    AITools::setAgentDraftHooks({[](const QString &chatId) { return snapshot(chatId); }});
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
    // A proposal from before format 2 is read through the same adapter as
    // an old export.
    return AgentPortable::canonical(proposal, false);
}
}
