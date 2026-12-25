#pragma once

#include "Core/Database/core_database.h"

#include <QSet>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QStringList>
#include <functional>
#include <optional>
#include <stdexcept>

// Native port of backend/src/core/tools: the tool registry, the executor that
// records ai_tool_executions and emits tool.* events, the six read-only
// Library tools and the five proposal-only edit tools.
//
// The workspace_* tools let an agent show and arrange things in the
// workspace through a few semantic actions (Core/Domains/Workspace/
// workspace_intents.h). They run on the AI thread and reach the workspace
// through Workspace::Gateway, which applies them on the UI thread under the
// same locks a person meets, or stages them as a suggestion when the agent
// is working in the background.
namespace AITools
{
// AIToolError: code is one of tool_not_found, invalid_input,
// permission_denied, invalid_output, timed_out, cancelled, execution_failed.
class ToolError final : public std::runtime_error
{
public:
    ToolError(QString code, const QString &message, QVariantMap details = {})
        : std::runtime_error(message.toStdString())
        , m_code(std::move(code))
        , m_message(message)
        , m_details(std::move(details))
    {
    }

    [[nodiscard]] const QString &code() const noexcept { return m_code; }
    [[nodiscard]] const QString &message() const noexcept { return m_message; }
    [[nodiscard]] const QVariantMap &details() const noexcept { return m_details; }

private:
    QString m_code;
    QString m_message;
    QVariantMap m_details;
};

struct Context
{
    CoreDatabase *database = nullptr;
    QString runId;
    QString chatId;
    QString libraryId; // empty when the Chat has no Library
    QString executionId; // set by execute()
    std::function<bool()> cancelled;
    // Appends a run event (tool.*, edit.proposed).
    std::function<void(const QString &eventType, const QVariantMap &payload)> emitEvent;
    // The person sent this turn's message (as opposed to an automated run),
    // so a workspace change may apply right away in the conversation in
    // front. Background conversations are still staged by the workspace.
    bool workspaceExplicit = false;
    // The message (with the conversation before it) reads as a workspace
    // request. Only "don't rearrange unless I ask" looks at this.
    bool workspaceAsked = false;
    // The message states a lasting preference ("always", "from now on",
    // "I like my ..."), so a workspace preference may be stored.
    bool workspaceLastingPreference = false;
    // This turn was offered the Studio's tools: it is the Studio's own
    // conversation, or its message asked for a team of agents. Only then may
    // they change a draft; no other conversation gets that by calling them.
    bool studio = false;
    // Reaches the workspace (see Workspace::Gateway). Empty: the installed
    // gateway handler.
    std::function<QVariantMap(const QVariantMap &request)> workspace;
    // The run's Agent permissions (AgentPolicy ids, the ones a person ticks
    // in the agent editor). execute() refuses a tool whose permission isn't
    // here. Empty: only tools that need no permission run.
    QStringList grantedPermissions;
};

// What the runtime asks a domain whose tools are offered by the state of
// the live app instead of a setting (the Studio). The domain installs these
// when it registers its tools, so AI never includes it.
struct StudioHooks
{
    // The Studio can be reached (its store installed the gateway).
    std::function<bool()> available;
    // The message asks for a team of agents or the Studio by name.
    std::function<bool(const QString &message)> askedFor;
    // The open draft as text for the prompt, for the conversation that is in
    // the Studio; "" for any other, or when none is open.
    std::function<QString(const QString &chatId)> snapshot;
};
void setStudioHooks(StudioHooks hooks);
[[nodiscard]] StudioHooks studioHooks();

// The same for an Agent draft open in the editor beside a conversation
// (Orchestration's agents_edit installs it).
struct AgentDraftHooks
{
    // The draft open beside chatId as text for the prompt; "" when none.
    std::function<QString(const QString &chatId)> snapshot;
};
void setAgentDraftHooks(AgentDraftHooks hooks);
[[nodiscard]] AgentDraftHooks agentDraftHooks();

// Every tool is gated by one of the Agent permissions a person can see and
// change (Agents/agent_policy.h), never by a level only the code knows:
//
//   Library reads              library.read
//   edit proposals             library.propose_edits
//   workspace_*                workspace.arrange
//   tasks_*                    tasks.delegate
//   studio_*                   studio.edit, and only with Context::studio
//   help_*, agents_draft       none: they read Archivist itself or save nothing
//
// Returns the permission id, or an empty string for none. std::nullopt: the
// tool isn't tied to any visible permission, so execute() refuses it; give
// its execution mode a permission in ai_tools_catalog.cpp.
[[nodiscard]] std::optional<QString> requiredAgentPermission(const QString &toolId);
// providerTools output without the tools `granted` doesn't allow.
[[nodiscard]] QVariantList permittedTools(const QVariantList &tools, const QStringList &granted);
// The permissions the tools in `tools` need that `granted` lacks, in
// catalog order. For telling the model what the person could turn on.
[[nodiscard]] QStringList missingPermissions(const QVariantList &tools, const QStringList &granted);

struct Availability
{
    bool discovery = true;
    bool fullFileRead = true;
    bool verification = true;
    bool mutationProposals = false;
    // workspace_* tools: see, open, arrange and restore the workspace.
    bool workspace = false;
    // help_lessons: Archivist's own lessons.
    bool help = false;
    // tasks_*: assign and steer delegated Agent tasks (registered by
    // Orchestration; empty until it registers).
    bool tasks = false;
    // agents_draft: propose an Agent definition for the person to review
    // (registered by Orchestration; empty until it registers).
    bool agentDrafts = false;
    // studio_*: build and edit the open Studio draft (registered by Studio;
    // empty until it registers).
    bool studio = false;
    // lab_*: Intelligence Lab experiments with scripted models (registered by
    // Lab; empty until it registers).
    bool lab = false;
};

// listModelAvailableAITools: [{name, description, parameters}], sorted by id.
[[nodiscard]] QVariantList providerTools(const Availability &availability);
[[nodiscard]] bool isMutationProposalTool(const QString &toolId);
[[nodiscard]] bool isWorkspaceTool(const QString &toolId);
[[nodiscard]] QStringList toolIds();

// AIToolExecutor.execute. Returns the stored execution {id, runId, toolId,
// permission, status, input, output, ...}. Throws ToolError.
QVariantMap execute(Context context, const QString &toolId, const QVariant &input);

[[nodiscard]] QVariantList executionsByRun(CoreDatabase &database, const QString &runId);
}
