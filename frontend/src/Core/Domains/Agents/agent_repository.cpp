#include "agent_repository.h"

#include "agent_defaults.h"
#include "agent_legacy.h"
#include "agent_portable.h"
#include "personality_extensions.h"
#include "agent_policy.h"
#include "agent_schemas.h"
#include "agent_versions.h"
#include "context_compiler_catalog.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

using namespace CoreValues;

namespace
{
const QString agentColumns = QStringLiteral(
    "id, name, description, identity_config, profession_config, doctrine, output_contract, "
    "system_instructions, generation_config, context_compiler_id, context_compiler_version, "
    "context_compiler_config, policy_config, is_built_in, archived_at, created_at, updated_at, "
    "definition_format, role, personality, personality_extensions, instructions, legacy_review, skills_config"
);

const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

QVariant parseJson(const QVariant &text)
{
    const QJsonDocument document = QJsonDocument::fromJson(text.toString().toUtf8());

    if (document.isObject()) {
        return document.object().toVariantMap();
    }

    return {};
}

QString toJson(const QVariantMap &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(value)).toJson(QJsonDocument::Compact));
}

QVariantMap parsedOr(const QVariant &text, std::optional<QVariantMap> (*schema)(const QVariant &, bool), QVariantMap fallback)
{
    const auto result = schema(parseJson(text), false);
    return result ? *result : fallback;
}

// The old behavioural columns as AgentLegacy reads them.
QVariantMap legacyOf(const QVariantMap &row)
{
    QVariantMap legacy{
        {QStringLiteral("description"), nullable(row.value(QStringLiteral("description")))},
        {QStringLiteral("doctrine"), nullable(row.value(QStringLiteral("doctrine")))},
        {QStringLiteral("systemInstructions"), nullable(row.value(QStringLiteral("system_instructions")))},
    };
    // Partial: an old row may lack any key; what's missing is simply absent.
    const auto identity = AgentSchemas::identity(parseJson(row.value(QStringLiteral("identity_config"))), true);
    const auto profession = AgentSchemas::profession(parseJson(row.value(QStringLiteral("profession_config"))), true);
    const auto output = AgentSchemas::outputContract(parseJson(row.value(QStringLiteral("output_contract"))), true);
    legacy.insert(QStringLiteral("identity"), identity.value_or(QVariantMap{}));
    legacy.insert(QStringLiteral("profession"), profession.value_or(QVariantMap{}));
    legacy.insert(QStringLiteral("outputContract"), output.value_or(QVariantMap{}));
    return legacy;
}

bool hasLegacyContent(const QVariantMap &legacy)
{
    for (auto entry = legacy.constBegin(); entry != legacy.constEnd(); ++entry) {
        const QVariant value = entry.value();
        if (value.typeId() == QMetaType::QVariantMap ? !value.toMap().isEmpty() : !isNullish(value) && !value.toString().trimmed().isEmpty()) {
            return true;
        }
    }
    return false;
}

QVariantMap personalityOf(const QString &text, const QVariant &extensionsJson)
{
    const auto extensions = PersonalityExtensions::normalize(parseJson(extensionsJson));
    return {
        {QStringLiteral("text"), text},
        // Stored extensions were validated on the way in; a row that no
        // longer validates (a hand-edited database) keeps none rather than
        // failing to load the Agent.
        {QStringLiteral("extensions"), extensions.value_or(QVariantMap{})},
    };
}

