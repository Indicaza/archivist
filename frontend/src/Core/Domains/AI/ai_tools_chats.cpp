// chats_overview and chats_organize: a conversation organizing itself.
//
// The overview reads names and ids (never paths or file contents), so an
// assistant can answer "which project is this in?" or find the right
// Library. Organizing only proposes: it records a ChatActions row and the
// person applies or dismisses it on the card under the reply. Linking a
// Library is the one action that widens what later turns may read, so it is
// never done by the model alone. Neither tool needs an Agent permission:
// one reads metadata the person already sees in the sidebar, the other
// changes nothing.
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Chats/chat_actions.h"
#include "Core/core_error.h"

using namespace AITools::Input;
using AITools::Context;

namespace
{
const QStringList &organizeKeys()
{
    static const QStringList keys{QStringLiteral("action"), QStringLiteral("name"), QStringLiteral("projectId"),
                                  QStringLiteral("libraryId"), QStringLiteral("title"), QStringLiteral("moveChat")};
    return keys;
}

QVariantMap overview(const QVariantMap &input, Context &context)
{
    if (!context.database || context.chatId.isEmpty()) {
        throw AITools::ToolError(QStringLiteral("execution_failed"), QStringLiteral("Only a conversation can read its own overview."));
    }
    try {
        return ChatActions::overview(*context.database, context.chatId, input.value(QStringLiteral("query")).toString());
    } catch (const CoreError &error) {
        throw AITools::ToolError(QStringLiteral("execution_failed"), error.message());
    }
}

QVariantMap organize(const QVariantMap &input, Context &context)
{
    if (!context.database || context.chatId.isEmpty()) {
        throw AITools::ToolError(QStringLiteral("execution_failed"), QStringLiteral("Only a conversation can organize itself."));
    }
    QVariantMap details;
    for (const QString &key : organizeKeys()) {
        const QVariant value = input.value(key);
        if (key != QStringLiteral("action") && ((value.typeId() == QMetaType::Bool && value.toBool()) || !value.toString().isEmpty())) {
            details.insert(key, value);
        }
    }
    QVariantMap action;
    try {
        action = ChatActions::propose(*context.database, context.chatId, context.runId, input.value(QStringLiteral("action")).toString(), details);
    } catch (const CoreError &error) {
        throw AITools::ToolError(QStringLiteral("invalid_target"), error.message());
    }
    if (context.emitEvent) {
        context.emitEvent(QStringLiteral("chat.action.proposed"), {
            {QStringLiteral("actionId"), action.value(QStringLiteral("id"))},
            {QStringLiteral("action"), action.value(QStringLiteral("action"))},
            {QStringLiteral("summary"), action.value(QStringLiteral("summary"))},
        });
    }
    return {
        {QStringLiteral("status"), QStringLiteral("proposed")},
        {QStringLiteral("actionId"), action.value(QStringLiteral("id"))},
        {QStringLiteral("summary"), action.value(QStringLiteral("summary"))},
        {QStringLiteral("applied"), false},
        {QStringLiteral("note"), QStringLiteral("Nothing has changed yet. The person applies or dismisses it on the card under your reply; say it is proposed, not done.")},
    };
}
} // namespace

