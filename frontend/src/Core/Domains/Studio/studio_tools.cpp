#include "studio_tools.h"

#include "studio_document.h"
#include "studio_gateway.h"

#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const QStringList &readKinds()
{
    static const QStringList values{QStringLiteral("draft"), QStringLiteral("part"), QStringLiteral("yaml"), QStringLiteral("results"), QStringLiteral("drafts")};
    return values;
}

const QStringList &sessionActions()
{
    static const QStringList values{
        QStringLiteral("create"), QStringLiteral("open"), QStringLiteral("layout"), QStringLiteral("talk"),
        QStringLiteral("select"), QStringLiteral("save_version"),
    };
    return values;
}

const QStringList &layouts()
{
    static const QStringList values{QStringLiteral(""), QStringLiteral("workbench"), QStringLiteral("immersive")};
    return values;
}

const QStringList &kinds()
{
    static const QStringList values{QStringLiteral(""), QStringLiteral("swarm"), QStringLiteral("agent")};
    return values;
}

// A choice that may be left empty ("" is one of the values).
QString choiceField(const Map &map, const QString &key, const QStringList &values)
{
    const QString value = stringField(map, key, 0, 64, true, QString());
    if (!values.contains(value)) {
        invalid(key, QStringLiteral("Expected one of: \"\", %1.").arg(values.mid(1).join(QStringLiteral(", "))));
    }
    return value;
}

// The gateway's refusals become tool errors the model can act on.
Map call(const Map &request)
{
    const Map reply = Studio::Gateway::call(request);
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        Map details = reply;
        details.remove(QStringLiteral("ok"));
        details.remove(QStringLiteral("message"));
        details.remove(QStringLiteral("code"));
        throw ToolError(reply.value(QStringLiteral("code")).toString().isEmpty() ? QStringLiteral("STUDIO_REFUSED") : reply.value(QStringLiteral("code")).toString(),
                        reply.value(QStringLiteral("message")).toString().isEmpty() ? QStringLiteral("The Studio refused that.") : reply.value(QStringLiteral("message")).toString(),
                        details);
    }
    return reply;
}

// Commands arrive as JSON text: their fields differ per op, and the shared
// command layer validates each one and says what is wrong.
List commandsFrom(const QString &text)
{
    if (text.trimmed().isEmpty()) {
        return {};
    }
    QJsonParseError error;
    const QJsonDocument parsed = QJsonDocument::fromJson(text.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !parsed.isArray()) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("commands must be a JSON array of command objects, such as [{\"op\":\"agent.set\",\"id\":\"reviewer\",\"field\":\"role\",\"value\":\"Checks sources\"}]."));
    }
    const List commands = parsed.array().toVariantList();
    if (commands.size() > 60) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("At most 60 commands in one edit."));
    }
    for (const QVariant &command : commands) {
        const Map entry = command.toMap();
        const QString op = entry.value(QStringLiteral("op")).toString();
        if (op.isEmpty()) {
            throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("Every command needs an op."));
        }
        // Where cards sit and what the camera shows are the person's.
        if (op == QStringLiteral("layout.view") || op == QStringLiteral("document.replace")) {
            throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("%1 isn't available here. Change agents and relationships with their own commands.").arg(op));
        }
    }
    return commands;
}

QString commandHelp()
{
    QStringList lines;
    for (const QVariant &item : StudioCommands::catalog()) {
        const Map entry = item.toMap();
        const QString op = entry.value(QStringLiteral("op")).toString();
        if (op == QStringLiteral("layout.view") || op == QStringLiteral("document.replace")) {
            continue;
        }
        lines << QStringLiteral("%1 {%2}").arg(op, entry.value(QStringLiteral("fields")).toString());
    }
    return lines.join(QStringLiteral("; "));
}

