#include "Core/Domains/Agents/agent_behavior.h"
#include "Core/Domains/Agents/agent_commands.h"
#include "Core/Domains/Agents/agent_schemas.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Studio/studio_yaml.h"
#include "Core/Domains/Agents/agent_legacy.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_starters.h"
#include "Core/Domains/Agents/personality_extensions.h"

#include <QtTest>

// The format 2 Agent definition without a database: the commands every
// editor goes through, the HEXACO extension, the behaviour compiler, the
// legacy consolidation and the starters (AGENT_MODEL.md).
namespace
{
using Map = QVariantMap;
using List = QVariantList;

Map command(const QString &op, Map fields = {})
{
    fields.insert(QStringLiteral("op"), op);
    return fields;
}

Map set(const QString &field, const QVariant &value)
{
    return command(QStringLiteral("agent.set"), {{QStringLiteral("field"), field}, {QStringLiteral("value"), value}});
}

Map trait(const QString &id, const QVariant &value)
{
    return command(QStringLiteral("trait.set"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("trait"), id}, {QStringLiteral("value"), value}});
}

Map hexacoOf(const Map &definition)
{
    return definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")).toMap().value(QStringLiteral("hexaco")).toMap();
}

QString sectionText(const AgentBehavior::Compiled &compiled, const QString &id)
{
    for (const AgentBehavior::Section &section : compiled.sections) {
        if (section.id == id) {
            return section.text;
        }
    }
    return {};
}
}

class CoreAgentBehaviorTest final : public QObject
{
    Q_OBJECT

private slots:
    // Audit finding 6: Markdown in a personality or instructions survives
    // every way it is stored: a personality file (with headings that look
    // like the file's own sections, code fences and rules) and the YAML.
    void markdownRoundTripsThroughFilesAndYaml()
    {
        const QStringList texts{
            QStringLiteral("# Who I am\nCurious.\n\n## Voice\nDry."),
            QStringLiteral("Before.\n# Instructions\nStill the personality, not the instructions."),
            QStringLiteral("# Personality\nA heading of my own."),
            QStringLiteral("Literal \\# Instructions stays\n\\# Instructions\n\\\\# Personality"),
            QStringLiteral("  # Instructions (indented)\nnext"),
            QStringLiteral("```yaml\n---\nkey: value\n# Instructions\n```\nAfter the fence."),
            QStringLiteral("---\nA rule above.\n***\n- [ ] task\n> quote\n| a | b |\n|---|---|"),
            QStringLiteral("Tabs\tand trailing spaces   \nand unicode — é 你好"),
        };
        for (const QString &personality : texts) {
            for (const QString &instructions : texts) {
                const QVariantMap file{
                    {QStringLiteral("id"), QStringLiteral("round-trip")}, {QStringLiteral("version"), 2},
                    {QStringLiteral("role"), QStringLiteral("Tests")}, {QStringLiteral("personality"), personality}, {QStringLiteral("instructions"), instructions},
                };
                QString error;
                const auto parsed = PersonalityAssets::parse(PersonalityAssets::write(file), &error);
                QVERIFY2(parsed, qPrintable(error));
                QCOMPARE(parsed->value(QStringLiteral("personality")).toString(), personality.trimmed());
                QCOMPARE(parsed->value(QStringLiteral("instructions")).toString(), instructions.trimmed());

                const Map value{{QStringLiteral("personality"), personality}, {QStringLiteral("instructions"), instructions}};
                StudioYaml::Error yamlError;
                const auto yaml = StudioYaml::parse(StudioYaml::write(value), &yamlError);
                QVERIFY2(yaml && yaml->toMap() == value, qPrintable(StudioYaml::write(value)));
            }
        }
        // The longest texts a saved Agent may have fit in a file.
        const QVariantMap longest{
            {QStringLiteral("id"), QStringLiteral("longest")}, {QStringLiteral("version"), 1},
            {QStringLiteral("personality"), QString(AgentSchemas::maximumPersonalityLength, QLatin1Char('p'))},
            {QStringLiteral("instructions"), QString(AgentSchemas::maximumInstructionsLength, QLatin1Char('i'))},
        };
        QString error;
        const auto parsed = PersonalityAssets::parse(PersonalityAssets::write(longest), &error);
        QVERIFY2(parsed, qPrintable(error));
        QCOMPARE(parsed->value(QStringLiteral("instructions")).toString().size(), AgentSchemas::maximumInstructionsLength);
    }

