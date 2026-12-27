#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>
#include <optional>

// What an Agent may do and spend (agents.policy_config), in a chat reply and
// in a delegated task (Orchestration/agent_tasks). These are the only
// permissions: every AI tool needs one of them or none (AITools::
// requiredAgentPermission), and a chat reply on a paid provider needs
// models.paid. Each is shown in the agent editor; add one here, never as a
// check only the code knows about.
//
//   permissions          ids from permissionIds(): what the Agent may be granted
//   approvalRequired     a subset of permissions a person approves each time
//   taskBudgetMicros     the most one task may spend (micro-USD), or null
//   maxAttempts          tries per task before it fails (1..5)
//   maxDelegationDepth   levels of sub-tasks it may create beneath itself (0..4)
//   maxDelegatedTasks    direct sub-tasks one of its tasks may create (0..16)
//
// A delegated task never gains a permission its parent task lacks, and never
// spends more than the parent can hand over; see ORCHESTRATION.md.
namespace AgentPolicy
{
inline const QString libraryRead = QStringLiteral("library.read");
inline const QString libraryProposeEdits = QStringLiteral("library.propose_edits");
inline const QString workspaceArrange = QStringLiteral("workspace.arrange");
inline const QString studioEdit = QStringLiteral("studio.edit");
inline const QString tasksDelegate = QStringLiteral("tasks.delegate");
// Intelligence Lab experiments from a conversation (scripted models only).
inline const QString labExperiment = QStringLiteral("lab.experiment");
// Builds, tests and project commands in the Library's folder
// (Execution/EXECUTION.md). Off by default.
inline const QString codeExecute = QStringLiteral("code.execute");
// Network for a command that asks for it (to fetch packages). Without it a
// command asking for the network is refused, and others run offline where
// the sandbox can enforce that. The model's request alone never opens it.
inline const QString codeNetwork = QStringLiteral("code.network");
// Run commands where the computer has no sandbox (Windows, or Linux without
// bubblewrap): with the person's full access to files and the network.
// Without it, commands there are refused. For projects the person trusts.
inline const QString codeUnsandboxed = QStringLiteral("code.unsandboxed");
// Its own Git worktree and branch for a delegated task: edits there are
// written without a proposal, and it may commit there. Never pushes, merges
// or touches another checkout. Off by default.
inline const QString codeWorktree = QStringLiteral("code.worktree");
// Reviewing capability health and writing candidate skills for improvement
// requests a person approved (Improvement/IMPROVEMENT.md). A candidate is
// never used until the person promotes it. Off by default.
inline const QString capabilitiesDevelop = QStringLiteral("capabilities.develop");
// Tools of MCP servers the person connected (Mcp/MCP.md). Off by default.
inline const QString integrationsUse = QStringLiteral("integrations.use");
// Requests to a provider that bills (anything but provider "local").
inline const QString modelsPaid = QStringLiteral("models.paid");

inline constexpr int maximumAttempts = 5;
inline constexpr int maximumDelegationDepth = 4;
inline constexpr int maximumDelegatedTasks = 16;

[[nodiscard]] QStringList permissionIds();
// {id, title, summary, onByDefault} for each permission, for editors and the
// AI. onByDefault: a new Agent has it (see defaults()).
[[nodiscard]] QVariantList permissionCatalog();
// The title a person sees in the agent editor, or the id when unknown.
[[nodiscard]] QString permissionTitle(const QString &id);

// The policy an Agent has when it never set one: what a chat reply can do
// today (read, propose edits, arrange, edit Studio drafts, paid models) and
// no delegation.
[[nodiscard]] QVariantMap defaults();

// Validates a policy. `partial` accepts any subset of keys. Unknown keys are
// dropped; an unknown permission id, or approvalRequired outside the
// permissions, is refused with a reason in `error`.
[[nodiscard]] std::optional<QVariantMap> normalize(const QVariant &value, bool partial, QString *error = nullptr);

// `current` with the keys of a normalized partial `update` replaced, then
// checked as a whole (approvalRequired must stay within permissions).
[[nodiscard]] std::optional<QVariantMap> merged(const QVariantMap &current, const QVariantMap &update, QString *error = nullptr);

// The stored JSON read back: normalized over the defaults, falling back to
// the defaults when it no longer validates.
[[nodiscard]] QVariantMap fromStored(const QVariant &value);
}
