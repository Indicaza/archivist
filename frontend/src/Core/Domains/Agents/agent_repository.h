#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Persistent Agents: each row is one individual (an immutable id) and its
// current definition, format 2 (AGENT_MODEL.md beside this file):
//
//   id, name, role, personality {text, extensions}, instructions,
//   generation, context {compiler {id, version}, config}, policy
//   (agent_policy.h), isBuiltIn, archivedAt, createdAt, updatedAt,
//   legacy? {fields, inheritedDefaults, carried}: only for an Agent
//   consolidated from the old format, its original fields for review
//
// Creating, editing or duplicating an Agent records a version
// (agent_versions.h) when its definition changed. Archiving and deleting
// are refused while the Agent has unfinished tasks.
namespace AgentRepository
{
[[nodiscard]] QVariantList activeAgents(CoreDatabase &database);
[[nodiscard]] QVariantList archivedAgents(CoreDatabase &database);
[[nodiscard]] std::optional<QVariantMap> agentById(CoreDatabase &database, const QString &agentId);

// `input` matches the old POST/PATCH body. For update, a missing key keeps
// the current value; nested objects merge into the current ones.
// `modelCachePath` is ai-model-cache.json; empty means next to the database.
QVariantMap createAgent(CoreDatabase &database, const QVariantMap &input, const QString &modelCachePath = {});
// The create body checked exactly as createAgent checks it, normalized, and
// not saved: a proposal a person reviews in the editor before creating it.
[[nodiscard]] QVariantMap draftAgent(CoreDatabase &database, const QVariantMap &input, const QString &modelCachePath = {});
QVariantMap updateAgent(
    CoreDatabase &database,
    const QString &agentId,
    const QVariantMap &input,
    const QString &modelCachePath = {}
);
// `input` may also hold expectedUpdatedAt: the updatedAt the edit started
// from. When the Agent was saved since, the update is refused (STALE_AGENT)
// instead of overwriting the other change.
// A copy is a new individual with the same definition: `input` may rename
// it and change its generation (a copy on another model).
// A new individual with the source's definition: a new id, no
// conversations, history or memory. `input` may rename it or put it on
// another model ({name?, generation?}).
QVariantMap duplicateAgent(CoreDatabase &database, const QString &agentId, const QVariantMap &input = {}, const QString &modelCachePath = {});
// A copy of another profile's Agent under the same id, for an isolated
// test profile (the Studio lab): only the definition, never its chats,
// memories or tasks. Refused when the id is already taken.
QVariantMap insertSnapshot(CoreDatabase &database, const QString &agentId, const QVariantMap &definition, const QString &modelCachePath = {});
// Consolidates every Agent still in the old format (AgentLegacy) and
// records what was left out. Idempotent; run in a transaction at start.
// Returns how many Agents it upgraded.
int upgradeLegacyDefinitions(CoreDatabase &database);
QVariantMap archiveAgent(CoreDatabase &database, const QString &agentId);
QVariantMap restoreAgent(CoreDatabase &database, const QString &agentId);
// Returns the number of Chats moved to the default Agent.
int deleteAgent(CoreDatabase &database, const QString &agentId);
}