QVariantMap mapAgent(const QVariantMap &row)
{
    QVariant config = parseJson(row.value(QStringLiteral("context_compiler_config")));

    if (!config.isValid()) {
        config = AgentDefaults::contextConfig();
    }

    const bool builtIn = row.value(QStringLiteral("is_built_in")).toInt() == 1;
    const int format = row.value(QStringLiteral("definition_format")).toInt();
    QString role = row.value(QStringLiteral("role")).toString();
    QString personalityText = row.value(QStringLiteral("personality")).toString();
    QString instructions = row.value(QStringLiteral("instructions")).toString();
    QVariant review = parseJson(row.value(QStringLiteral("legacy_review")));
    const QVariantMap legacy = legacyOf(row);

    if (format < 2) {
        // Not upgraded yet (upgradeLegacyDefinitions runs at start): read it
        // the way the upgrade will write it.
        const AgentLegacy::Consolidated consolidated = AgentLegacy::consolidate(legacy, builtIn);
        role = consolidated.role;
        personalityText = consolidated.personality;
        instructions = consolidated.instructions;
        review = QVariantMap{
            {QStringLiteral("inheritedDefaults"), consolidated.inheritedDefaults},
            {QStringLiteral("carried"), consolidated.carried},
        };
    }

    QVariantMap agent{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("name"), row.value(QStringLiteral("name"))},
        {QStringLiteral("role"), role},
        {QStringLiteral("personality"), personalityOf(personalityText, row.value(QStringLiteral("personality_extensions")))},
        {QStringLiteral("instructions"), instructions},
        {QStringLiteral("generation"),
         parsedOr(row.value(QStringLiteral("generation_config")), &AgentSchemas::generation, AgentDefaults::generation())},
        {QStringLiteral("context"),
         QVariantMap{
             {QStringLiteral("compiler"),
              QVariantMap{
                  {QStringLiteral("id"), row.value(QStringLiteral("context_compiler_id"))},
                  {QStringLiteral("version"), row.value(QStringLiteral("context_compiler_version")).toInt()},
              }},
             {QStringLiteral("config"), config},
         }},
        {QStringLiteral("policy"), AgentPolicy::fromStored(row.value(QStringLiteral("policy_config")))},
        {QStringLiteral("skills"), AgentSchemas::skills(parseJson(row.value(QStringLiteral("skills_config")))).value_or(AgentSchemas::defaultSkills())},
        {QStringLiteral("isBuiltIn"), builtIn},
        {QStringLiteral("archivedAt"), nullable(row.value(QStringLiteral("archived_at")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };

    // An Agent consolidated from the old format carries its original fields
    // and what the consolidation did with them, for the editor to show.
    if (review.isValid() && hasLegacyContent(legacy)) {
        agent.insert(QStringLiteral("legacy"), QVariantMap{
            {QStringLiteral("fields"), legacy},
            {QStringLiteral("inheritedDefaults"), review.toMap().value(QStringLiteral("inheritedDefaults"))},
            {QStringLiteral("carried"), review.toMap().value(QStringLiteral("carried"))},
        });
    }

    return agent;
}

QVariantList loadAgents(CoreDatabase &database, const QString &where, const QString &orderBy)
{
    QVariantList agents;

    for (const QVariantMap &row :
         database.prepare(QStringLiteral("SELECT %1 FROM agents WHERE %2 ORDER BY %3").arg(agentColumns, where, orderBy))
             .all()) {
        agents.append(mapAgent(row));
    }

    return agents;
}

void requireAgentId(const QString &agentId)
{
    if (!isUuid(agentId)) {
        throw CoreError(QStringLiteral("Invalid Agent ID."));
    }
}

QVariantMap requireAgent(CoreDatabase &database, const QString &agentId)
{
    const auto agent = AgentRepository::agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("Agent not found."));
    }

    return *agent;
}

// {...current, ...update}: keys present in `update` replace current ones.
QVariantMap merged(const QVariantMap &current, const QVariant &update)
{
    QVariantMap result = current;
    const QVariantMap changes = update.toMap();

    for (auto change = changes.constBegin(); change != changes.constEnd(); ++change) {
        result.insert(change.key(), change.value());
    }

    return result;
}

// `value?.trim() || fallback`, for already-trimmed values.
QVariant textOr(const QVariant &value, const QVariant &fallback)
{
    return isNullish(value) ? fallback : value;
}

