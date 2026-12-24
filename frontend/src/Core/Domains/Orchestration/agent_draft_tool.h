#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantMap>
#include <optional>

// agents_draft: Archivist drafts an Agent from a description ("a pragmatic
// senior engineer who reviews for security"). See "Drafting an Agent in a
// conversation (1d.2)" in ORCHESTRATION.md.
//
// The tool saves nothing. It checks the proposal exactly as creating an
// Agent would (AgentRepository::draftAgent) and returns it with a link,
// archivist://agent-draft/<executionId>. The link opens the Agent editor
// filled in; the person edits it and clicks Create Agent, or closes it.
// The draft lives only in that tool execution's stored output.
//
// Registered like the tasks_* family (AITools::registerToolFamily), because
// Orchestration includes AI and not the other way round.
namespace AgentDraftTool
{
inline const QString toolId = QStringLiteral("agents_draft");
// agents_edit: changes the Agent draft open in the editor beside the
// conversation (AgentDrafts::Gateway), never its permissions or budgets.
inline const QString editToolId = QStringLiteral("agents_edit");
inline const QString linkPrefix = QStringLiteral("archivist://agent-draft/");

// Call once, before the AI runtime starts. Repeated calls are no-ops.
void registerAgentDraftTool();

// The draft a completed agents_draft execution proposed, for the editor.
// nullopt for any other execution, a failed one or an unknown id.
[[nodiscard]] std::optional<QVariantMap> draftFromExecution(CoreDatabase &database, const QString &executionId);
}
