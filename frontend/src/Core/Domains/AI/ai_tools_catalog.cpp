// The tool registry: every family's Definitions in one list sorted by id, and
// the provider-facing discovery rules (which tools an Availability offers).
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Agents/agent_policy.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace AITools
{
namespace
{
QList<ToolFamily> &registeredFamilies()
{
    static QList<ToolFamily> families;
    return families;
}

QList<Definition> build()
{
    QList<Definition> tools;
    tools.append(libraryReadTools());
    tools.append(libraryMutationTools());
    tools.append(workspaceTools());
    tools.append(helpTools());
    tools.append(chatTools());
    tools.append(discoveryTools());

    for (ToolFamily family : registeredFamilies()) {
        tools.append(family());
    }

    std::sort(tools.begin(), tools.end(), [](const Definition &first, const Definition &second) {
        return first.id < second.id;
    });
    return tools;
}

QList<Definition> &catalog()
{
    static QList<Definition> list = build();
    return list;
}
}

namespace
{
StudioHooks &installedStudioHooks()
{
    static StudioHooks hooks;
    return hooks;
}

AgentDraftHooks &installedAgentDraftHooks()
{
    static AgentDraftHooks hooks;
    return hooks;
}
}

// Set once at startup, before the AI runtime starts (like the families).
void setStudioHooks(StudioHooks hooks)
{
    installedStudioHooks() = std::move(hooks);
}

StudioHooks studioHooks()
{
    return installedStudioHooks();
}

namespace
{
SkillHooks &installedSkillHooks()
{
    static SkillHooks hooks;
    return hooks;
}
}

void setSkillHooks(SkillHooks hooks)
{
    installedSkillHooks() = std::move(hooks);
}

SkillHooks skillHooks()
{
    return installedSkillHooks();
}

void setAgentDraftHooks(AgentDraftHooks hooks)
{
    installedAgentDraftHooks() = std::move(hooks);
}

AgentDraftHooks agentDraftHooks()
{
    return installedAgentDraftHooks();
}

void applyTraits(QList<Definition> &tools, const QHash<QString, Traits> &traits)
{
    for (Definition &tool : tools) {
        const auto found = traits.constFind(tool.id);
        if (found != traits.constEnd()) {
            tool.traits = *found;
        }
    }
}

void registerToolFamily(ToolFamily family)
{
    if (!family || registeredFamilies().contains(family)) {
        return;
    }
    registeredFamilies().append(family);
    catalog() = build();
}

void rebuildToolFamilies()
{
    catalog() = build();
}

const QList<Definition> &definitions()
{
    return catalog();
}

const Definition *findTool(const QString &toolId)
{
    for (const Definition &definition : definitions()) {
        if (definition.id == toolId) {
            return &definition;
        }
    }

    return nullptr;
}

QStringList validateCatalog()
{
    QStringList problems;
    QSet<QString> ids;
    for (const Definition &tool : definitions()) {
        if (ids.contains(tool.id)) {
            problems.append(QStringLiteral("%1: duplicate id").arg(tool.id));
        }
        ids.insert(tool.id);
    }
    static const QRegularExpression toolName(QStringLiteral("\\b[a-z]+(?:_[a-z]+)+\\b"));
    for (const Definition &tool : definitions()) {
        const QString &id = tool.id;
        if (tool.traits.family.isEmpty()) {
            problems.append(QStringLiteral("%1: no family").arg(id));
        }
        if (!tool.parse || !tool.run) {
            problems.append(QStringLiteral("%1: no parser or handler").arg(id));
        }
        if (tool.schema.value(QStringLiteral("type")).toString() != QStringLiteral("object")) {
            problems.append(QStringLiteral("%1: schema is not an object").arg(id));
        }
        if (!tool.traits.example.isEmpty() && tool.parse) {
            QJsonParseError error;
            const QJsonDocument example = QJsonDocument::fromJson(tool.traits.example.toUtf8(), &error);
            if (error.error != QJsonParseError::NoError || !example.isObject()) {
                problems.append(QStringLiteral("%1: example is not a JSON object").arg(id));
            } else {
                try {
                    (void)tool.parse(example.object().toVariantMap());
                } catch (const Input::InvalidInput &failure) {
                    problems.append(QStringLiteral("%1: its parser rejects its example (%2: %3)")
                                        .arg(id, failure.issue.value(QStringLiteral("path")).toString(), failure.issue.value(QStringLiteral("message")).toString()));
                } catch (const std::exception &failure) {
                    problems.append(QStringLiteral("%1: its parser rejects its example (%2)").arg(id, QString::fromUtf8(failure.what())));
                }
            }
        }
        for (const QString &text : {tool.traits.useWhen, tool.traits.avoidWhen}) {
            auto matches = toolName.globalMatch(text);
            while (matches.hasNext()) {
                const QString named = matches.next().captured(0);
                if (!ids.contains(named)) {
                    problems.append(QStringLiteral("%1: guidance names %2, which isn't a tool").arg(id, named));
                }
            }
        }
    }
    return problems;
}

QVariantList providerTools(const Availability &availability)
{
    static const QSet<QString> discovery{QStringLiteral("list_directory"), QStringLiteral("search_filenames"), QStringLiteral("search_library")};
    const bool verificationOnly = !availability.discovery && !availability.fullFileRead;
    QVariantList result;

    for (const Definition &tool : definitions()) {
        bool include = false;

        if (tool.executionMode == discoverMode) {
            // tools_find works only through a resolution (ai_tools_resolve.cpp).
            include = false;
        } else if (tool.executionMode == workspaceMode) {
            include = availability.workspace;
        } else if (tool.executionMode == helpMode) {
            include = availability.help;
        } else if (tool.executionMode == organizeMode) {
            include = availability.chats;
        } else if (tool.executionMode == tasksMode) {
            include = availability.tasks;
        } else if (tool.executionMode == agentsMode) {
            include = availability.agentDrafts;
        } else if (tool.executionMode == studioMode) {
            include = availability.studio;
        } else if (tool.executionMode == labMode) {
            include = availability.lab;
        } else if (tool.permission == safeLocalMutationPermission && tool.executionMode == proposalMode) {
            include = availability.mutationProposals;
        } else if (tool.permission == readOnlyPermission) {
            include = verificationOnly
                ? availability.verification && tool.id == QStringLiteral("read_file_ranges")
                : (availability.discovery || !discovery.contains(tool.id))
                    && (availability.fullFileRead || tool.id != QStringLiteral("read_file"));
        }

        if (include) {
            result.append(QVariantMap{
                {QStringLiteral("name"), tool.id},
                {QStringLiteral("description"), tool.description},
                {QStringLiteral("parameters"), tool.schema},
            });
        }
    }

    return result;
}

namespace
{
std::optional<QString> requiredPermission(const Definition &tool)
{
    const bool reads = tool.permission == readOnlyPermission;
    const bool changes = tool.permission == safeLocalMutationPermission;

    if (tool.executionMode == directMode && reads) {
        return AgentPolicy::libraryRead;
    }
    if (tool.executionMode == proposalMode && changes) {
        return AgentPolicy::libraryProposeEdits;
    }
    if (tool.executionMode == workspaceMode && (reads || changes)) {
        return AgentPolicy::workspaceArrange;
    }
    if (tool.executionMode == tasksMode && (reads || changes)) {
        return AgentPolicy::tasksDelegate;
    }
    // execute() also wants the Studio's own conversation (Context::studio).
    if (tool.executionMode == studioMode && (reads || changes)) {
        return AgentPolicy::studioEdit;
    }
    // Experiments: scripted models within the default limits. Paid runs and
    // higher limits stay with a person (lab_tools refuses them).
    if (tool.executionMode == labMode && (reads || changes)) {
        return AgentPolicy::labExperiment;
    }
    // A conversation changing an open draft (agents_edit beside the editor,
    // like studio_* in the Studio): one permission for both, so an agent
    // edits drafts from a conversation everywhere or nowhere.
    if (tool.executionMode == agentsMode && changes) {
        return AgentPolicy::studioEdit;
    }
    // Commands run programs as the person (sandboxed where the OS allows);
    // reading their output needs the same permission.
    if (tool.executionMode == executeMode && (reads || tool.permission == localExecutionPermission)) {
        return AgentPolicy::codeExecute;
    }
    if (tool.executionMode == gitMode && reads) {
        return AgentPolicy::libraryRead;
    }
    if (tool.executionMode == worktreeMode) {
        return AgentPolicy::codeWorktree;
    }
    // Skills are instructions the run was already offered; a Library's own
    // skills are offered only to an Agent that may read the Library.
    if (tool.executionMode == skillsMode && reads) {
        return QString();
    }
    // Finding tools: reads the registry and this run's resolution only.
    if (tool.executionMode == discoverMode && reads) {
        return QString();
    }
    // An improvement request is a note for a person; candidates and reviews
    // need the Agent to be allowed to develop capabilities.
    if (tool.executionMode == requestsMode && (reads || changes)) {
        return QString();
    }
    if (tool.executionMode == toolsmithMode && (reads || changes)) {
        return AgentPolicy::capabilitiesDevelop;
    }
    // A connected MCP server's tools, whatever they say they do.
    if (tool.executionMode == integrationMode) {
        return AgentPolicy::integrationsUse;
    }
    // Archivist's own lessons, and a draft the person reviews before
    // anything is saved.
    if ((tool.executionMode == helpMode || tool.executionMode == agentsMode) && reads) {
        return QString();
    }
    // Organizing a chat: names and ids, and proposals a person applies.
    if (tool.executionMode == organizeMode && (reads || changes)) {
        return QString();
    }
    return std::nullopt;
}

QString toolName(const QVariant &tool)
{
    return tool.toMap().value(QStringLiteral("name")).toString();
}
}

std::optional<QString> requiredAgentPermission(const QString &toolId)
{
    const Definition *tool = findTool(toolId);
    return tool ? requiredPermission(*tool) : std::nullopt;
}

QVariantList permittedTools(const QVariantList &tools, const QStringList &granted)
{
    QVariantList result;
    for (const QVariant &tool : tools) {
        const auto needed = requiredAgentPermission(toolName(tool));
        if (needed && (needed->isEmpty() || granted.contains(*needed))) {
            result.append(tool);
        }
    }
    return result;
}

QStringList missingPermissions(const QVariantList &tools, const QStringList &granted)
{
    QSet<QString> missing;
    for (const QVariant &tool : tools) {
        const auto needed = requiredAgentPermission(toolName(tool));
        if (needed && !needed->isEmpty() && !granted.contains(*needed)) {
            missing.insert(*needed);
        }
    }
    QStringList ordered;
    for (const QString &id : AgentPolicy::permissionIds()) {
        if (missing.contains(id)) {
            ordered.append(id);
        }
    }
    return ordered;
}

bool isMutationProposalTool(const QString &toolId)
{
    const Definition *tool = findTool(toolId);
    return tool && tool->executionMode == proposalMode;
}

bool isWorkspaceTool(const QString &toolId)
{
    const Definition *tool = findTool(toolId);
    return tool && tool->executionMode == workspaceMode;
}

QStringList toolIds()
{
    QStringList ids;

    for (const Definition &tool : definitions()) {
        ids.append(tool.id);
    }

    return ids;
}
} // namespace AITools