namespace AITools
{
QList<Definition> chatTools()
{
    QList<Definition> tools;
    tools.append({
        QStringLiteral("chats_overview"),
        QStringLiteral("Chats and Projects"),
        QStringLiteral(
            "Where this conversation sits and what it could be organized into: its project and Library, every active "
            "project (id, name, its Libraries, how many chats), every active Library (id, name) and, when query is not "
            "empty, other conversations whose title contains it. Names and ids only; it reads no files. Call it before "
            "chats_organize, and to answer which project or Library a chat uses."
        ),
        readOnlyPermission, organizeMode,
        objectSchema({{QStringLiteral("query"), stringSchema(0, 120, QStringLiteral("Words from a conversation title to find, or \"\"."))}},
                     {QStringLiteral("query")}),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("query")});
            return QVariantMap{{QStringLiteral("query"), stringField(map, QStringLiteral("query"), 0, 120, true, QString())}};
        },
        overview,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("query")}); },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("projectCount"), output.value(QStringLiteral("projects")).toList().size()},
                {QStringLiteral("libraryCount"), output.value(QStringLiteral("libraries")).toList().size()},
                {QStringLiteral("chatCount"), output.value(QStringLiteral("chats")).toList().size()},
            };
        },
    });
    tools.append({
        QStringLiteral("chats_organize"),
        QStringLiteral("Organize This Chat"),
        QStringLiteral(
            "Proposes one organizing change for the person to apply: create_project (name; libraryId to include a "
            "Library; moveChat true to put this chat in it), move_chat (projectId, or \"\" to take it out of its project), "
            "link_library (libraryId: later replies may search it), unlink_library, or start_chat (a new related "
            "conversation; optional title, projectId, libraryId). Use ids from chats_overview. Nothing changes until the "
            "person applies the card under your reply, so describe it as proposed. It never grants an Agent permission."
        ),
        safeLocalMutationPermission, organizeMode,
        objectSchema(
            {
                {QStringLiteral("action"), enumSchema(ChatActions::kinds(), QStringLiteral("What to propose."))},
                {QStringLiteral("name"), stringSchema(0, 120, QStringLiteral("create_project: the project's name; else \"\"."))},
                {QStringLiteral("projectId"), stringSchema(0, 64, QStringLiteral("move_chat or start_chat: a project id from chats_overview, or \"\"."))},
                {QStringLiteral("libraryId"), stringSchema(0, 64, QStringLiteral("link_library, create_project or start_chat: a Library id, or \"\"."))},
                {QStringLiteral("title"), stringSchema(0, 120, QStringLiteral("start_chat: the new chat's title, or \"\"."))},
                {QStringLiteral("moveChat"), booleanSchema(QStringLiteral("create_project: also move this chat into the new project."))},
            },
            organizeKeys()
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, organizeKeys());
            const QString action = enumField(map, QStringLiteral("action"), ChatActions::kinds());
            const QVariantMap parsed{
                {QStringLiteral("action"), action},
                {QStringLiteral("name"), stringField(map, QStringLiteral("name"), 0, 120, true, QString())},
                {QStringLiteral("projectId"), stringField(map, QStringLiteral("projectId"), 0, 64, true, QString())},
                {QStringLiteral("libraryId"), stringField(map, QStringLiteral("libraryId"), 0, 64, true, QString())},
                {QStringLiteral("title"), stringField(map, QStringLiteral("title"), 0, 120, true, QString())},
                {QStringLiteral("moveChat"), map.contains(QStringLiteral("moveChat")) ? boolField(map, QStringLiteral("moveChat")) : false},
            };
            if (action == QLatin1String("create_project") && parsed.value(QStringLiteral("name")).toString().isEmpty()) {
                invalid(QStringLiteral("name"), QStringLiteral("create_project needs a name."));
            }
            if (action == QLatin1String("link_library") && parsed.value(QStringLiteral("libraryId")).toString().isEmpty()) {
                invalid(QStringLiteral("libraryId"), QStringLiteral("link_library needs a libraryId from chats_overview."));
            }
            return parsed;
        },
        organize,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("action"), QStringLiteral("projectId"), QStringLiteral("libraryId")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("status"), QStringLiteral("actionId")}); },
    });
    applyTraits(tools, {
        {QStringLiteral("chats_overview"), Traits{
            .family = QStringLiteral("chats"),
            .useWhen = QStringLiteral("The person asks which project or Library this chat uses, or wants to organize chats."),
            .avoidWhen = QStringLiteral("Questions about file contents: search the Library."),
            .example = QStringLiteral(R"({"query":""})"),
            .core = true,
            .lead = true,
        }},
        {QStringLiteral("chats_organize"), Traits{
            .family = QStringLiteral("chats"),
            .useWhen = QStringLiteral("The person asks to create a project, move this chat, use or drop a Library, or start a related chat."),
            .avoidWhen = QStringLiteral("Changing files: the edit tools. Arranging panels: workspace tools."),
            .example = QStringLiteral(R"({"action":"move_chat","name":"","projectId":"<id from chats_overview>","libraryId":"","title":"","moveChat":false})"),
            .sideEffects = QStringLiteral("proposal"),
            .concurrency = QStringLiteral("serial"),
            .idempotent = false,
            .core = true,
            .undo = QStringLiteral("Dismiss the card; once applied, move the chat back or change its Library from the sidebar."),
            .lead = true,
        }},
    });
    return tools;
}
} // namespace AITools