Map readTool(const Map &input, Context &)
{
    const QString what = input.value(QStringLiteral("what")).toString();
    if (what == QStringLiteral("part")) {
        return call({{QStringLiteral("action"), QStringLiteral("read")}, {QStringLiteral("reference"), input.value(QStringLiteral("reference"))}});
    }
    if (what == QStringLiteral("results")) {
        return call({{QStringLiteral("action"), QStringLiteral("results")}, {QStringLiteral("runId"), input.value(QStringLiteral("reference"))}});
    }
    if (what == QStringLiteral("drafts")) {
        return call({{QStringLiteral("action"), QStringLiteral("state")}, {QStringLiteral("drafts"), true}});
    }
    return call({{QStringLiteral("action"), QStringLiteral("state")}, {QStringLiteral("includeYaml"), what == QStringLiteral("yaml")}});
}

Map sessionTool(const Map &input, Context &)
{
    const QString action = input.value(QStringLiteral("action")).toString();
    Map request{{QStringLiteral("action"), action}};
    if (action == QStringLiteral("create")) {
        request.insert(QStringLiteral("title"), input.value(QStringLiteral("title")));
        request.insert(QStringLiteral("kind"), input.value(QStringLiteral("kind")));
        request.insert(QStringLiteral("layout"), input.value(QStringLiteral("layout")));
        request.insert(QStringLiteral("commands"), commandsFrom(input.value(QStringLiteral("commands")).toString()));
    } else if (action == QStringLiteral("open")) {
        request.insert(QStringLiteral("title"), input.value(QStringLiteral("title")));
        request.insert(QStringLiteral("layout"), input.value(QStringLiteral("layout")));
    } else if (action == QStringLiteral("layout")) {
        request.insert(QStringLiteral("mode"), input.value(QStringLiteral("layout")));
    } else if (action == QStringLiteral("talk")) {
        request.insert(QStringLiteral("agent"), input.value(QStringLiteral("reference")));
    } else if (action == QStringLiteral("select")) {
        const QString reference = input.value(QStringLiteral("reference")).toString().trimmed();
        request.insert(QStringLiteral("references"), reference.isEmpty() ? QStringList() : reference.split(QRegularExpression(QStringLiteral("[,\\s]+")), Qt::SkipEmptyParts));
    } else if (action == QStringLiteral("save_version")) {
        request.insert(QStringLiteral("label"), input.value(QStringLiteral("title")));
    }
    return call(request);
}

Map editTool(const Map &input, Context &)
{
    const List commands = commandsFrom(input.value(QStringLiteral("commands")).toString());
    if (commands.isEmpty()) {
        throw ToolError(QStringLiteral("invalid_input"), QStringLiteral("Nothing to change."));
    }
    return call({
        {QStringLiteral("action"), QStringLiteral("edit")},
        {QStringLiteral("draftId"), input.value(QStringLiteral("draft_id"))},
        {QStringLiteral("expectedRevision"), input.value(QStringLiteral("expected_revision"))},
        {QStringLiteral("commands"), commands},
    });
}

Map testTool(const Map &input, Context &)
{
    Map request{
        {QStringLiteral("action"), QStringLiteral("test")},
        {QStringLiteral("objective"), input.value(QStringLiteral("objective"))},
        {QStringLiteral("repeats"), input.value(QStringLiteral("repeats"))},
    };
    const QString target = input.value(QStringLiteral("compare_target")).toString().trimmed();
    const QStringList names = input.value(QStringLiteral("compare_variants")).toStringList();
    if (!target.isEmpty()) {
        request.insert(QStringLiteral("compare"), Map{{QStringLiteral("target"), target}, {QStringLiteral("names"), names}});
    }
    return call(request);
}

Map outputSummary(const Map &output)
{
    return pick(output, {QStringLiteral("revision"), QStringLiteral("summary"), QStringLiteral("draftId"), QStringLiteral("runIds"), QStringLiteral("executable")});
}