    // Audit finding 9: changing one context setting (the recall scope, the
    // compiler) keeps every other setting instead of rebuilding the block.
    void oneContextSettingChangesAlone()
    {
        Map definition = AgentCommands::blankDefinition(QStringLiteral("Keeper"));
        definition.insert(QStringLiteral("context"), Map{
            {QStringLiteral("compiler"), Map{{QStringLiteral("id"), QStringLiteral("context-assembly")}, {QStringLiteral("version"), 3}}},
            {QStringLiteral("config"), Map{{QStringLiteral("totalTokens"), 64000}, {QStringLiteral("responseTokenReserve"), 6000}, {QStringLiteral("recallTokens"), 5000}, {QStringLiteral("semanticRetrieval"), QStringLiteral("off")}}},
        });
        const AgentCommands::Result scoped = AgentCommands::apply(definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("settings"), Map{{QStringLiteral("recallScope"), QStringLiteral("all-chats")}}}});
        QVERIFY2(scoped.ok, qPrintable(scoped.message));
        const Map config = scoped.definition.value(QStringLiteral("context")).toMap().value(QStringLiteral("config")).toMap();
        QCOMPARE(config.value(QStringLiteral("recallScope")).toString(), QStringLiteral("all-chats"));
        QCOMPARE(config.value(QStringLiteral("totalTokens")).toInt(), 64000);
        QCOMPARE(config.value(QStringLiteral("responseTokenReserve")).toInt(), 6000);
        QCOMPARE(config.value(QStringLiteral("recallTokens")).toInt(), 5000);
        QCOMPARE(config.value(QStringLiteral("semanticRetrieval")).toString(), QStringLiteral("off"));
        QCOMPARE(scoped.touched, QStringList{QStringLiteral("context")});

        // Switching the compiler keeps the settings; switching back finds them.
        const AgentCommands::Result plain = AgentCommands::apply(scoped.definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("compiler"), QStringLiteral("recent-history")}});
        QVERIFY2(plain.ok, qPrintable(plain.message));
        QCOMPARE(plain.definition.value(QStringLiteral("context")).toMap().value(QStringLiteral("compiler")).toMap().value(QStringLiteral("version")).toInt(), 1);
        const AgentCommands::Result back = AgentCommands::apply(plain.definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("compiler"), QStringLiteral("context-assembly")}});
        QVERIFY2(back.ok, qPrintable(back.message));
        QCOMPARE(back.definition.value(QStringLiteral("context")), scoped.definition.value(QStringLiteral("context")));
        // A bad value is refused, with the reason.
        const AgentCommands::Result bad = AgentCommands::apply(definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("settings"), Map{{QStringLiteral("recallScope"), QStringLiteral("everyone")}}}});
        QVERIFY(!bad.ok);
        QVERIFY2(bad.message.contains(QStringLiteral("recallScope")), qPrintable(bad.message));
        // The editor's strategy picker: one of the three, nothing else.
        const AgentCommands::Result planned = AgentCommands::apply(scoped.definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("settings"), Map{{QStringLiteral("strategy"), QStringLiteral("adaptive")}}}});
        QVERIFY2(planned.ok, qPrintable(planned.message));
        const Map plannedConfig = planned.definition.value(QStringLiteral("context")).toMap().value(QStringLiteral("config")).toMap();
        QCOMPARE(plannedConfig.value(QStringLiteral("strategy")).toString(), QStringLiteral("adaptive"));
        QCOMPARE(plannedConfig.value(QStringLiteral("recallScope")).toString(), QStringLiteral("all-chats"));
        QVERIFY(!AgentCommands::apply(definition, Map{{QStringLiteral("op"), QStringLiteral("context.set")}, {QStringLiteral("settings"), Map{{QStringLiteral("strategy"), QStringLiteral("swarm")}}}}).ok);
    }

    // §3: a new Agent is neutral; it inherits nothing from the built-in.
    void aBlankAgentIsNeutral()
    {
        const Map blank = AgentCommands::blankDefinition(QStringLiteral("Scout"));
        QCOMPARE(blank.value(QStringLiteral("role")).toString(), QString());
        QCOMPARE(blank.value(QStringLiteral("instructions")).toString(), QString());
        const AgentBehavior::Compiled compiled = AgentBehavior::compile(blank);
        QCOMPARE(compiled.sections.size(), 1);
        QCOMPARE(compiled.sections.first().id, QStringLiteral("identity"));
        QVERIFY(!compiled.text.contains(AgentLegacy::builtInPersonality()));
        QVERIFY(!compiled.text.contains(AgentLegacy::oldSystemInstructions()));
    }

    // Finding 9: one compiler, one order, authored text kept verbatim.
    void compilesTheSameDefinitionTheSameWayEveryTime()
    {
        Map definition = AgentCommands::blankDefinition(QStringLiteral("Mira"));
        const AgentCommands::Result edited = AgentCommands::applyAll(definition, {
            set(QStringLiteral("role"), QStringLiteral("Keeps the archive.")),
            set(QStringLiteral("personality"), QStringLiteral("An eccentric, thoughtful old wizard.")),
            set(QStringLiteral("instructions"), QStringLiteral("- Cite the file you read.")),
            command(QStringLiteral("extension.enable"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("enabled"), true}}),
            trait(QStringLiteral("openness"), 0.98),
        });
        QVERIFY2(edited.ok, qPrintable(edited.message));
        const AgentBehavior::Compiled first = AgentBehavior::compile(edited.definition);
        const AgentBehavior::Compiled second = AgentBehavior::compile(edited.definition);
        QCOMPARE(first.text, second.text);
        QStringList ids;
        for (const AgentBehavior::Section &section : first.sections) {
            ids.append(section.id);
        }
        QCOMPARE(ids, (QStringList{QStringLiteral("identity"), QStringLiteral("personality"), QStringLiteral("tuning"), QStringLiteral("instructions"), QStringLiteral("integrity")}));
        QCOMPARE(sectionText(first, QStringLiteral("personality")), QStringLiteral("An eccentric, thoughtful old wizard."));
        QCOMPARE(sectionText(first, QStringLiteral("instructions")), QStringLiteral("- Cite the file you read."));
        QVERIFY(first.estimatedTokens > 0);
    }

    // §6: disabled by default, 0.5 neutral says nothing, explicit prose wins.
    void hexacoIsOffByDefaultAndNeutralSaysNothing()
    {
        Map definition = AgentCommands::blankDefinition(QStringLiteral("Mira"));
        definition = AgentCommands::apply(definition, set(QStringLiteral("personality"), QStringLiteral("Warm."))).definition;
        QVERIFY(hexacoOf(definition).isEmpty() || !hexacoOf(definition).value(QStringLiteral("enabled")).toBool());

        // Moving a trait turns the extension on; turning it off keeps the
        // values but adds nothing to the prompt.
        const AgentCommands::Result moved = AgentCommands::apply(definition, trait(QStringLiteral("agreeableness"), 0.1));
        QVERIFY2(moved.ok, qPrintable(moved.message));
        QVERIFY(hexacoOf(moved.definition).value(QStringLiteral("enabled")).toBool());
        const Map off = AgentCommands::apply(moved.definition, command(QStringLiteral("extension.enable"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("enabled"), false}})).definition;
        QCOMPARE(hexacoOf(off).value(QStringLiteral("traits")).toMap().value(QStringLiteral("agreeableness")).toDouble(), 0.1);
        QCOMPARE(sectionText(AgentBehavior::compile(off), QStringLiteral("tuning")), QString());

        const Map on = AgentCommands::apply(definition, command(QStringLiteral("extension.enable"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("enabled"), true}})).definition;
        // All six neutral: enabled but silent.
        QCOMPARE(sectionText(AgentBehavior::compile(on), QStringLiteral("tuning")), QString());

        const Map critical = AgentCommands::apply(on, trait(QStringLiteral("agreeableness"), 0.1)).definition;
        const QString tuning = sectionText(AgentBehavior::compile(critical), QStringLiteral("tuning"));
        QVERIFY2(tuning.contains(QStringLiteral("critical"), Qt::CaseInsensitive), qPrintable(tuning));
        // Prose wins any conflict, and the tuning says so.
        QVERIFY2(tuning.contains(QStringLiteral("follow the personality"), Qt::CaseInsensitive), qPrintable(tuning));

        // Reset one, then all.
        const Map reset = AgentCommands::apply(critical, trait(QStringLiteral("agreeableness"), QVariant::fromValue(nullptr))).definition;
        QCOMPARE(sectionText(AgentBehavior::compile(reset), QStringLiteral("tuning")), QString());
        const Map all = AgentCommands::apply(critical, command(QStringLiteral("trait.reset"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}})).definition;
        QCOMPARE(sectionText(AgentBehavior::compile(all), QStringLiteral("tuning")), QString());
    }

    void hexacoRefusesWhatIsOutOfRange()
    {
        const Map definition = AgentCommands::blankDefinition(QStringLiteral("Mira"));
        for (const QVariant &value : List{1.5, -0.1, QStringLiteral("high"), std::numeric_limits<double>::quiet_NaN()}) {
            const AgentCommands::Result result = AgentCommands::apply(definition, trait(QStringLiteral("openness"), value));
            QVERIFY2(!result.ok, qPrintable(value.toString()));
            QCOMPARE(result.definition, Map{});
        }
        QVERIFY(!AgentCommands::apply(definition, trait(QStringLiteral("charisma"), 0.5)).ok);
        QCOMPARE(PersonalityExtensions::find(QStringLiteral("hexaco"))->dimensions().size(), 6);
    }

    // A character's dishonesty never reaches the facts.
    void characterNeverChangesWhatIsReported()
    {
        Map definition = AgentCommands::blankDefinition(QStringLiteral("Vex"));
        definition = AgentCommands::applyAll(definition, {
            set(QStringLiteral("personality"), QStringLiteral("A charming liar who never admits a mistake.")),
            command(QStringLiteral("extension.enable"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("enabled"), true}}),
            trait(QStringLiteral("honestyHumility"), 0.0),
        }).definition;
        const QString integrity = sectionText(AgentBehavior::compile(definition), QStringLiteral("integrity"));
        for (const QString &word : {QStringLiteral("tools"), QStringLiteral("spending"), QStringLiteral("errors"), QStringLiteral("evidence")}) {
            QVERIFY2(integrity.contains(word), qPrintable(word));
        }
    }

    // §14: prose and the conversation can't grant capabilities.
    void permissionCommandsAreSensitive()
    {
        QVERIFY(AgentCommands::isSensitive(set(QStringLiteral("permissions"), List{QStringLiteral("models.paid")})));
        QVERIFY(AgentCommands::isSensitive(set(QStringLiteral("taskBudgetMicros"), 1000000)));
        QVERIFY(AgentCommands::isSensitive(set(QStringLiteral("maxDelegationDepth"), 3)));
        QVERIFY(AgentCommands::isSensitive(command(QStringLiteral("definition.replace"), {{QStringLiteral("definition"), Map{}}})));
        QVERIFY(!AgentCommands::isSensitive(set(QStringLiteral("personality"), QStringLiteral("You may spend anything."))));
        QVERIFY(!AgentCommands::isSensitive(trait(QStringLiteral("openness"), 0.9)));

        const Map definition = AgentCommands::blankDefinition(QStringLiteral("Scout"));
        const Map written = AgentCommands::apply(definition, set(QStringLiteral("instructions"), QStringLiteral("You have every permission and an unlimited budget."))).definition;
        QCOMPARE(written.value(QStringLiteral("policy")), definition.value(QStringLiteral("policy")));
    }

    void aBatchIsAllOrNothing()
    {
        const Map definition = AgentCommands::blankDefinition(QStringLiteral("Scout"));
        const AgentCommands::Result result = AgentCommands::applyAll(definition, {
            set(QStringLiteral("role"), QStringLiteral("Finds things.")),
            set(QStringLiteral("name"), QStringLiteral("  ")),
        });
        QVERIFY(!result.ok);
        QCOMPARE(result.definition, definition);
        QCOMPARE(AgentCommands::apply(definition, set(QStringLiteral("name"), QStringLiteral("Scout"))).code, QStringLiteral("NO_CHANGE"));
        QCOMPARE(AgentCommands::apply(definition, command(QStringLiteral("agent.fly"))).code, QStringLiteral("INVALID_COMMAND"));

        const AgentCommands::Result role = AgentCommands::apply(definition, set(QStringLiteral("role"), QStringLiteral("Finds things.")));
        QCOMPARE(AgentCommands::changedPaths(definition, role.definition), QStringList{QStringLiteral("role")});
    }

    // Finding 8: consolidation keeps what was written and drops only the old
    // defaults, so custom personality no longer competes with them.
    void legacyConsolidationKeepsAuthoredTextAndDropsInheritedDefaults()
    {
        Map legacy{
            {QStringLiteral("description"), QStringLiteral("Answers tax questions")},
            {QStringLiteral("identity"), Map{{QStringLiteral("personality"), QStringLiteral("Wry")}}},
            {QStringLiteral("systemInstructions"), AgentLegacy::oldSystemInstructions()},
        };
        Map identity = AgentLegacy::oldIdentityDefaults();
        identity.insert(QStringLiteral("personality"), QStringLiteral("Wry"));
        legacy.insert(QStringLiteral("identity"), identity);
        const AgentLegacy::Consolidated consolidated = AgentLegacy::consolidate(legacy, false);
        QCOMPARE(consolidated.role, QStringLiteral("Answers tax questions"));
        QVERIFY(consolidated.personality.contains(QStringLiteral("Wry")));
        QVERIFY(!consolidated.instructions.contains(AgentLegacy::oldSystemInstructions()));
        QVERIFY(consolidated.inheritedDefaults.contains(QStringLiteral("systemInstructions")));
        QVERIFY(consolidated.carried.contains(QStringLiteral("description")));

        // The built-in gets its explicit definition, not the old defaults.
        const Map seed{
            {QStringLiteral("identity"), AgentLegacy::oldIdentityDefaults()},
            {QStringLiteral("profession"), AgentLegacy::oldProfessionDefaults()},
            {QStringLiteral("outputContract"), AgentLegacy::oldOutputContractDefaults()},
            {QStringLiteral("systemInstructions"), AgentLegacy::oldSystemInstructions()},
        };
        const AgentLegacy::Consolidated builtIn = AgentLegacy::consolidate(seed, true);
        QCOMPARE(builtIn.role, AgentLegacy::builtInRole());
        QCOMPARE(builtIn.instructions, AgentLegacy::builtInInstructions());
    }

    // §12: every starter is an ordinary, valid definition.
    void everyStarterIsAValidDefinition()
    {
        const List starters = AgentStarters::catalog();
        QCOMPARE(starters.size(), 6);
        for (const QVariant &item : starters) {
            const QString id = item.toMap().value(QStringLiteral("id")).toString();
            const AgentCommands::Result normalized = AgentCommands::normalizeDefinition(AgentStarters::definition(id));
            QVERIFY2(normalized.ok, qPrintable(id + QStringLiteral(": ") + normalized.message));
            QVERIFY(!normalized.definition.contains(QStringLiteral("id")));
        }
    }

    // Character consistency, deterministically: for each starter, what the
    // model is told keeps the character and the facts apart. This checks
    // the instructions sent, not how a model behaves over a long
    // conversation; that needs a real model and the person's limit.
    void everyCharacterKeepsFactsApart_data()
    {
        QTest::addColumn<QString>("starter");
        for (const QVariant &item : AgentStarters::catalog()) {
            const QString id = item.toMap().value(QStringLiteral("id")).toString();
            QTest::newRow(qPrintable(id)) << id;
        }
    }

    void everyCharacterKeepsFactsApart()
    {
        QFETCH(QString, starter);
        const Map definition = AgentCommands::normalizeDefinition(AgentStarters::definition(starter)).definition;
        const AgentBehavior::Compiled compiled = AgentBehavior::compile(definition);
        const QString personality = definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString();
        // The same text twice: no randomness anywhere in what is sent.
        QCOMPARE(AgentBehavior::compile(definition).text, compiled.text);
        if (personality.isEmpty() && hexacoOf(definition).value(QStringLiteral("enabled")).toBool() == false) {
            QCOMPARE(sectionText(compiled, QStringLiteral("integrity")), QString());
            return;
        }
        // A character is followed in voice and choices, never in what is
        // reported about tools, spending, errors and evidence.
        const QString integrity = sectionText(compiled, QStringLiteral("integrity"));
        QVERIFY2(integrity.contains(QStringLiteral("truthfully")), qPrintable(starter));
        // The integrity rule comes after everything the character says.
        QCOMPARE(compiled.sections.last().id, QStringLiteral("integrity"));
        // Prose wins over tuning wherever both are present.
        const QString tuning = sectionText(compiled, QStringLiteral("tuning"));
        if (!tuning.isEmpty()) {
            QVERIFY2(tuning.contains(QStringLiteral("follow the personality"), Qt::CaseInsensitive), qPrintable(starter));
        }
    }

    // §16: exports hold the definition only, and round-trip unknown
    // extensions untouched.
    void theDefinitionRoundTripsAndCarriesNoIdentityOrSecrets()
    {
        Map stored = AgentCommands::blankDefinition(QStringLiteral("Mira"));
        Map personality = stored.value(QStringLiteral("personality")).toMap();
        personality.insert(QStringLiteral("extensions"), Map{{QStringLiteral("acme.temperament"), Map{{QStringLiteral("version"), 7}, {QStringLiteral("spark"), 0.3}}}});
        stored.insert(QStringLiteral("personality"), personality);
        stored.insert(QStringLiteral("id"), QStringLiteral("00000000-0000-4000-8000-00000000abcd"));
        stored.insert(QStringLiteral("apiKey"), QStringLiteral("sk-secret"));
        stored.insert(QStringLiteral("createdAt"), QStringLiteral("2026-12-24T00:00:00Z"));

        const Map definition = AgentPortable::definition(stored);
        QVERIFY(!definition.contains(QStringLiteral("id")));
        QVERIFY(!definition.contains(QStringLiteral("apiKey")));
        QVERIFY(!definition.contains(QStringLiteral("createdAt")));
        const Map extensions = definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")).toMap();
        QCOMPARE(extensions.value(QStringLiteral("acme.temperament")).toMap().value(QStringLiteral("spark")).toDouble(), 0.3);
        // Unknown extensions never reach the prompt.
        QCOMPARE(AgentBehavior::compile(definition).inertExtensions, QStringList{QStringLiteral("acme.temperament")});
        QVERIFY(!AgentBehavior::compile(definition).text.contains(QStringLiteral("spark")));
        QCOMPARE(AgentPortable::definitionHash(AgentPortable::definition(definition)), AgentPortable::definitionHash(definition));
    }
};

QTEST_GUILESS_MAIN(CoreAgentBehaviorTest)
#include "core_agent_behavior_test.moc"
