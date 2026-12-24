#include "agent_versions.h"

#include "agent_defaults.h"
#include "agent_portable.h"
#include "agent_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QJsonDocument>
#include <QJsonObject>

using namespace CoreValues;

namespace
{
const QString versionColumns =
    QStringLiteral("id, agent_id, version, definition_json, definition_hash, created_at");

QVariantMap mapVersion(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("agentId"), row.value(QStringLiteral("agent_id"))},
        {QStringLiteral("version"), row.value(QStringLiteral("version")).toInt()},
        // Versions recorded before format 2 are read through the
        // compatibility adapter; the stored JSON itself never changes.
        {QStringLiteral("definition"),
         AgentPortable::canonical(
             QJsonDocument::fromJson(row.value(QStringLiteral("definition_json")).toString().toUtf8()).object().toVariantMap(),
             row.value(QStringLiteral("agent_id")).toString() == AgentDefaults::defaultAgentId
         )},
        {QStringLiteral("definitionHash"), row.value(QStringLiteral("definition_hash"))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
    };
}

std::optional<QVariantMap> latest(CoreDatabase &database, const QString &agentId)
{
    const auto row = database
                         .prepare(QStringLiteral("SELECT %1 FROM agent_versions WHERE agent_id = ? "
                                                 "ORDER BY version DESC LIMIT 1")
                                      .arg(versionColumns))
                         .bind(1, agentId)
                         .one();
    return row ? std::optional<QVariantMap>(mapVersion(*row)) : std::nullopt;
}
}

namespace AgentVersions
{
QVariantMap pin(CoreDatabase &database, const QString &agentId)
{
    const auto agent = AgentRepository::agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("Agent not found."));
    }

    const QVariantMap definition = AgentPortable::definition(*agent);
    const QString hash = AgentPortable::definitionHash(definition);
    const auto current = latest(database, agentId);

    if (current && current->value(QStringLiteral("definitionHash")).toString() == hash) {
        return *current;
    }

    const QString id = newId();
    const int next = current ? current->value(QStringLiteral("version")).toInt() + 1 : 1;

    database
        .prepare(QStringLiteral("INSERT INTO agent_versions (id, agent_id, version, definition_json, definition_hash) "
                                "VALUES (?, ?, ?, ?, ?)"))
        .bind(1, id)
        .bind(2, agentId)
        .bind(3, next)
        .bind(4, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(definition)).toJson(QJsonDocument::Compact)))
        .bind(5, hash)
        .run();

    const auto recorded = versionById(database, id);

    if (!recorded) {
        throw CoreError(QStringLiteral("The Agent version could not be loaded."));
    }

    return *recorded;
}

std::optional<QVariantMap> versionById(CoreDatabase &database, const QString &versionId)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM agent_versions WHERE id = ?").arg(versionColumns))
                         .bind(1, versionId)
                         .one();
    return row ? std::optional<QVariantMap>(mapVersion(*row)) : std::nullopt;
}

std::optional<QVariantMap> resolve(CoreDatabase &database, const QString &agentId, const QVariant &lockedVersion)
{
    const auto agent = AgentRepository::agentById(database, agentId);
    if (!agent || !agent->value(QStringLiteral("archivedAt")).toString().isEmpty()) {
        return std::nullopt;
    }
    const QVariantList versions = history(database, agentId);
    const int latest = versions.isEmpty() ? 0 : versions.first().toMap().value(QStringLiteral("version")).toInt();
    if (!lockedVersion.isValid() || lockedVersion.isNull()) {
        return QVariantMap{
            {QStringLiteral("definition"), AgentPortable::definition(*agent)},
            {QStringLiteral("version"), latest},
            {QStringLiteral("latestVersion"), latest},
            {QStringLiteral("pinned"), false},
        };
    }
    for (const QVariant &item : versions) {
        const QVariantMap version = item.toMap();
        if (version.value(QStringLiteral("version")).toInt() == lockedVersion.toInt()) {
            return QVariantMap{
                {QStringLiteral("definition"), version.value(QStringLiteral("definition"))},
                {QStringLiteral("version"), lockedVersion.toInt()},
                {QStringLiteral("latestVersion"), latest},
                {QStringLiteral("pinned"), true},
            };
        }
    }
    return std::nullopt;
}

QVariantList history(CoreDatabase &database, const QString &agentId)
{
    QVariantList versions;

    for (const QVariantMap &row :
         database
             .prepare(QStringLiteral("SELECT %1 FROM agent_versions WHERE agent_id = ? ORDER BY version DESC")
                          .arg(versionColumns))
             .bind(1, agentId)
             .all()) {
        versions.append(mapVersion(row));
    }

    return versions;
}

QVariantList timeline(CoreDatabase &database, const QString &agentId)
{
    const QVariantList versions = history(database, agentId);
    QVariantList entries;

    for (qsizetype index = 0; index < versions.size(); ++index) {
        const QVariantMap version = versions.at(index).toMap();
        const QVariantMap definition = version.value(QStringLiteral("definition")).toMap();
        QStringList changed;

        if (index + 1 < versions.size()) {
            const QVariantMap previous = versions.at(index + 1).toMap().value(QStringLiteral("definition")).toMap();
            QStringList keys = definition.keys();
            for (const QString &key : previous.keys()) {
                if (!keys.contains(key)) {
                    keys.append(key);
                }
            }
            for (const QString &key : keys) {
                // Compared as JSON so 1 and 1.0, or a list and its copy, match.
                const auto json = [](const QVariant &value) {
                    return QJsonDocument::fromVariant(QVariantList{value}).toJson(QJsonDocument::Compact);
                };
                if (json(definition.value(key)) != json(previous.value(key))) {
                    changed.append(key);
                }
            }
            changed.sort();
        }

        entries.append(QVariantMap{
            {QStringLiteral("id"), version.value(QStringLiteral("id"))},
            {QStringLiteral("version"), version.value(QStringLiteral("version"))},
            {QStringLiteral("definitionHash"), version.value(QStringLiteral("definitionHash"))},
            {QStringLiteral("createdAt"), version.value(QStringLiteral("createdAt"))},
            {QStringLiteral("changed"), changed},
            {QStringLiteral("first"), index + 1 == versions.size()},
            // For restoring it into a draft; restoring never touches memory.
            {QStringLiteral("definition"), definition},
        });
    }

    return entries;
}
}