void validateContext(const QVariantMap &input)
{
    if (!input.contains(QStringLiteral("context"))) {
        return;
    }

    const QVariantMap context = input.value(QStringLiteral("context")).toMap();
    const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();

    ContextCompilerCatalog::validateConfig(
        compiler.value(QStringLiteral("id")).toString(),
        compiler.value(QStringLiteral("version")).toInt(),
        context.value(QStringLiteral("config")).toMap()
    );
}

bool present(const QVariant &value)
{
    return value.isValid() && !AgentSchemas::isNull(value);
}

// Port of AgentController.validateGenerationSettings.
void validateGeneration(
    const QVariantMap &input,
    const QVariantMap &currentGeneration,
    const QString &modelCachePath
)
{
    if (!input.contains(QStringLiteral("generation"))) {
        return;
    }

    const QVariantMap generation = input.value(QStringLiteral("generation")).toMap();
    const QString provider = generation.value(
        QStringLiteral("provider"),
        currentGeneration.value(QStringLiteral("provider"), QStringLiteral("openai"))
    ).toString();
    const QString model = generation.value(
        QStringLiteral("model"),
        currentGeneration.value(QStringLiteral("model"), QStringLiteral("gpt-6.1-terra"))
    ).toString();

    const auto definition = ModelCatalogCache::definition(modelCachePath, provider, model);

    if (!definition) {
        throw CoreError(QStringLiteral("Model \"%1\" is not registered for provider \"%2\".").arg(model, provider));
    }

    const QVariantMap values = merged(currentGeneration, generation);
    const QStringList supported = toStringList(definition->value(QStringLiteral("supportedControls")));

    for (const QString &control : {
             QStringLiteral("temperature"),
             QStringLiteral("maxOutputTokens"),
             QStringLiteral("topP"),
             QStringLiteral("frequencyPenalty"),
             QStringLiteral("presencePenalty"),
         }) {
        if (present(values.value(control)) && !supported.contains(control)) {
            throw CoreError(QStringLiteral("Model \"%1\" does not support the \"%2\" control.").arg(model, control));
        }
    }

    const QVariant maximum = definition->value(QStringLiteral("maximumOutputTokens"));
    const QVariant requested = values.value(QStringLiteral("maxOutputTokens"));

    if (present(requested) && present(maximum) && requested.toDouble() > maximum.toDouble()) {
        throw CoreError(QStringLiteral("Model \"%1\" supports at most %2 output tokens.")
                            .arg(model)
                            .arg(maximum.toLongLong()));
    }

    if (present(values.value(QStringLiteral("temperature"))) && present(values.value(QStringLiteral("topP")))) {
        throw CoreError(QStringLiteral("Set either temperature or top-p, not both."));
    }
}

QString cachePath(CoreDatabase &database, const QString &modelCachePath)
{
    return modelCachePath.isEmpty() ? ModelCatalogCache::cachePathForDatabase(database.path()) : modelCachePath;
}

QVariantMap normalizedInput(const QVariantMap &input)
{
    if (input.contains(QStringLiteral("policy"))) {
        QString reason;
        if (!AgentPolicy::normalize(input.value(QStringLiteral("policy")), true, &reason)) {
            throw CoreError(reason);
        }
    }

    QString reason;
    const auto normalized = AgentSchemas::agentInput(input, &reason);

    if (!normalized) {
        throw CoreError(reason.isEmpty() ? QStringLiteral("Invalid Agent data.") : reason, {{QStringLiteral("code"), QStringLiteral("INVALID_AGENT")}});
    }

    return *normalized;
}

// The policy to store: `current` with the input's partial policy applied.
QString policyJson(const QVariantMap &current, const QVariantMap &input)
{
    QString reason;
    const auto policy = AgentPolicy::merged(current, input.value(QStringLiteral("policy")).toMap(), &reason);

    if (!policy) {
        throw CoreError(reason);
    }

    return toJson(*policy);
}

// Work assigned to the Agent that hasn't finished (agent_tasks). Read here,
// not through Orchestration, so Agents keeps no include on it.
qlonglong unfinishedTaskCount(CoreDatabase &database, const QString &agentId)
{
    return database
        .prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE agent_id = ? "
                                "AND status NOT IN ('completed', 'failed', 'cancelled')"))
        .bind(1, agentId)
        .scalar()
        .toLongLong();
}

