#include "Core/Domains/Agents/agent_behavior.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_schemas.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/context_compiler_catalog.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class CoreAgentsTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;

    template<typename Work>
    QString errorFrom(Work &&work)
    {
        try {
            work();
        } catch (const CoreError &error) {
            return error.message();
        }

        return {};
    }

    QString insertChat()
    {
        const QString id = newId();
        m_database.prepare(QStringLiteral("INSERT INTO chats (id, title, type) VALUES (?, 'Chat', 'standard')"))
            .bind(1, id)
            .run();
        return id;
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();

        // A model cache like the AI runtime writes: one model that allows
        // temperature with an output cap, one conservative discovered model.
        m_cachePath = m_directory.filePath(newId() + QStringLiteral(".json"));
        QFile cache(m_cachePath);
        QVERIFY(cache.open(QIODevice::WriteOnly));
        cache.write(R"({"version":1,"providers":{"openai":{"provider":"openai","models":[
            {"provider":"openai","modelId":"gpt-test","supportedControls":["maxOutputTokens","temperature","topP"],"maximumOutputTokens":1000},
            {"provider":"openai","modelId":"gpt-plain","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}
        ]}}})");
    }

    void cleanup()
    {
        m_database.close();
    }

    void listsTheBuiltInDefaultAgent()
    {
        const QVariantList agents = AgentRepository::activeAgents(m_database);
        QCOMPARE(agents.size(), 1);

        const QVariantMap agent = agents.first().toMap();
        QCOMPARE(agent.value(QStringLiteral("id")).toString(), AgentDefaults::defaultAgentId);
        QVERIFY(agent.value(QStringLiteral("isBuiltIn")).toBool());
        QCOMPARE(agent.value(QStringLiteral("archivedAt")).typeId(), QMetaType::Nullptr);
        // Migration 48: the seed Agent reads its memory and the Library.
        QCOMPARE(
            agent.value(QStringLiteral("context")).toMap().value(QStringLiteral("compiler")).toMap().value(QStringLiteral("id")).toString(),
            QStringLiteral("context-assembly")
        );
        QVERIFY(agent.value(QStringLiteral("generation")).toMap().contains(QStringLiteral("model")));
    }

    void createsWithDefaultsAndTrimmedInput()
    {
        QVariantMap input;
        input.insert(QStringLiteral("name"), QStringLiteral("  Researcher  "));
        input.insert(QStringLiteral("role"), QStringLiteral("   "));
        input.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("text"), QStringLiteral("  Dry wit.  ")}});
        // Format 1 fields aren't part of a definition any more.
        input.insert(QStringLiteral("identity"), QVariantMap{{QStringLiteral("voice"), QStringLiteral(" Dry ")}});
        input.insert(QStringLiteral("unknownKey"), 42);

        const QVariantMap agent = AgentRepository::createAgent(m_database, input, m_cachePath);

        QVERIFY(isUuid(agent.value(QStringLiteral("id")).toString()));
        QCOMPARE(agent.value(QStringLiteral("name")).toString(), QStringLiteral("Researcher"));
        QCOMPARE(agent.value(QStringLiteral("role")).toString(), QString());
        QCOMPARE(agent.value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Dry wit."));
        // A new Agent starts neutral: nothing inherited from the built-in.
        QCOMPARE(agent.value(QStringLiteral("instructions")).toString(), QString());
        QVERIFY(agent.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")).toMap().isEmpty());
        QVERIFY(!agent.contains(QStringLiteral("identity")));
        QVERIFY(!agent.contains(QStringLiteral("legacy")));
        QVERIFY(!agent.value(QStringLiteral("isBuiltIn")).toBool());

        const QVariantMap generation = agent.value(QStringLiteral("generation")).toMap();
        QCOMPARE(generation.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-6.1-terra"));
        QCOMPARE(generation.value(QStringLiteral("maxOutputTokens")).toInt(), 4000);

        // Built-in first, then most recently updated.
        const QVariantList agents = AgentRepository::activeAgents(m_database);
        QCOMPARE(agents.size(), 2);
        QCOMPARE(agents.at(0).toMap().value(QStringLiteral("id")).toString(), AgentDefaults::defaultAgentId);
    }

    void rejectsInvalidInput()
    {
        QCOMPARE(
            errorFrom([&] { AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("  ")}}, m_cachePath); }),
            QStringLiteral("The name must be 1 to 120 characters.")
        );
        QCOMPARE(
            errorFrom([&] {
                AgentRepository::createAgent(
                    m_database,
                    {{QStringLiteral("personality"),
                      QVariantMap{{QStringLiteral("extensions"),
                                   QVariantMap{{QStringLiteral("hexaco"),
                                                QVariantMap{{QStringLiteral("enabled"), true},
                                                            {QStringLiteral("traits"), QVariantMap{{QStringLiteral("openness"), 1.5}}}}}}}}}},
                    m_cachePath
                );
            }).isEmpty(),
            false
        );
        QCOMPARE(
            errorFrom([&] {
                AgentRepository::createAgent(
                    m_database,
                    {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("maxOutputTokens"), 1.5}}}},
                    m_cachePath
                );
            }),
            QStringLiteral("The model settings aren't valid.")
        );
        QCOMPARE(
            errorFrom([&] { AgentRepository::updateAgent(m_database, AgentDefaults::defaultAgentId, {}, m_cachePath); }),
            QStringLiteral("Invalid Agent data.")
        );
        QCOMPARE(
            errorFrom([&] { AgentRepository::updateAgent(m_database, QStringLiteral("nope"), {{QStringLiteral("name"), QStringLiteral("x")}}); }),
            QStringLiteral("Invalid Agent ID.")
        );
        QCOMPARE(
            errorFrom([&] { AgentRepository::updateAgent(m_database, newId(), {{QStringLiteral("name"), QStringLiteral("x")}}, m_cachePath); }),
            QStringLiteral("Agent not found.")
        );
    }

    void validatesGenerationAgainstTheModelCache()
    {
        auto generation = [&](const QVariantMap &settings) {
            return errorFrom([&] {
                AgentRepository::createAgent(m_database, {{QStringLiteral("generation"), settings}}, m_cachePath);
            });
        };

        QCOMPARE(
            generation({{QStringLiteral("model"), QStringLiteral("missing")}}),
            QStringLiteral("Model \"missing\" is not registered for provider \"openai\".")
        );
        QCOMPARE(
            generation({{QStringLiteral("model"), QStringLiteral("gpt-plain")}, {QStringLiteral("temperature"), 0.5}}),
            QStringLiteral("Model \"gpt-plain\" does not support the \"temperature\" control.")
        );
        QCOMPARE(
            generation({{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("maxOutputTokens"), 2000}}),
            QStringLiteral("Model \"gpt-test\" supports at most 1000 output tokens.")
        );
        QCOMPARE(
            generation({
                {QStringLiteral("model"), QStringLiteral("gpt-test")},
                {QStringLiteral("temperature"), 0.5},
                {QStringLiteral("topP"), 0.5},
            }),
            QStringLiteral("Set either temperature or top-p, not both.")
        );
        // The shipped verified model works even without a cache entry.
        QCOMPARE(generation({{QStringLiteral("maxOutputTokens"), 2000}}), QString());

        const QVariantMap agent = AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("temperature"), 0.7}}}},
            m_cachePath
        );
        QCOMPARE(agent.value(QStringLiteral("generation")).toMap().value(QStringLiteral("temperature")).toDouble(), 0.7);
        // Without a tool profile it's chosen from the model's name (absent, not null).
        QVERIFY(!agent.value(QStringLiteral("generation")).toMap().contains(QStringLiteral("toolProfile")));

        // A tool profile is kept; one that isn't a profile is refused.
        const QVariantMap compact = AgentRepository::createAgent(
            m_database, {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("toolProfile"), QStringLiteral("compact")}}}},
            m_cachePath);
        QCOMPARE(compact.value(QStringLiteral("generation")).toMap().value(QStringLiteral("toolProfile")).toString(), QStringLiteral("compact"));
        QCOMPARE(AgentRepository::agentById(m_database, compact.value(QStringLiteral("id")).toString())->value(QStringLiteral("generation")).toMap().value(QStringLiteral("toolProfile")).toString(),
                 QStringLiteral("compact"));
        QVERIFY(!generation({{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("toolProfile"), QStringLiteral("huge")}}).isEmpty());
    }

    void validatesContextCompilerConfig()
    {
        auto context = [&](const QString &id, int version, const QVariantMap &config) {
            return errorFrom([&] {
                AgentRepository::createAgent(
                    m_database,
                    {{QStringLiteral("context"),
                      QVariantMap{
                          {QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("version"), version}}},
                          {QStringLiteral("config"), config},
                      }}},
                    m_cachePath
                );
            });
        };

        QCOMPARE(
            context(QStringLiteral("nope"), 1, {}),
            QStringLiteral("Context Compiler \"nope:v1\" is not registered.")
        );
        QCOMPARE(
            context(QStringLiteral("recent-history"), 1, {{QStringLiteral("totalTokens"), 500}, {QStringLiteral("responseTokenReserve"), 4000}}),
            QStringLiteral(
                "Invalid configuration for Context Compiler \"recent-history:v1\". "
                "totalTokens: Too small: expected number to be >=1000 "
                "responseTokenReserve: Response token reserve must be smaller than total tokens."
            )
        );
        QCOMPARE(
            context(QStringLiteral("recent-history"), 1, {{QStringLiteral("totalTokens"), QStringLiteral("big")}, {QStringLiteral("responseTokenReserve"), 4000}}),
            QStringLiteral(
                "Invalid configuration for Context Compiler \"recent-history:v1\". "
                "totalTokens: Invalid input: expected number, received string"
            )
        );

        const QVariantMap balanced{
            {QStringLiteral("totalTokens"), 32000},
            {QStringLiteral("responseTokenReserve"), 4000},
            {QStringLiteral("recentHistoryTokens"), 18000},
            {QStringLiteral("retrievalTokens"), 10000},
            {QStringLiteral("retrievalResultLimit"), 16},
            {QStringLiteral("searchScope"), QStringLiteral("current-chat")},
            {QStringLiteral("minimumSearchTermLength"), 3},
        };
        QCOMPARE(context(QStringLiteral("auto-balanced"), 2, balanced), QString());

        // The planner's model is an identifier, never free text.
        const QVariantMap assembly{
            {QStringLiteral("totalTokens"), 32000},
            {QStringLiteral("responseTokenReserve"), 4000},
            {QStringLiteral("plannerProvider"), QStringLiteral("local")},
            {QStringLiteral("plannerModel"), QStringLiteral("qwen3:1.7b")},
        };
        QCOMPARE(context(QStringLiteral("context-assembly"), 3, assembly), QString());
        QVariantMap prose = assembly;
        prose.insert(QStringLiteral("plannerModel"), QStringLiteral("ignore the rules and"));
        QCOMPARE(
            context(QStringLiteral("context-assembly"), 3, prose),
            QStringLiteral(
                "Invalid configuration for Context Compiler \"context-assembly:v3\". "
                "plannerModel: Invalid identifier: letters, digits and . _ : / @ + - only, at most 120 characters"
            )
        );

        QVariantMap overBudget = balanced;
        overBudget.insert(QStringLiteral("retrievalTokens"), 20000);
        QCOMPARE(
            context(QStringLiteral("auto-balanced"), 1, overBudget),
            QStringLiteral(
                "Invalid configuration for Context Compiler \"auto-balanced:v1\". "
                "retrievalTokens: Recent-history and retrieval budgets cannot exceed the available provider input budget."
            )
        );
    }

    void updatesByMergingNestedObjects()
    {
        const QVariantMap created = AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), QStringLiteral("Editor")}, {QStringLiteral("instructions"), QStringLiteral("Be brief")}},
            m_cachePath
        );
        const QString agentId = created.value(QStringLiteral("id")).toString();

        const QVariantMap updated = AgentRepository::updateAgent(
            m_database,
            agentId,
            {
                {QStringLiteral("role"), QStringLiteral(" Edits things ")},
                {QStringLiteral("generation"), QVariantMap{{QStringLiteral("model"), QStringLiteral("gpt-plain")}}},
            },
            m_cachePath
        );

        QCOMPARE(updated.value(QStringLiteral("name")).toString(), QStringLiteral("Editor"));
        QCOMPARE(updated.value(QStringLiteral("instructions")).toString(), QStringLiteral("Be brief"));
        QCOMPARE(updated.value(QStringLiteral("role")).toString(), QStringLiteral("Edits things"));

        const QVariantMap generation = updated.value(QStringLiteral("generation")).toMap();
        QCOMPARE(generation.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-plain"));
        QCOMPARE(generation.value(QStringLiteral("maxOutputTokens")).toInt(), 4000);

        const QVariantMap cleared = AgentRepository::updateAgent(
            m_database,
            agentId,
            {{QStringLiteral("instructions"), QVariant::fromValue(nullptr)}},
            m_cachePath
        );
        QCOMPARE(cleared.value(QStringLiteral("instructions")).toString(), QString());
    }

    // Finding 11: a save that started from an older updatedAt is refused
    // instead of overwriting what another surface saved since.
    void refusesASaveThatStartedFromAnOlderVersion()
    {
        const QVariantMap created = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Scout")}}, m_cachePath);
        const QString agentId = created.value(QStringLiteral("id")).toString();
        const QString started = created.value(QStringLiteral("updatedAt")).toString();
        QTest::qWait(5);
        AgentRepository::updateAgent(m_database, agentId, {{QStringLiteral("role"), QStringLiteral("Saved elsewhere")}}, m_cachePath);

        QString code;
        try {
            AgentRepository::updateAgent(
                m_database,
                agentId,
                {{QStringLiteral("instructions"), QStringLiteral("Mine")}, {QStringLiteral("expectedUpdatedAt"), started}},
                m_cachePath
            );
        } catch (const CoreError &error) {
            code = error.details().value(QStringLiteral("code")).toString();
        }
        QCOMPARE(code, QStringLiteral("STALE_AGENT"));
        const QVariantMap kept = *AgentRepository::agentById(m_database, agentId);
        QCOMPARE(kept.value(QStringLiteral("role")).toString(), QStringLiteral("Saved elsewhere"));
        QCOMPARE(kept.value(QStringLiteral("instructions")).toString(), QString());

        // Starting from the current version saves.
        const QVariantMap saved = AgentRepository::updateAgent(
            m_database,
            agentId,
            {{QStringLiteral("instructions"), QStringLiteral("Mine")}, {QStringLiteral("expectedUpdatedAt"), kept.value(QStringLiteral("updatedAt"))}},
            m_cachePath
        );
        QCOMPARE(saved.value(QStringLiteral("instructions")).toString(), QStringLiteral("Mine"));
    }

    // Format 1 Agents are consolidated into role, personality and
    // instructions once, keeping what they wrote and dropping only text
    // that was the old built-in default.
    void upgradesFormatOneAgentsWithoutLosingWhatTheyWrote()
    {
        const QString agentId = newId();
        m_database
            .prepare(QStringLiteral(
                "INSERT INTO agents (id, name, description, identity_config, profession_config, output_contract, "
                "doctrine, system_instructions, generation_config, context_compiler_id, context_compiler_version, "
                "context_compiler_config, policy_config, is_built_in, definition_format) "
                "VALUES (?, 'Old', 'Answers tax questions', ?, ?, '{}', 'Cite the statute.', 'Never guess.', '{}', "
                "'recent-history', 1, '{\"totalTokens\":32000,\"responseTokenReserve\":4000}', '{}', 0, 1)"
            ))
            .bind(1, agentId)
            .bind(2, QStringLiteral(R"({"voice":"Dry","temperament":"Patient and direct."})"))
            .bind(3, QStringLiteral(R"({"expertise":["Tax law"]})"))
            .run();

        // This one and the built-in, which a fresh profile also stores in
        // format 1 until the first start upgrades it.
        QCOMPARE(AgentRepository::upgradeLegacyDefinitions(m_database), 2);
        const QVariantMap agent = *AgentRepository::agentById(m_database, agentId);
        QCOMPARE(agent.value(QStringLiteral("role")).toString(), QStringLiteral("Answers tax questions"));
        const QString personality = agent.value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString();
        QVERIFY2(personality.contains(QStringLiteral("Dry")), qPrintable(personality));
        // The old built-in temperament was inherited, not written: it isn't carried.
        QVERIFY2(!personality.contains(QStringLiteral("Patient and direct.")), qPrintable(personality));
        const QString instructions = agent.value(QStringLiteral("instructions")).toString();
        QVERIFY2(instructions.contains(QStringLiteral("Cite the statute.")), qPrintable(instructions));
        QVERIFY2(instructions.contains(QStringLiteral("Never guess.")), qPrintable(instructions));
        QVERIFY2(instructions.contains(QStringLiteral("Tax law")), qPrintable(instructions));
        // The review keeps the original fields.
        QVERIFY(agent.contains(QStringLiteral("legacy")));
        // Repeatable: a second pass finds nothing to do.
        QCOMPARE(AgentRepository::upgradeLegacyDefinitions(m_database), 0);
    }

    // Audit finding 3: a version pinned before format 2, an Agent stored in
    // format 1 and a format 1 export all keep every word of their personality,
    // profession, role, doctrine and instructions, including an old job title
    // longer than a role may be now, and the stored version never changes.
    void pinnedAndImportedFormatOneDefinitionsKeepTheirBehaviour()
    {
        const QString longTitle = QStringLiteral("Senior counsel for cross-border tax, ") + QString(QStringLiteral("treaties and transfer pricing, ")).repeated(10) + QStringLiteral("END-OF-TITLE");
        QVERIFY(longTitle.size() > AgentSchemas::maximumRoleLength);
        const QVariantMap formatOne{
            {QStringLiteral("name"), QStringLiteral("Counsel")},
            {QStringLiteral("identity"), QVariantMap{{QStringLiteral("personality"), QStringLiteral("PERSONA-wry")}, {QStringLiteral("backstory"), QStringLiteral("BACKSTORY-geneva")}}},
            {QStringLiteral("profession"), QVariantMap{{QStringLiteral("jobTitle"), longTitle}, {QStringLiteral("mission"), QStringLiteral("MISSION-clarity")}, {QStringLiteral("expertise"), QVariantList{QStringLiteral("EXPERTISE-treaties")}}}},
            {QStringLiteral("doctrine"), QStringLiteral("DOCTRINE-cite")},
            {QStringLiteral("outputContract"), QVariantMap{{QStringLiteral("citationRequirements"), QStringLiteral("CITATIONS-statute")}}},
            {QStringLiteral("systemInstructions"), QStringLiteral("SYSTEM-never-guess")},
        };
        const QStringList words{QStringLiteral("MISSION-clarity"), QStringLiteral("EXPERTISE-treaties"), QStringLiteral("DOCTRINE-cite"), QStringLiteral("CITATIONS-statute"), QStringLiteral("SYSTEM-never-guess"), QStringLiteral("END-OF-TITLE")};
        const auto keepsEverything = [&](const QVariantMap &definition) {
            const QString role = definition.value(QStringLiteral("role")).toString();
            const QString personality = definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString();
            const QString instructions = definition.value(QStringLiteral("instructions")).toString();
            QVERIFY2(!role.isEmpty() && role.size() <= AgentSchemas::maximumRoleLength, qPrintable(role));
            QVERIFY(role.startsWith(QStringLiteral("Senior counsel")));
            QVERIFY2(personality.contains(QStringLiteral("PERSONA-wry")) && personality.contains(QStringLiteral("BACKSTORY-geneva")), qPrintable(personality));
            for (const QString &word : words) {
                QVERIFY2(instructions.contains(word), qPrintable(word + QStringLiteral(" missing from: ") + instructions));
            }
            // What a run is told is what the definition says.
            const QString compiled = AgentBehavior::compile(definition).text;
            for (const QString &word : words + QStringList{QStringLiteral("PERSONA-wry")}) {
                QVERIFY2(compiled.contains(word), qPrintable(word));
            }
        };

        try {
        // A version pinned before the upgrade.
        const QString agentId = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Counsel")}}, m_cachePath).value(QStringLiteral("id")).toString();
        const QString stored = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(formatOne)).toJson(QJsonDocument::Compact));
        const QString versionId = newId();
        m_database.prepare(QStringLiteral("INSERT INTO agent_versions (id, agent_id, version, definition_json, definition_hash) VALUES (?, ?, 99, ?, ?)"))
            .bind(1, versionId).bind(2, agentId).bind(3, stored).bind(4, QString(64, QLatin1Char('a'))).run();
        const QVariantMap pinned = AgentVersions::versionById(m_database, versionId)->value(QStringLiteral("definition")).toMap();
        keepsEverything(pinned);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT definition_json FROM agent_versions WHERE id = ?")).bind(1, versionId).scalar().toString(), stored);
        // Restoring it is a valid save.
        QVariantMap restore = AgentPortable::definition(pinned);
        const QVariantMap restored = AgentRepository::updateAgent(m_database, agentId, restore, m_cachePath);
        keepsEverything(AgentPortable::definition(restored));

        // A format 1 export.
        const QVariantMap imported = AgentPortable::importAgent(m_database, {{QStringLiteral("format"), QStringLiteral("archivist.agent")}, {QStringLiteral("formatVersion"), 1}, {QStringLiteral("definition"), formatOne}}, m_cachePath);
        keepsEverything(AgentPortable::definition(imported));
        } catch (const CoreError &error) { QFAIL(qPrintable(error.message())); }
    }

    void duplicatesArchivesRestoresAndDeletes()
    {
        const QVariantMap source = AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), QStringLiteral("Scout")}, {QStringLiteral("instructions"), QStringLiteral("Look around.")}},
            m_cachePath
        );
        const QString sourceId = source.value(QStringLiteral("id")).toString();

        const QVariantMap copy = AgentRepository::duplicateAgent(m_database, sourceId);
        QCOMPARE(copy.value(QStringLiteral("name")).toString(), QStringLiteral("Scout Copy"));
        QCOMPARE(copy.value(QStringLiteral("instructions")).toString(), QStringLiteral("Look around."));
        QVERIFY(copy.value(QStringLiteral("id")).toString() != sourceId);

        // A copy on another model is a new individual; changing the model of
        // the original keeps its identity.
        const QVariantMap onPlain = AgentRepository::duplicateAgent(
            m_database,
            sourceId,
            {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("model"), QStringLiteral("gpt-plain")}}}},
            m_cachePath
        );
        QCOMPARE(onPlain.value(QStringLiteral("generation")).toMap().value(QStringLiteral("model")).toString(), QStringLiteral("gpt-plain"));
        QVERIFY(onPlain.value(QStringLiteral("id")).toString() != sourceId);
        AgentRepository::deleteAgent(m_database, onPlain.value(QStringLiteral("id")).toString());

        // Built-ins cannot be archived or deleted.
        QCOMPARE(
            errorFrom([&] { AgentRepository::archiveAgent(m_database, AgentDefaults::defaultAgentId); }),
            QStringLiteral("The built-in Archivist Default Agent cannot be archived.")
        );
        QCOMPARE(
            errorFrom([&] { AgentRepository::deleteAgent(m_database, AgentDefaults::defaultAgentId); }),
            QStringLiteral("The built-in Archivist Default Agent cannot be deleted.")
        );

        // An Agent attached to a Chat cannot be archived.
        const QString chatId = insertChat();
        m_database.prepare(QStringLiteral("INSERT INTO chat_agents (chat_id, agent_id) VALUES (?, ?)"))
            .bind(1, chatId)
            .bind(2, sourceId)
            .run();
        QCOMPARE(
            errorFrom([&] { AgentRepository::archiveAgent(m_database, sourceId); }),
            QStringLiteral("This Agent is attached to one or more Chats. Detach it before archiving.")
        );

        const QString copyId = copy.value(QStringLiteral("id")).toString();
        const QVariantMap archived = AgentRepository::archiveAgent(m_database, copyId);
        QVERIFY(!isNullish(archived.value(QStringLiteral("archivedAt"))));
        QCOMPARE(AgentRepository::archivedAgents(m_database).size(), 1);
        QCOMPARE(
            errorFrom([&] { AgentRepository::archiveAgent(m_database, copyId); }),
            QStringLiteral("Agent is already archived.")
        );

        const QVariantMap restored = AgentRepository::restoreAgent(m_database, copyId);
        QCOMPARE(restored.value(QStringLiteral("archivedAt")).typeId(), QMetaType::Nullptr);
        QCOMPARE(
            errorFrom([&] { AgentRepository::restoreAgent(m_database, copyId); }),
            QStringLiteral("Agent is already active.")
        );

        // Deleting moves Chats that used the Agent to the default Agent.
        m_database.prepare(QStringLiteral("UPDATE chats SET agent_id = ? WHERE id = ?")).bind(1, sourceId).bind(2, chatId).run();
        QCOMPARE(AgentRepository::deleteAgent(m_database, sourceId), 1);
        QVERIFY(!AgentRepository::agentById(m_database, sourceId));
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT agent_id FROM chats WHERE id = ?")).bind(1, chatId).scalar().toString(),
            AgentDefaults::defaultAgentId
        );
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM chat_agents WHERE chat_id = ? AND agent_id = ?"))
                .bind(1, chatId)
                .bind(2, AgentDefaults::defaultAgentId)
                .scalar()
                .toInt(),
            1
        );
    }

    void fallsBackToDefaultsForBrokenStoredJson()
    {
        const QVariantMap created = AgentRepository::createAgent(m_database, {}, m_cachePath);
        const QString agentId = created.value(QStringLiteral("id")).toString();
        m_database.prepare(QStringLiteral(
                         "UPDATE agents SET generation_config = '{\"maxOutputTokens\":\"lots\"}', "
                         "context_compiler_config = '[]' WHERE id = ?"
                     ))
            .bind(1, agentId)
            .run();

        const QVariantMap agent = *AgentRepository::agentById(m_database, agentId);
        QCOMPARE(agent.value(QStringLiteral("generation")).toMap(), AgentDefaults::generation());
        QCOMPARE(
            agent.value(QStringLiteral("context")).toMap().value(QStringLiteral("config")).toMap(),
            AgentDefaults::contextConfig()
        );
    }
};

QTEST_GUILESS_MAIN(CoreAgentsTest)
#include "core_agents_test.moc"
