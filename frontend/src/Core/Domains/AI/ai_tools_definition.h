#pragma once

#include "ai_tools.h"

#include <QHash>
#include <QList>

// Internal contract shared by the AI tool modules. Not for use outside
// Core/Domains/AI/ai_tools_*.cpp, except by a family registered through
// registerToolFamily (Orchestration/task_tools.cpp): the rest of the app goes
// through ai_tools.h.
//
// One tool = one Definition. Each tool family builds its own list next to its
// handlers, and ai_tools_catalog.cpp combines the families:
//
//   ai_tools_read.cpp       Library read-only tools (discovery, file reads)
//   ai_tools_mutation.cpp   Library edit proposals (never write files)
//   ai_tools_workspace.cpp  workspace_* tools (through Workspace::Gateway)
//   ai_tools_help.cpp       help_lessons, help_capabilities (the app itself)
//
// Adding a tool: append a Definition to its family's list (or add a family
// function here and list it in ai_tools_catalog.cpp), then extend
// tests/core_ai_tool_contracts_test.cpp's snapshot.
namespace AITools
{
// Permission levels (ai_tool_executions.permission_level).
inline const QString readOnlyPermission = QStringLiteral("read-only");
inline const QString safeLocalMutationPermission = QStringLiteral("safe-local-mutation");

// Execution modes (tool.requested / tool.started executionMode).
inline const QString directMode = QStringLiteral("direct");
inline const QString proposalMode = QStringLiteral("proposal");
inline const QString workspaceMode = QStringLiteral("workspace");
// Archivist's own lessons (help_lessons): offered when a message asks how
// to do something in the app, with or without a Library.
inline const QString helpMode = QStringLiteral("help");
// Assigning and steering delegated Agent tasks (Orchestration/task_tools):
// offered only when the run's Agent holds tasks.delegate.
inline const QString tasksMode = QStringLiteral("tasks");
// Drafting an Agent from a description (Orchestration/agent_draft_tool):
// offered when a message asks to create or design an Agent. Saves nothing.
inline const QString agentsMode = QStringLiteral("agents");
// Building and editing the open Agent and Swarm Studio draft
// (Studio/studio_tools): offered while a draft is open, or when a message
// asks for a team of agents.
inline const QString studioMode = QStringLiteral("studio");
// Finding tools this run can use (tools_find): needs no permission, reads
// only the registry and the run's own resolution.
inline const QString discoverMode = QStringLiteral("discover");
// Opening the skills this run was offered (Skills/skill_tools.cpp).
inline const QString skillsMode = QStringLiteral("skills");
// A delegated task's own worktree: start it, commit in it
// (Orchestration/task_worktree_tools.cpp).
inline const QString worktreeMode = QStringLiteral("worktree");
// Designing, running and reading Intelligence Lab experiments
// (Lab/lab_tools): offered only when the run's Agent holds lab.experiment.
inline const QString labMode = QStringLiteral("lab");
// Commands, builds and tests (Execution/execution_tools.cpp): code.execute.
inline const QString executeMode = QStringLiteral("execute");
// Git: reads need library.read; nothing in this mode writes yet.
inline const QString gitMode = QStringLiteral("git");
// Asking for a better capability (Improvement/improvement_tools.cpp): any
// Agent may file an improvement request; it needs no permission and changes
// nothing but the request list a person reviews.
inline const QString requestsMode = QStringLiteral("requests");
// The Quartermaster's review and Toolsmith candidates: capabilities.develop.
inline const QString toolsmithMode = QStringLiteral("toolsmith");
// Tools of an MCP server the person connected (Mcp/MCP.md):
// integrations.use. Only tools the server marks read-only, or that the
// person allowed by name, are registered at all.
inline const QString integrationMode = QStringLiteral("integration");
// A conversation organizing itself (ai_tools_chats.cpp): the overview reads
// names and ids, chats_organize records a proposal a person applies. Needs
// no permission: neither changes anything during the turn.
inline const QString organizeMode = QStringLiteral("organize");
// What an MCP tool reaches is outside Archivist (recorded risk level).
inline const QString externalPermission = QStringLiteral("external-provider-action");
// Runs a program on this computer (recorded risk level, like the others).
inline const QString localExecutionPermission = QStringLiteral("local-execution");

// What the registry knows about a tool beyond its schema, for discovery,
// presentation, policy and the Quartermaster. Every field earns its place:
//
//   family       the capability family the resolver offers or defers as a
//                unit: read, search, edit, workspace, git, execute, verify,
//                discover, artifacts, skills, tasks, help, agents, studio,
//                lab, requests, integration
//   version      bumped when the contract changes meaning
//   useWhen      one sentence a small model can act on
//   avoidWhen    the nearest wrong use, named
//   example      one valid arguments object, as compact JSON
//   sideEffects  none | proposal | workspace | records | writes | process | external
//   concurrency  parallel (independent reads) | serial (one at a time per run)
//                | exclusive (one at a time per resource, e.g. a worktree)
//   latency      instant (< 50 ms) | fast (< 1 s) | slow | background (a job)
//   idempotent   running it twice with the same input changes nothing more
//   core         central to its family: in read and search (always on) it is
//                offered whenever the Library can be read; elsewhere it marks
//                the tools a family is known by (shown first, in its summary)
//   undo         how a person reverses it ("" when nothing to reverse)
//   provenance   built-in | <domain> (registered) | mcp:<server>
struct Traits
{
    QString family;
    int version = 1;
    QString useWhen;
    QString avoidWhen;
    QString example;
    QString sideEffects = QStringLiteral("none");
    QString concurrency = QStringLiteral("parallel");
    QString latency = QStringLiteral("instant");
    bool idempotent = true;
    bool core = false;
    QString undo;
    QString provenance = QStringLiteral("built-in");
    // Kept longest in its family when a small profile's budget is tight.
    bool lead = false;
};

struct Definition
{
    QString id;
    QString name;
    QString description;
    QString permission;
    QString executionMode;
    QVariantMap schema;
    // Plain function pointers: functions or captureless lambdas. (A
    // std::function per lambda cost seconds of template instantiation.)
    // Throws InvalidInput (ai_tools_input.h).
    QVariantMap (*parse)(const QVariant &input) = nullptr;
    // Throws ToolError, ReadTools::ToolCancelled, CoreError or std::exception.
    QVariantMap (*run)(const QVariantMap &input, Context &context) = nullptr;
    QVariantMap (*summarizeInput)(const QVariantMap &input) = nullptr;
    QVariantMap (*summarizeOutput)(const QVariantMap &output) = nullptr;
    Traits traits;
};

// Sets traits on the definitions in `tools` by id (a family fills its own
// after building the list). Unknown ids are ignored.
void applyTraits(QList<Definition> &tools, const QHash<QString, Traits> &traits);

// Tool families, each defined beside its handlers.
[[nodiscard]] QList<Definition> libraryReadTools();
[[nodiscard]] QList<Definition> libraryMutationTools();
[[nodiscard]] QList<Definition> workspaceTools();
[[nodiscard]] QList<Definition> helpTools();
[[nodiscard]] QList<Definition> chatTools();
[[nodiscard]] QList<Definition> discoveryTools();

// A family from another domain, so AI needs no include on it (the domain
// includes AI instead). Register before the AI runtime starts: the catalog
// is rebuilt on registration. Registering the same factory twice is a no-op.
using ToolFamily = QList<Definition> (*)();
void registerToolFamily(ToolFamily family);
// Builds the catalog again, for a family whose tools depend on data that
// changed (MCP servers). Same rule: only while no AI runtime is running.
void rebuildToolFamilies();

// Every tool, sorted by id (ai_tools_catalog.cpp).
[[nodiscard]] const QList<Definition> &definitions();
[[nodiscard]] const Definition *findTool(const QString &toolId);
} // namespace AITools