QString extensionsJson(const QVariantMap &personality)
{
    return toJson(personality.value(QStringLiteral("extensions")).toMap());
}

// The insert half of createAgent, shared with duplicateAgent. A new Agent
// starts neutral: no role, personality or instructions unless given.
// Skills are their own column; written before the version is pinned so the
// version includes them.
void writeSkills(CoreDatabase &database, const QString &agentId, const QVariantMap &input)
{
    if (!input.contains(QStringLiteral("skills"))) {
        return;
    }
    database.prepare(QStringLiteral("UPDATE agents SET skills_config = ? WHERE id = ?"))
        .bind(1, toJson(AgentSchemas::skills(input.value(QStringLiteral("skills"))).value_or(AgentSchemas::defaultSkills())))
        .bind(2, agentId)
        .run();
}

QVariantMap insertAgent(CoreDatabase &database, const QVariantMap &input, const QString &id = {})
{
    const QString agentId = id.isEmpty() ? newId() : id;
    const QVariantMap context = input.contains(QStringLiteral("context"))
        ? input.value(QStringLiteral("context")).toMap()
        : AgentDefaults::context();
    const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
    const QVariantMap personality = input.value(QStringLiteral("personality")).toMap();

    database
        .prepare(QStringLiteral(
            "INSERT INTO agents (id, name, generation_config, context_compiler_id, "
            "context_compiler_version, context_compiler_config, policy_config, is_built_in, "
            "definition_format, role, personality, personality_extensions, instructions) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, 0, 2, ?, ?, ?, ?)"
        ))
        .bind(1, agentId)
        .bind(2, textOr(input.value(QStringLiteral("name")), QStringLiteral("New Agent")))
        .bind(3, toJson(merged(AgentDefaults::generation(), input.value(QStringLiteral("generation")))))
        .bind(4, compiler.value(QStringLiteral("id")))
        .bind(5, compiler.value(QStringLiteral("version")))
        .bind(6, toJson(context.value(QStringLiteral("config")).toMap()))
        .bind(7, policyJson(AgentPolicy::defaults(), input))
        .bind(8, input.value(QStringLiteral("role")).toString())
        .bind(9, personality.value(QStringLiteral("text")).toString())
        .bind(10, extensionsJson(personality))
        .bind(11, input.value(QStringLiteral("instructions")).toString())
        .run();
    writeSkills(database, agentId, input);

    AgentVersions::pin(database, agentId);
    const auto agent = AgentRepository::agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("The newly created Agent could not be loaded."));
    }

    return *agent;
}
}

