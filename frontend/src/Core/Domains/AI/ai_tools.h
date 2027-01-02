#pragma once

#include "Core/Database/core_database.h"

#include <QHash>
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
    // Who is calling: chat (a conversation a person is in), task (a
    // delegated task), external (an MCP client or the CLI). Recorded, and
    // the consumer's own limits apply through allowedModes.
    QString consumer = QStringLiteral("chat");
    // Execution modes this consumer may run; empty: every mode. A task, for
    // instance, never runs workspace or Studio tools.
    QStringList allowedModes;
    // The tool being run (set by the engine), for handlers shared by many
    // tools (MCP tools, tools_find).
    QString toolId;
    // The model profile's result budget: a larger output is shaped into a
    // summary with an artifact reference before the model sees it.
    int resultBudgetChars = 16000;
    // Discovery for tools_find: searches what this run could be offered and
    // activates matches for the next round. Set by the consumer that owns
    // the run's resolution; empty: tools_find reports it can't search.
    std::function<QVariantMap(const QVariantMap &request)> discover;
    // A delegated task's id, when consumer is task.
    QString taskId;
    // The Library's root folder and whether it is a worktree Archivist made
    // for this run's work (autonomous mode; see AI_TOOLS.md "Execution modes").
    QString libraryRoot;
    bool isolatedWorktree = false;
    // Skills this run may open with skills_load / skills_read: name -> the
    // hash it was offered at (SkillsOffer::allowed).
    QVariantMap skills;
};

// How the engine records one call. The chat records ai_tool_executions and
// run events; a task records agent_task_tool_calls and task events. The
// parse, policy, run, error and cancellation rules are the engine's, the
// same for every consumer.
struct Recorder
{
    virtual ~Recorder() = default;
    // Before parsing; returns the execution's id.
    virtual QString requested(const QString &toolId, const QString &permission, const QString &mode, const QVariant &rawInput) = 0;
    virtual void started(const QVariantMap &inputSummary) = 0;
    virtual void completed(const QVariantMap &output, const QVariantMap &outputSummary, double durationMs) = 0;
    virtual void failed(const class ToolError &error, double durationMs) = 0;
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

// Skills (Skills/SKILLS.md), installed by that domain when it registers its
// tools, so AI never includes it. The runtime asks once per turn which
// skills the Agent sees; the answer is text for the instructions, the
// names and versions the run may load, and what to record.
struct SkillsRequest
{
    QVariantMap config;    // the Agent's skills setting
    QString message;       // this turn's message, for matching and "/name"
    QString libraryRoot;   // the Library's folder, for its .agents/skills
    bool libraryReadable = false;
    int maxListed = 8;
    int descriptionChars = 300;
    int maxLoadedChars = 12000;
};
struct SkillsOffer
{
    QString catalogText;  // the <skills> block, or ""
    QString loadedText;   // instructions of skills asked for by name, or ""
    QVariantMap allowed;  // name -> hash: what skills_load may open this run
    QVariantMap record;   // for the skills.resolved event
};
struct SkillHooks
{
    std::function<SkillsOffer(const SkillsRequest &request)> select;
};
void setSkillHooks(SkillHooks hooks);
[[nodiscard]] SkillHooks skillHooks();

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
    // chats_*: where this chat sits, and proposals to organize it.
    bool chats = false;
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

// The engine itself: parse, authorize, run, translate failures and
// cancellation, record through `recorder`. Returns the output; throws
// ToolError (the recorder has already recorded it).
QVariantMap invoke(Context &context, const QString &toolId, const QVariant &input, Recorder &recorder);

// Why `context` may not run `toolId` (permission, consumer, conversation),
// as the ToolError execute() would throw; std::nullopt when it may.
[[nodiscard]] std::optional<ToolError> authorize(const QString &toolId, const Context &context);

// ---- Capability resolution (ai_tools_resolve.cpp) ----
//
// Which tools a run is offered now, which it can find with tools_find, and
// which it can't use and why. Deterministic and cheap: no model call, no
// database. Every decision carries a reason for the Observatory.
struct Offer
{
    QString toolId;
    QString family;
    QString state;      // offered | deferred | withheld
    QString reason;     // core | asked | activated | required | budget | not_asked | permission | unavailable | consumer
    QString detail;     // the permission needed, or why it is unavailable
};

struct ResolveRequest
{
    QString consumer = QStringLiteral("chat");
    QStringList granted;
    QStringList allowedModes;
    bool hasLibrary = false;
    bool gitRepository = false;
    // Families that don't apply here, with why ("studio": "only in the Studio").
    QHash<QString, QString> unavailableFamilies;
    // Single tools that don't apply, with why.
    QHash<QString, QString> unavailableTools;
    // Families the message points at (cheap hints, never authority): offered
    // now instead of waiting for tools_find.
    QSet<QString> askedFamilies;
    // Tools tools_find activated earlier in this run.
    QSet<QString> activated;
    // Tools the prompt tells the model to call (listed skills need
    // skills_load): offered whenever permitted, never deferred for budget.
    QSet<QString> required;
    // Tools the message names by their action ("move", "rename"), with how
    // specifically (higher stays longer): over budget, the rest of their
    // family is deferred before them. A hint, never authority.
    QHash<QString, int> preferred;
    int maxTools = 24;
    int toolBudgetBytes = 24000;
};

struct Resolution
{
    QList<Offer> offers;

    [[nodiscard]] QStringList ids(const QString &state) const;
    [[nodiscard]] QStringList missingPermissions() const;
    [[nodiscard]] QVariantMap toMap() const;
};

[[nodiscard]] Resolution resolve(const ResolveRequest &request);

// Provider-facing definitions for `toolIds` in catalog order:
// [{name, description, parameters}]. With guidance and examples, the
// description gains "Use when", "Not for" and one example (small models).
[[nodiscard]] QVariantList present(const QStringList &toolIds, bool guidance, bool examples);

// tools_find's search over a resolution: matches by id, name, family and
// guidance words. -> {matches [{tool, family, state, summary, needs}], activated}
[[nodiscard]] QVariantMap discover(const Resolution &resolution, const QString &query, const QString &family, int limit);

// The registry, every tool with its traits, for the capability views, the
// Quartermaster and external clients: [{id, name, description, family,
// version, permission, executionMode, requiredPermission, sideEffects,
// concurrency, latency, idempotent, core, undo, provenance, useWhen,
// avoidWhen, example, schema}]
[[nodiscard]] QVariantList catalogEntries();

// Problems with the registered catalog, one line each: a tool without a
// family, a duplicate id, an example its own parser rejects, guidance that
// names a tool that doesn't exist. Empty when the catalog is sound; every
// test that registers a family calls it.
[[nodiscard]] QStringList validateCatalog();

[[nodiscard]] QVariantList executionsByRun(CoreDatabase &database, const QString &runId);
}
