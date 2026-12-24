#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Immutable snapshots of Agent definitions (agent_versions).
//
// The Agent row is the editable definition; a version is what one piece of
// work runs with. Creating or editing an Agent records a version when the
// portable definition changed, and a task pins the latest one when it is
// created, so later edits never reach work already assigned.
//
// A version: {id, agentId, version, definition, definitionHash, createdAt}.
namespace AgentVersions
{
// The latest version of the Agent's current definition, recorded first when
// the definition changed since (or no version exists yet, as for Agents made
// before schema 26).
QVariantMap pin(CoreDatabase &database, const QString &agentId);
[[nodiscard]] std::optional<QVariantMap> versionById(CoreDatabase &database, const QString &versionId);
// What a member bound to the Agent runs, for every view that shows it and
// every run that uses it: {definition, version, latestVersion, pinned}.
// `lockedVersion` null: the Agent's saved definition (its latest version);
// a number: that version. nullopt when the Agent is missing or archived or
// has no such version. Reads only.
[[nodiscard]] std::optional<QVariantMap> resolve(CoreDatabase &database, const QString &agentId, const QVariant &lockedVersion);
// Newest first.
[[nodiscard]] QVariantList history(CoreDatabase &database, const QString &agentId);
// The history as the Agent editor shows it, newest first, without the
// definitions: {id, version, definitionHash, createdAt, changed[], first}.
// changed names the definition fields that differ from the version before
// (empty for the first).
[[nodiscard]] QVariantList timeline(CoreDatabase &database, const QString &agentId);
}