namespace AgentRepository
{
QVariantList activeAgents(CoreDatabase &database)
{
    return loadAgents(
        database,
        QStringLiteral("archived_at IS NULL"),
        QStringLiteral("is_built_in DESC, updated_at DESC, created_at DESC")
    );
}

QVariantList archivedAgents(CoreDatabase &database)
{
    return loadAgents(database, QStringLiteral("archived_at IS NOT NULL"), QStringLiteral("archived_at DESC"));
}

std::optional<QVariantMap> agentById(CoreDatabase &database, const QString &agentId)
{
    const auto row =
        database.prepare(QStringLiteral("SELECT %1 FROM agents WHERE id = ?").arg(agentColumns)).bind(1, agentId).one();

    if (!row) {
        return std::nullopt;
    }

    return mapAgent(*row);
}

QVariantMap createAgent(CoreDatabase &database, const QVariantMap &input, const QString &modelCachePath)
{
    const QVariantMap normalized = normalizedInput(input);

    validateContext(normalized);
    validateGeneration(normalized, {}, cachePath(database, modelCachePath));

    return insertAgent(database, normalized);
}

QVariantMap draftAgent(CoreDatabase &database, const QVariantMap &input, const QString &modelCachePath)
{
    const QVariantMap normalized = normalizedInput(input);

    if (!normalized.contains(QStringLiteral("name"))) {
        throw CoreError(QStringLiteral("An Agent needs a name."));
    }

    validateContext(normalized);
    validateGeneration(normalized, {}, cachePath(database, modelCachePath));
    return normalized;
}

QVariantMap updateAgent(
    CoreDatabase &database,
    const QString &agentId,
    const QVariantMap &input,
    const QString &modelCachePath
)
{
    requireAgentId(agentId);
    // Not part of the definition: the updatedAt the editor's draft started
    // from. A different one means another surface saved since, and this
    // save would silently overwrite it.
    QVariantMap body = input;
    const QVariant expected = body.take(QStringLiteral("expectedUpdatedAt"));
    const QVariantMap normalized = normalizedInput(body);

    if (normalized.isEmpty()) {
        throw CoreError(QStringLiteral("Invalid Agent data."));
    }

    validateContext(normalized);
    const QVariantMap current = requireAgent(database, agentId);

    if (expected.isValid() && !isNullish(expected) && expected.toString() != current.value(QStringLiteral("updatedAt")).toString()) {
        throw CoreError(
            QStringLiteral("%1 was changed somewhere else since you started editing. Reload it to see that change, then edit again.")
                .arg(current.value(QStringLiteral("name")).toString()),
            {{QStringLiteral("code"), QStringLiteral("STALE_AGENT")}, {QStringLiteral("updatedAt"), current.value(QStringLiteral("updatedAt"))}}
        );
    }

    validateGeneration(normalized, current.value(QStringLiteral("generation")).toMap(), cachePath(database, modelCachePath));

    const QVariantMap context = normalized.contains(QStringLiteral("context"))
        ? normalized.value(QStringLiteral("context")).toMap()
        : current.value(QStringLiteral("context")).toMap();
    const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
    const QVariantMap personality = normalized.contains(QStringLiteral("personality"))
        ? normalized.value(QStringLiteral("personality")).toMap()
        : current.value(QStringLiteral("personality")).toMap();
    auto keep = [&](const QString &key) {
        return normalized.contains(key) ? normalized.value(key) : current.value(key);
    };

    database
        .prepare(QStringLiteral(
            "UPDATE agents SET name = ?, role = ?, personality = ?, personality_extensions = ?, instructions = ?, "
            "generation_config = ?, context_compiler_id = ?, context_compiler_version = ?, context_compiler_config = ?, "
            "policy_config = ?, definition_format = 2, updated_at = %1 WHERE id = ?"
        ).arg(nowSql))
        .bind(1, keep(QStringLiteral("name")))
        .bind(2, keep(QStringLiteral("role")).toString())
        .bind(3, personality.value(QStringLiteral("text")).toString())
        .bind(4, extensionsJson(personality))
        .bind(5, keep(QStringLiteral("instructions")).toString())
        .bind(
            6,
            toJson(merged(current.value(QStringLiteral("generation")).toMap(), normalized.value(QStringLiteral("generation"))))
        )
        .bind(7, compiler.value(QStringLiteral("id")))
        .bind(8, compiler.value(QStringLiteral("version")))
        .bind(9, toJson(context.value(QStringLiteral("config")).toMap()))
        .bind(10, policyJson(current.value(QStringLiteral("policy")).toMap(), normalized))
        .bind(11, agentId)
        .run();
    writeSkills(database, agentId, normalized);

    AgentVersions::pin(database, agentId);
    const auto agent = agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("The updated Agent could not be loaded."));
    }

    return *agent;
}