QList<AITools::Definition> studioTools()
{
    QList<AITools::Definition> tools;

    tools.append({
        QStringLiteral("studio_read"),
        QStringLiteral("Studio Read"),
        QStringLiteral("Read the Agent and Swarm Studio. draft: the open draft (title, revision, agents, relationships, problems, whether it can run, what the person has selected). part: the full text of one thing, named by reference: @agent, @agent.personality, @agent.role, @agent.summary, @agent.tools, @from->to:kind, or @swarm. yaml: the draft as YAML. results: test runs and their outcomes (reference: a run id, or \"\" for the recent ones). drafts: the saved drafts. Agents' private conversations are never readable here; ask the person what was said if it matters."),
        AITools::readOnlyPermission, AITools::studioMode,
        objectSchema(
            {
                {QStringLiteral("what"), enumSchema(readKinds())},
                {QStringLiteral("reference"), stringSchema(0, 200, QStringLiteral("part and results only, else \"\"."))},
            },
            {QStringLiteral("what"), QStringLiteral("reference")}
        ),
        [](const QVariant &input) {
            const Map map = strictObject(input, {QStringLiteral("what"), QStringLiteral("reference")});
            return Map{
                {QStringLiteral("what"), enumField(map, QStringLiteral("what"), readKinds())},
                {QStringLiteral("reference"), stringField(map, QStringLiteral("reference"), 0, 200, true, QString())},
            };
        },
        readTool,
        [](const Map &input) { return input; },
        outputSummary,
    });

    tools.append({
        QStringLiteral("studio_session"),
        QStringLiteral("Studio Session"),
        QStringLiteral("Open and steer the Studio. create: start a new draft and open the Studio on it (title; kind swarm or agent; commands: the first edit as a JSON array, so a described team arrives built; layout workbench or immersive). open: open a saved draft by title (\"\" for the most recent). layout: switch between workbench and immersive. talk: put the person in a private conversation with one agent (reference @agent), or back with you (reference \"\"); you do not take part in it and cannot read it. select: select things on the canvas (reference: one or more, space separated). save_version: keep the draft as a version (title: an optional label)."),
        AITools::safeLocalMutationPermission, AITools::studioMode,
        objectSchema(
            {
                {QStringLiteral("action"), enumSchema(sessionActions())},
                {QStringLiteral("title"), stringSchema(0, 120, QStringLiteral("create, open, save_version; else \"\"."))},
                {QStringLiteral("kind"), enumSchema(kinds(), QStringLiteral("create only, else \"\"."))},
                {QStringLiteral("layout"), enumSchema(layouts(), QStringLiteral("create, open, layout; else \"\"."))},
                {QStringLiteral("reference"), stringSchema(0, 400, QStringLiteral("talk and select; else \"\"."))},
                {QStringLiteral("commands"), stringSchema(0, 60000, QStringLiteral("create only: a JSON array of commands (see studio_edit), else \"\"."))},
            },
            {QStringLiteral("action"), QStringLiteral("title"), QStringLiteral("kind"), QStringLiteral("layout"), QStringLiteral("reference"), QStringLiteral("commands")}
        ),
        [](const QVariant &input) {
            const Map map = strictObject(input, {QStringLiteral("action"), QStringLiteral("title"), QStringLiteral("kind"), QStringLiteral("layout"), QStringLiteral("reference"), QStringLiteral("commands")});
            return Map{
                {QStringLiteral("action"), enumField(map, QStringLiteral("action"), sessionActions())},
                {QStringLiteral("title"), stringField(map, QStringLiteral("title"), 0, 120, true, QString())},
                {QStringLiteral("kind"), choiceField(map, QStringLiteral("kind"), kinds())},
                {QStringLiteral("layout"), choiceField(map, QStringLiteral("layout"), layouts())},
                {QStringLiteral("reference"), stringField(map, QStringLiteral("reference"), 0, 400, true, QString())},
                {QStringLiteral("commands"), stringField(map, QStringLiteral("commands"), 0, 60000, false, QString())},
            };
        },
        sessionTool,
        [](const Map &input) { return pick(input, {QStringLiteral("action"), QStringLiteral("title"), QStringLiteral("kind"), QStringLiteral("layout"), QStringLiteral("reference")}); },
        outputSummary,
    });

    tools.append({
        QStringLiteral("studio_edit"),
        QStringLiteral("Studio Edit"),
        QStringLiteral("Change the open draft. commands is a JSON array applied in order as one undoable step; if any command is refused, nothing changes and the refusal says which and why. draft_id and expected_revision are the draft id and revision you last read: when the person has opened another draft, or the draft has changed since, the edit is refused with STALE_DRAFT; read the draft again and repeat it. Commands: %1. Text fields take the whole new text. permissions and libraries are lists. The canvas lays the team out by itself as an org chart, whoever gives work on top and who gets it underneath, so never place agents; make the chart tell the story instead: one agent starts (coordinator), every other agent gets work from someone (delegates) or checks someone (reviews), and each has a short role. To offer an alternative of a personality, role or summary without replacing it, variant.save it under a name; variant.use switches. A provider's key or any credential is never part of a definition. Unsupported shapes are refused or kept as a sketch that doesn't run; say so plainly rather than describing them as working.").arg(commandHelp()),
        AITools::safeLocalMutationPermission, AITools::studioMode,
        objectSchema(
            {
                {QStringLiteral("draft_id"), stringSchema(1, 64, QStringLiteral("The draftId you read."))},
                {QStringLiteral("expected_revision"), integerSchema(0, 100000000)},
                {QStringLiteral("commands"), stringSchema(2, 60000, QStringLiteral("A JSON array of command objects."))},
            },
            {QStringLiteral("draft_id"), QStringLiteral("expected_revision"), QStringLiteral("commands")}
        ),
        [](const QVariant &input) {
            const Map map = strictObject(input, {QStringLiteral("draft_id"), QStringLiteral("expected_revision"), QStringLiteral("commands")});
            return Map{
                {QStringLiteral("draft_id"), stringField(map, QStringLiteral("draft_id"), 1, 64, true)},
                {QStringLiteral("expected_revision"), intField(map, QStringLiteral("expected_revision"), 0, 100000000)},
                {QStringLiteral("commands"), stringField(map, QStringLiteral("commands"), 2, 60000, false, QString())},
            };
        },
        editTool,
        [](const Map &input) { return Map{{QStringLiteral("draft_id"), input.value(QStringLiteral("draft_id"))}, {QStringLiteral("expected_revision"), input.value(QStringLiteral("expected_revision"))}, {QStringLiteral("size"), input.value(QStringLiteral("commands")).toString().size()}}; },
        outputSummary,
    });

    tools.append({
        QStringLiteral("studio_test"),
        QStringLiteral("Studio Test"),
        QStringLiteral("Run the open draft on an objective, in a disposable profile that touches none of the person's conversations, memories or Libraries. repeats runs it more than once (1 to 3). To compare variants, give compare_target (such as @reviewer.personality) and two or more compare_variants names: the same objective runs once per variant and the draft itself doesn't change. Returns run ids; read outcomes later with studio_read results. A draft on a paid provider is refused (PAID_NOT_AUTHORIZED) until the person allows spending with a limit in the Studio's Test tab; you cannot allow it, so tell them where to do it. A draft that can't run is refused with the reason."),
        AITools::safeLocalMutationPermission, AITools::studioMode,
        objectSchema(
            {
                {QStringLiteral("objective"), stringSchema(1, 4000)},
                {QStringLiteral("repeats"), integerSchema(1, 3)},
                {QStringLiteral("compare_target"), stringSchema(0, 200, QStringLiteral("\"\" to run the draft as it is."))},
                {QStringLiteral("compare_variants"), Map{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), stringSchema(1, 80)}, {QStringLiteral("maxItems"), 4}}},
            },
            {QStringLiteral("objective"), QStringLiteral("repeats"), QStringLiteral("compare_target"), QStringLiteral("compare_variants")}
        ),
        [](const QVariant &input) {
            const Map map = strictObject(input, {QStringLiteral("objective"), QStringLiteral("repeats"), QStringLiteral("compare_target"), QStringLiteral("compare_variants")});
            QStringList names;
            for (const QVariant &name : map.value(QStringLiteral("compare_variants")).toList()) {
                const QString text = name.toString().trimmed();
                if (!text.isEmpty() && text.size() <= 80 && names.size() < 4 && !names.contains(text)) {
                    names.append(text);
                }
            }
            return Map{
                {QStringLiteral("objective"), stringField(map, QStringLiteral("objective"), 1, 4000, true, QString())},
                {QStringLiteral("repeats"), intField(map, QStringLiteral("repeats"), 1, 3)},
                {QStringLiteral("compare_target"), stringField(map, QStringLiteral("compare_target"), 0, 200, true, QString())},
                {QStringLiteral("compare_variants"), names},
            };
        },
        testTool,
        [](const Map &input) { return pick(input, {QStringLiteral("repeats"), QStringLiteral("compare_target"), QStringLiteral("compare_variants")}); },
        outputSummary,
    });

    AITools::applyTraits(tools, {
        {QStringLiteral("studio_read"), AITools::Traits{.family = QStringLiteral("studio"), .useWhen = QStringLiteral("Read the open Studio draft."), .provenance = QStringLiteral("studio")}},
        {QStringLiteral("studio_session"), AITools::Traits{.family = QStringLiteral("studio"), .useWhen = QStringLiteral("Open, create or close a Studio draft."), .sideEffects = QStringLiteral("records"), .idempotent = false, .provenance = QStringLiteral("studio")}},
        {QStringLiteral("studio_edit"), AITools::Traits{.family = QStringLiteral("studio"), .useWhen = QStringLiteral("Change the open Studio draft."), .sideEffects = QStringLiteral("records"), .idempotent = false, .undo = QStringLiteral("Undo in the Studio"), .provenance = QStringLiteral("studio")}},
        {QStringLiteral("studio_test"), AITools::Traits{.family = QStringLiteral("studio"), .useWhen = QStringLiteral("Run the draft swarm's tests with scripted models."), .sideEffects = QStringLiteral("records"), .latency = QStringLiteral("slow"), .idempotent = false, .provenance = QStringLiteral("studio")}},
    });
    return tools;
}
} // namespace