QVariantMap duplicateAgent(CoreDatabase &database, const QString &agentId, const QVariantMap &input, const QString &modelCachePath)
{
    requireAgentId(agentId);
    const auto normalized = AgentSchemas::duplicateInput(input);

    if (!normalized) {
        throw CoreError(QStringLiteral("Invalid Agent duplication data."));
    }

    const QVariantMap source = requireAgent(database, agentId);
    // A copy is a new individual: a new id, no conversations, no history.
    // Only the definition travels.
    QVariantMap copy = AgentPortable::definition(source);
    copy.insert(
        QStringLiteral("name"),
        normalized->value(
            QStringLiteral("name"),
            QStringLiteral("%1 Copy").arg(source.value(QStringLiteral("name")).toString())
        )
    );
    if (input.contains(QStringLiteral("generation"))) {
        const QVariantMap checked = normalizedInput({{QStringLiteral("generation"), input.value(QStringLiteral("generation"))}});
        validateGeneration(checked, source.value(QStringLiteral("generation")).toMap(), cachePath(database, modelCachePath));
        copy.insert(QStringLiteral("generation"), merged(source.value(QStringLiteral("generation")).toMap(), checked.value(QStringLiteral("generation"))));
    }

    return insertAgent(database, copy);
}

QVariantMap insertSnapshot(CoreDatabase &database, const QString &agentId, const QVariantMap &definition, const QString &modelCachePath)
{
    requireAgentId(agentId);
    const QVariantMap normalized = normalizedInput(AgentPortable::definition(definition));
    validateContext(normalized);
    // The model was checked where the Agent was saved; a test profile
    // has no model catalog of its own yet.
    Q_UNUSED(modelCachePath);
    if (agentById(database, agentId)) {
        // A fresh test profile seeds its own built-in Agent under the
        // reserved id. Trying the built-in replaces that seed, in the test
        // profile only: the definition becomes exactly the snapshot.
        if (agentId != AgentDefaults::defaultAgentId) {
            throw CoreError(QStringLiteral("This profile already has that Agent."), {{QStringLiteral("code"), QStringLiteral("DUPLICATE")}});
        }
        const QVariantMap context = normalized.contains(QStringLiteral("context")) ? normalized.value(QStringLiteral("context")).toMap() : AgentDefaults::context();
        const QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
        const QVariantMap personality = normalized.value(QStringLiteral("personality")).toMap();
        database
            .prepare(QStringLiteral(
                "UPDATE agents SET name = ?, role = ?, personality = ?, personality_extensions = ?, instructions = ?, "
                "generation_config = ?, context_compiler_id = ?, context_compiler_version = ?, context_compiler_config = ?, "
                "policy_config = ?, definition_format = 2 WHERE id = ?"
            ))
            .bind(1, textOr(normalized.value(QStringLiteral("name")), QStringLiteral("Archivist")))
            .bind(2, normalized.value(QStringLiteral("role")).toString())
            .bind(3, personality.value(QStringLiteral("text")).toString())
            .bind(4, extensionsJson(personality))
            .bind(5, normalized.value(QStringLiteral("instructions")).toString())
            .bind(6, toJson(merged(AgentDefaults::generation(), normalized.value(QStringLiteral("generation")))))
            .bind(7, compiler.value(QStringLiteral("id")))
            .bind(8, compiler.value(QStringLiteral("version")))
            .bind(9, toJson(context.value(QStringLiteral("config")).toMap()))
            .bind(10, policyJson(AgentPolicy::defaults(), normalized))
            .bind(11, agentId)
            .run();
        writeSkills(database, agentId, normalized.contains(QStringLiteral("skills")) ? normalized : QVariantMap{{QStringLiteral("skills"), AgentSchemas::defaultSkills()}});
        AgentVersions::pin(database, agentId);
        return *agentById(database, agentId);
    }
    // The snapshot keeps the original's identity, so a test's record
    // names the individual it tried.
    return insertAgent(database, normalized, agentId);
}

int upgradeLegacyDefinitions(CoreDatabase &database)
{
    const QList<QVariantMap> rows =
        database.prepare(QStringLiteral("SELECT %1 FROM agents WHERE definition_format < 2").arg(agentColumns)).all();
    for (const QVariantMap &row : rows) {
        const bool builtIn = row.value(QStringLiteral("is_built_in")).toInt() == 1;
        const AgentLegacy::Consolidated consolidated = AgentLegacy::consolidate(legacyOf(row), builtIn);
        database
            .prepare(QStringLiteral(
                "UPDATE agents SET role = ?, personality = ?, instructions = ?, legacy_review = ?, definition_format = 2 "
                "WHERE id = ? AND definition_format < 2"
            ))
            .bind(1, consolidated.role)
            .bind(2, consolidated.personality)
            .bind(3, consolidated.instructions)
            .bind(4, toJson(QVariantMap{
                         {QStringLiteral("inheritedDefaults"), consolidated.inheritedDefaults},
                         {QStringLiteral("carried"), consolidated.carried},
                     }))
            .bind(5, row.value(QStringLiteral("id")))
            .run();
    }
    return static_cast<int>(rows.size());
}

QVariantMap archiveAgent(CoreDatabase &database, const QString &agentId)
{
    requireAgentId(agentId);
    const QVariantMap agent = requireAgent(database, agentId);

    if (agent.value(QStringLiteral("isBuiltIn")).toBool()) {
        throw CoreError(QStringLiteral("The built-in Archivist Default Agent cannot be archived."));
    }

    if (!isNullish(agent.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Agent is already archived."));
    }

    const qlonglong assignedChatCount =
        database.prepare(QStringLiteral("SELECT COUNT(DISTINCT chat_id) FROM chat_agents WHERE agent_id = ?"))
            .bind(1, agentId)
            .scalar()
            .toLongLong();

    if (assignedChatCount > 0) {
        throw CoreError(QStringLiteral("This Agent is attached to one or more Chats. Detach it before archiving."));
    }

    if (unfinishedTaskCount(database, agentId) > 0) {
        throw CoreError(QStringLiteral("This Agent has unfinished tasks. Cancel or finish them before archiving."));
    }

    database.prepare(QStringLiteral("UPDATE agents SET archived_at = %1, updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, agentId)
        .run();

    const auto archived = agentById(database, agentId);

    if (!archived) {
        throw CoreError(QStringLiteral("The archived Agent could not be loaded."));
    }

    return *archived;
}

QVariantMap restoreAgent(CoreDatabase &database, const QString &agentId)
{
    requireAgentId(agentId);
    const QVariantMap agent = requireAgent(database, agentId);

    if (isNullish(agent.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Agent is already active."));
    }

    database.prepare(QStringLiteral("UPDATE agents SET archived_at = NULL, updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, agentId)
        .run();

    const auto restored = agentById(database, agentId);

    if (!restored) {
        throw CoreError(QStringLiteral("The restored Agent could not be loaded."));
    }

    return *restored;
}

int deleteAgent(CoreDatabase &database, const QString &agentId)
{
    requireAgentId(agentId);
    const QVariantMap agent = requireAgent(database, agentId);

    if (agent.value(QStringLiteral("isBuiltIn")).toBool() || agentId == AgentDefaults::defaultAgentId) {
        throw CoreError(QStringLiteral("The built-in Archivist Default Agent cannot be deleted."));
    }

    if (unfinishedTaskCount(database, agentId) > 0) {
        throw CoreError(QStringLiteral("This Agent has unfinished tasks. Cancel or finish them before deleting."));
    }

    database
        .prepare(QStringLiteral(
            "INSERT OR IGNORE INTO chat_agents (chat_id, agent_id, position) "
            "SELECT id, ?, 0 FROM chats WHERE agent_id = ?"
        ))
        .bind(1, AgentDefaults::defaultAgentId)
        .bind(2, agentId)
        .run();

    database
        .prepare(QStringLiteral("UPDATE chats SET agent_id = ?, updated_at = %1 WHERE agent_id = ?").arg(nowSql))
        .bind(1, AgentDefaults::defaultAgentId)
        .bind(2, agentId)
        .run();
    const int reassignedChatCount = database.changes();

    database.prepare(QStringLiteral("DELETE FROM agents WHERE id = ?")).bind(1, agentId).run();

    return reassignedChatCount;
}
}