namespace StudioTools
{
void registerStudioTools()
{
    AITools::registerToolFamily(studioTools);
    AITools::setStudioHooks({
        []() { return Studio::Gateway::installed(); },
        [](const QString &message) { return asksForStudio(message); },
        [](const QString &chatId) { return snapshot(chatId); },
    });
}

bool asksForStudio(const QString &message)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\b(?:agent|swarm)\\s+studio\\b|\\bswarms?\\b|"
                       "\\b(?:create|make|build|design|draft|set\\s+up|assemble|define|put\\s+together|need|want)\\b[^.?!\\n]{0,80}"
                       "\\b(?:teams?|departments?|crews?|squads?|harness(?:es)?|(?:group|set|pair|couple|bunch|number)\\s+of\\s+agents|"
                       "(?:two|three|four|five|six|seven|eight|several|multiple|some|\\d+)\\s+(?:\\w+\\s+){0,2}agents)\\b"),
        QRegularExpression::CaseInsensitiveOption
    );
    return pattern.match(message).hasMatch();
}

QString snapshot(const QString &chatId)
{
    if (!Studio::Gateway::installed()) {
        return {};
    }
    const Map state = Studio::Gateway::call({{QStringLiteral("action"), QStringLiteral("state")}});
    if (!state.value(QStringLiteral("ok")).toBool() || !state.value(QStringLiteral("open")).toBool()) {
        return {};
    }
    // A draft stays open after the person leaves the Studio, and other
    // conversations carry on meanwhile: only the one in the Studio sees it.
    if (chatId.isEmpty() || state.value(QStringLiteral("chatId")).toString() != chatId) {
        return {};
    }
    Map shown = state;
    shown.remove(QStringLiteral("chatId"));
    shown.remove(QStringLiteral("ok"));
    const QString text = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(shown)).toJson(QJsonDocument::Compact));
    return text.size() <= 6000 ? text : text.left(6000) + QStringLiteral("…");
}
}
