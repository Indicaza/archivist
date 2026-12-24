#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Domains/Studio/studio_document.h"
#include "Core/Domains/Studio/studio_yaml.h"
#include "Core/Support/json_values.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QtTest>

#include <functional>

// The Studio draft (Studio/STUDIO.md): the YAML it is written in, the
// commands that edit it and the validation that says whether it can run.
// Everything here is the same code the graph, the YAML editor, the
// inspector and Archivist's tools go through.
namespace
{
using Map = QVariantMap;
using List = QVariantList;

Map command(const QString &op, const Map &fields = {})
{
    Map out = fields;
    out.insert(QStringLiteral("op"), op);
    return out;
}

// Applies a command that must work and returns the new document.
Map must(const Map &document, const Map &cmd)
{
    const StudioCommands::Result result = StudioCommands::apply(document, cmd);
    if (!result.ok) {
        qFatal("%s refused: %s", qPrintable(cmd.value(QStringLiteral("op")).toString()), qPrintable(result.message));
    }
    return result.document;
}

QString refusal(const Map &document, const Map &cmd)
{
    const StudioCommands::Result result = StudioCommands::apply(document, cmd);
    return result.ok ? QStringLiteral("(accepted)") : result.code;
}

// A department of three: an architect who delegates to a developer whose
// work a reviewer checks.
Map department()
{
    Map document = StudioDocument::blank(QStringLiteral("Software department"));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Architect")}, {QStringLiteral("role"), QStringLiteral("Architect")}}));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Developer")}}));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Reviewer")}}));
    document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
    document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("reviews")}}));
    return document;
}

QStringList errorsOf(const StudioDocument::Validation &validation)
{
    QStringList out;
    for (const QVariant &item : validation.issues) {
        if (item.toMap().value(QStringLiteral("severity")).toString() == QStringLiteral("error")) {
            out.append(item.toMap().value(QStringLiteral("target")).toString() + QStringLiteral(" ") + item.toMap().value(QStringLiteral("message")).toString());
        }
    }
    return out;
}

QString randomWord()
{
    static const QStringList words{QStringLiteral("skeptical"), QStringLiteral("terse"), QStringLiteral("patient"), QStringLiteral("blunt"), QStringLiteral("curious")};
    return words.at(QRandomGenerator::global()->bounded(words.size())) + QString::number(QRandomGenerator::global()->bounded(1000, 9999));
}
}

class CoreStudioTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- YAML ------------------------------------------------------------

    // Audit finding 1: every member has its own identity, whatever the
    // document says. A new member under an old handle, a member unbound from
    // a saved Agent and a pasted YAML that copies identities all get fresh
    // ones, so none of them can open someone else's private conversation.
    void membersNeverShareOrInheritAnIdentity()
    {
        const auto identity = [](const Map &document, const QString &id) { return StudioCommands::identityOf(document, id); };
        const auto withMember = [](Map document, const QString &id, const std::function<void(Map &)> &change) {
            Map harness = document.value(QStringLiteral("harness")).toMap();
            List members = harness.value(QStringLiteral("members")).toList();
            for (QVariant &item : members) {
                Map member = item.toMap();
                if (member.value(QStringLiteral("id")).toString() == id) {
                    change(member);
                    item = member;
                }
            }
            harness.insert(QStringLiteral("members"), members);
            document.insert(QStringLiteral("harness"), harness);
            return document;
        };
        const Map document = department();
        const QString reviewer = identity(document, QStringLiteral("reviewer"));
        const QString developer = identity(document, QStringLiteral("developer"));
        QVERIFY(reviewer.startsWith(QStringLiteral("member:")));
        QVERIFY(reviewer != developer);

        // Removed, then someone new under the same handle.
        Map replaced = must(document, command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("reviewer")}}));
        replaced = must(replaced, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Reviewer")}}));
        QVERIFY(StudioDocument::memberIds(replaced).contains(QStringLiteral("reviewer")));
        QVERIFY(identity(replaced, QStringLiteral("reviewer")) != reviewer);
        // An edit keeps it.
        const Map edited = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Checks")}}));
        QCOMPARE(identity(edited, QStringLiteral("reviewer")), reviewer);

        // A pasted document that gives the reviewer the developer's identity,
        // or a saved Agent's, doesn't get it.
        const QString agentId = QStringLiteral("0f428e2e-c741-4142-b3c0-ee1ab7172cb8");
        Map forged = document;
        Map identities = forged.value(QStringLiteral("identities")).toMap();
        identities.insert(QStringLiteral("reviewer"), developer);
        identities.insert(QStringLiteral("architect"), agentId);
        forged.insert(QStringLiteral("identities"), identities);
        const Map pasted = must(document, command(QStringLiteral("document.replace"), {{QStringLiteral("document"), forged}}));
        QCOMPARE(identity(pasted, QStringLiteral("developer")), developer);
        QVERIFY(identity(pasted, QStringLiteral("reviewer")) != developer);
        QVERIFY(identity(pasted, QStringLiteral("architect")) != agentId);
        QVERIFY(identity(pasted, QStringLiteral("architect")).startsWith(QStringLiteral("member:")));

        // Bound, a member is the saved Agent; unbound again, it is someone
        // new and never keeps the Agent's identity.
        const Map bound = must(document, command(QStringLiteral("document.replace"), {{QStringLiteral("document"),
            withMember(document, QStringLiteral("reviewer"), [&](Map &member) { member.insert(QStringLiteral("agentId"), agentId); })}}));
        QCOMPARE(identity(bound, QStringLiteral("reviewer")), agentId);
        const Map unbound = must(bound, command(QStringLiteral("document.replace"), {{QStringLiteral("document"),
            withMember(bound, QStringLiteral("reviewer"), [](Map &member) { member.remove(QStringLiteral("agentId")); })}}));
        QVERIFY(identity(unbound, QStringLiteral("reviewer")) != agentId);
        QVERIFY(identity(unbound, QStringLiteral("reviewer")).startsWith(QStringLiteral("member:")));

        // One saved Agent can't be two members.
        Map twice = withMember(bound, QStringLiteral("developer"), [&](Map &member) { member.insert(QStringLiteral("agentId"), agentId); });
        QCOMPARE(refusal(bound, command(QStringLiteral("document.replace"), {{QStringLiteral("document"), twice}})), QStringLiteral("INVALID_COMMAND"));
    }

    void yamlReadsWhatPeopleWrite()
    {
        const QString text = QStringLiteral(
            "# A comment\n"
            "id: review-loop   # trailing comment\n"
            "revision: 3\n"
            "ratio: 0.5\n"
            "paid: true\n"
            "nothing: ~\n"
            "empty:\n"
            "quoted: \"a: b # not a comment\\n\"\n"
            "single: 'it''s'\n"
            "url: http://example.com/a#b\n"
            "permissions: [library.read, \"models.paid\"]\n"
            "limits: {budgetMicros: 500000, maxTasks: 8}\n"
            "members:\n"
            "  - id: lead\n"
            "    engine:\n"
            "      provider: openai\n"
            "    memory: { libraries: [workspace] }\n"
            "  - id: worker\n"
            "connections:\n"
            "- from: lead\n"
            "  to: worker\n"
            "text: |\n"
            "  You review.\n"
            "\n"
            "  - Judge the result.\n"
            "folded: >-\n"
            "  one\n"
            "  two\n"
            "\n"
            "  three\n"
            "nested:\n"
            "  - - a\n"
            "    - b\n"
            "  -\n"
            "    - c\n");
        StudioYaml::Error error;
        const auto parsed = StudioYaml::parse(text, &error);
        QVERIFY2(parsed.has_value(), qPrintable(QStringLiteral("line %1: %2").arg(error.line).arg(error.message)));
        const Map map = parsed->toMap();
        QCOMPARE(map.value(QStringLiteral("id")).toString(), QStringLiteral("review-loop"));
        QCOMPARE(map.value(QStringLiteral("revision")).typeId(), int(QMetaType::LongLong));
        QCOMPARE(map.value(QStringLiteral("revision")).toInt(), 3);
        QCOMPARE(map.value(QStringLiteral("ratio")).toDouble(), 0.5);
        QCOMPARE(map.value(QStringLiteral("paid")).typeId(), int(QMetaType::Bool));
        QCOMPARE(map.value(QStringLiteral("nothing")).typeId(), int(QMetaType::Nullptr));
        QCOMPARE(map.value(QStringLiteral("empty")).typeId(), int(QMetaType::Nullptr));
        QCOMPARE(map.value(QStringLiteral("quoted")).toString(), QStringLiteral("a: b # not a comment\n"));
        QCOMPARE(map.value(QStringLiteral("single")).toString(), QStringLiteral("it's"));
        QCOMPARE(map.value(QStringLiteral("url")).toString(), QStringLiteral("http://example.com/a#b"));
        QCOMPARE(map.value(QStringLiteral("permissions")).toList(), (List{QStringLiteral("library.read"), QStringLiteral("models.paid")}));
        QCOMPARE(map.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toInt(), 500000);
        const List members = map.value(QStringLiteral("members")).toList();
        QCOMPARE(members.size(), 2);
        QCOMPARE(members.at(0).toMap().value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString(), QStringLiteral("openai"));
        QCOMPARE(members.at(0).toMap().value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")).toList(), List{QStringLiteral("workspace")});
        QCOMPARE(members.at(1).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("worker"));
        QCOMPARE(map.value(QStringLiteral("connections")).toList().at(0).toMap().value(QStringLiteral("to")).toString(), QStringLiteral("worker"));
        QCOMPARE(map.value(QStringLiteral("text")).toString(), QStringLiteral("You review.\n\n- Judge the result.\n"));
        QCOMPARE(map.value(QStringLiteral("folded")).toString(), QStringLiteral("one two\nthree"));
        QCOMPARE(map.value(QStringLiteral("nested")).toList(), (List{List{QStringLiteral("a"), QStringLiteral("b")}, List{QStringLiteral("c")}}));
    }

    void yamlErrorsSayWhere_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("line");
        QTest::addColumn<QString>("needle");
        QTest::newRow("tab") << QStringLiteral("a:\n\tb: 1\n") << 2 << QStringLiteral("spaces, not tabs");
        QTest::newRow("duplicate key") << QStringLiteral("a: 1\nb: 2\na: 3\n") << 3 << QStringLiteral("set twice");
        QTest::newRow("unclosed quote") << QStringLiteral("a: \"oops\n") << 1 << QStringLiteral("never closed");
        QTest::newRow("unclosed list") << QStringLiteral("a: [1, 2\n") << 1 << QStringLiteral("never closed");
        QTest::newRow("anchor") << QStringLiteral("a: &x 1\n") << 1 << QStringLiteral("Anchors");
        QTest::newRow("not a pair") << QStringLiteral("a: 1\njust words\n") << 2 << QStringLiteral("key: value");
        QTest::newRow("over-indented") << QStringLiteral("a: 1\n   b: 2\n") << 2 << QStringLiteral("indented further");
        QTest::newRow("second document") << QStringLiteral("a: 1\n---\nb: 2\n") << 2 << QStringLiteral("One document");
        QTest::newRow("list after keys") << QStringLiteral("a: 1\n- b\n") << 2 << QStringLiteral("list item");
    }

    void yamlErrorsSayWhere()
    {
        QFETCH(QString, text);
        QFETCH(int, line);
        QFETCH(QString, needle);
        StudioYaml::Error error;
        QVERIFY(!StudioYaml::parse(text, &error).has_value());
        QCOMPARE(error.line, line);
        QVERIFY2(error.message.contains(needle), qPrintable(error.message));
    }

    // Whatever text a field holds, writing it and reading it back gives the
    // same text: the YAML view can never corrupt a prompt.
    void yamlRoundTripsAwkwardText()
    {
        const QStringList samples{
            QStringLiteral("plain"), QStringLiteral(""), QStringLiteral(" leading"), QStringLiteral("trailing "), QStringLiteral("true"), QStringLiteral("null"),
            QStringLiteral("123"), QStringLiteral("1.5e3"), QStringLiteral("- dash"), QStringLiteral("key: value"), QStringLiteral("has # hash"), QStringLiteral("#start"),
            QStringLiteral("quote \" and \\ slash"), QStringLiteral("it's"), QStringLiteral("line one\nline two"), QStringLiteral("ends with break\n"),
            QStringLiteral("two breaks\n\n"), QStringLiteral("\nstarts with break"), QStringLiteral("  indented first\nsecond"), QStringLiteral("tab\there"),
            QStringLiteral("trailing space \nnext"), QStringLiteral("[bracket]"), QStringLiteral("{brace}"), QStringLiteral("a, b"), QStringLiteral("@mention"),
            QStringLiteral("unicode — é 你好"), QStringLiteral("para one\n\npara two\n  - bullet\n"), QStringLiteral("~"), QStringLiteral("|"), QStringLiteral(">"),
            QStringLiteral("colon at end:"), QStringLiteral("%percent"), QStringLiteral("*star"), QStringLiteral("&and"), QStringLiteral("!bang"),
        };
        for (const QString &sample : samples) {
            const Map value{{QStringLiteral("text"), sample}, {QStringLiteral("list"), List{sample, QStringLiteral("x")}}, {QStringLiteral("inner"), List{Map{{QStringLiteral("deep"), sample}}}}};
            const QString written = StudioYaml::write(value);
            StudioYaml::Error error;
            const auto parsed = StudioYaml::parse(written, &error);
            QVERIFY2(parsed.has_value(), qPrintable(QStringLiteral("%1\n--- line %2: %3").arg(written).arg(error.line).arg(error.message)));
            QVERIFY2(parsed->toMap() == value, qPrintable(QStringLiteral("sample %1 came back different:\n%2").arg(QString::fromUtf8(JsonValues::toJson(sample)), written)));
        }
    }

    void yamlWritesKeysInTheGivenOrder()
    {
        const QString written = StudioYaml::write(Map{{QStringLiteral("zeta"), 1}, {QStringLiteral("alpha"), 2}, {QStringLiteral("id"), QStringLiteral("x")}}, {QStringLiteral("id"), QStringLiteral("zeta")});
        QCOMPARE(written, QStringLiteral("id: x\nzeta: 1\nalpha: 2\n"));
    }

    // ---- the shipped harness ----------------------------------------------

    // The example harness in agents/ becomes a document that validates,
    // survives YAML both ways, and hands the runtime exactly the spec the
    // file itself produces.
    void shippedHarnessRoundTrips()
    {
        const QString root = QStringLiteral(ARCHIVIST_TEST_REPOSITORY_ROOT);
        QFile file(QDir(root).filePath(QStringLiteral("agents/harnesses/three-agent-review.json")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const Map harness = QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
        QString error;
        const auto document = StudioDocument::fromHarnessFile(harness, QDir(root).filePath(QStringLiteral("agents/personalities")), &error);
        QVERIFY2(document.has_value(), qPrintable(error));

        const StudioDocument::Validation validation = StudioDocument::validate(*document);
        QVERIFY2(validation.executable, qPrintable(errorsOf(validation).join(QStringLiteral("; "))));
        const auto direct = HarnessSpec::parse(harness, &error);
        QVERIFY2(direct.has_value(), qPrintable(error));
        QCOMPARE(validation.spec.value(QStringLiteral("specHash")), direct->value(QStringLiteral("specHash")));

        const QString yaml = StudioDocument::toYaml(*document);
        StudioYaml::Error yamlError;
        const auto reread = StudioDocument::fromYaml(yaml, *document, &yamlError);
        QVERIFY2(reread.has_value(), qPrintable(yamlError.message));
        QCOMPARE(StudioDocument::definitionHash(*reread), StudioDocument::definitionHash(*document));
        QCOMPARE(StudioDocument::validate(*reread).spec.value(QStringLiteral("specHash")), direct->value(QStringLiteral("specHash")));
        // Credentials have no place in a definition.
        QVERIFY(!yaml.contains(QStringLiteral("apiKey"), Qt::CaseInsensitive));
        QVERIFY(!yaml.contains(QStringLiteral("sk-")));

        // Every agent got a place, and the personalities are real assets.
        const Map graph = StudioDocument::graph(*document, validation);
        QCOMPARE(graph.value(QStringLiteral("nodes")).toList().size(), 3);
        QCOMPARE(graph.value(QStringLiteral("edges")).toList().size(), 2);
        for (const QVariant &node : graph.value(QStringLiteral("nodes")).toList()) {
            QVERIFY(node.toMap().value(QStringLiteral("placed")).toBool());
        }
        QCOMPARE(StudioDocument::personalityFiles(*document).size(), 3);
    }

    // ---- building ---------------------------------------------------------

    void aDepartmentBuiltByCommandsCanRun()
    {
        const Map document = department();
        const StudioDocument::Validation validation = StudioDocument::validate(document);
        QVERIFY2(validation.executable, qPrintable(errorsOf(validation).join(QStringLiteral("; "))));
        QCOMPARE(validation.spec.value(QStringLiteral("coordinator")).toString(), QStringLiteral("architect"));
        // Drawing a delegates relationship is what allows delegating.
        QVERIFY(StudioDocument::member(document, QStringLiteral("architect")).value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("tasks.delegate")));
        QVERIFY(!StudioDocument::member(document, QStringLiteral("developer")).value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("tasks.delegate")));
        // Three distinct places.
        const List nodes = StudioDocument::graph(document, validation).value(QStringLiteral("nodes")).toList();
        QSet<QString> places;
        for (const QVariant &node : nodes) {
            places.insert(QStringLiteral("%1,%2").arg(node.toMap().value(QStringLiteral("x")).toDouble()).arg(node.toMap().value(QStringLiteral("y")).toDouble()));
        }
        QCOMPARE(places.size(), 3);
    }

    void idsStayUniqueAndReadable()
    {
        Map document = StudioDocument::blank(QStringLiteral("Team"));
        document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Senior Reviewer!")}}));
        document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Senior Reviewer")}}));
        QCOMPARE(StudioDocument::memberIds(document), (QStringList{QStringLiteral("senior-reviewer"), QStringLiteral("senior-reviewer-2")}));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("X")}, {QStringLiteral("id"), QStringLiteral("senior-reviewer")}})), QStringLiteral("DUPLICATE"));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("X")}, {QStringLiteral("id"), QStringLiteral("Bad Id")}})), QStringLiteral("INVALID_COMMAND"));
    }

    void renamingAnAgentFollowsEveryReference()
    {
        Map document = department();
        document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("Calm and thorough.")}}));
        document = must(document, command(QStringLiteral("variant.save"), {{QStringLiteral("target"), QStringLiteral("@developer.personality")}, {QStringLiteral("name"), QStringLiteral("Original")}}));
        const Map before = document;
        document = must(document, command(QStringLiteral("agent.rename"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("newId"), QStringLiteral("engineer")}}));
        QVERIFY(StudioDocument::validate(document).executable);
        QStringList connectionIds;
        for (const QVariant &item : StudioDocument::connections(document)) {
            connectionIds.append(item.toMap().value(QStringLiteral("id")).toString());
        }
        QCOMPARE(connectionIds, (QStringList{QStringLiteral("architect->engineer:delegates"), QStringLiteral("reviewer->engineer:reviews")}));
        QCOMPARE(StudioDocument::variantsOf(document, QStringLiteral("engineer"), QStringLiteral("personality")).size(), 1);
        QCOMPARE(StudioDocument::fieldText(document, QStringLiteral("engineer"), QStringLiteral("personality")), StudioDocument::fieldText(before, QStringLiteral("developer"), QStringLiteral("personality")));
        QVERIFY(document.value(QStringLiteral("presentation")).toMap().value(QStringLiteral("nodes")).toMap().contains(QStringLiteral("engineer")));
        QVERIFY(!StudioDocument::toYaml(document, true).contains(QStringLiteral("developer:")));
    }

    void removingAnAgentTakesItsRelationshipsWithIt()
    {
        Map document = department();
        document = must(document, command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("developer")}}));
        QCOMPARE(StudioDocument::memberIds(document), (QStringList{QStringLiteral("architect"), QStringLiteral("reviewer")}));
        QVERIFY(StudioDocument::connections(document).isEmpty());
        QVERIFY(!document.value(QStringLiteral("personalities")).toMap().contains(QStringLiteral("developer")));
        // Removing the coordinator hands the role on instead of leaving none.
        document = must(document, command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("architect")}}));
        QCOMPARE(document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("coordinator")).toString(), QStringLiteral("reviewer"));
    }

    // ---- what can't run ---------------------------------------------------

    // Each mistake is reported on the agent or relationship to fix, in the
    // runtime's own words, and the draft is kept either way.
    void invalidConfigurationsAreExplainedNotDestroyed_data()
    {
        QTest::addColumn<Map>("cmd");
        QTest::addColumn<QString>("target");
        QTest::addColumn<QString>("needle");
        QTest::newRow("paid engine without permission")
            << command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("field"), QStringLiteral("permissions")}, {QStringLiteral("value"), List{}}})
            << QStringLiteral("@developer.tools") << QStringLiteral("models.paid");
        QTest::newRow("unknown provider")
            << command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("provider")}, {QStringLiteral("value"), QStringLiteral("nonesuch")}})
            << QStringLiteral("@reviewer.engine") << QStringLiteral("nknown provider");
        QTest::newRow("delegating to the coordinator")
            << command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("developer")}, {QStringLiteral("to"), QStringLiteral("architect")}, {QStringLiteral("kind"), QStringLiteral("delegates")}})
            << QStringLiteral("@developer->architect:delegates") << QStringLiteral("coordinator");
        QTest::newRow("a second reviewer")
            << command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("reviews")}})
            << QString() << QStringLiteral("reviewer");
        QTest::newRow("widening by delegation")
            << command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("field"), QStringLiteral("permissions")}, {QStringLiteral("value"), List{QStringLiteral("models.paid"), QStringLiteral("library.propose_edits")}}})
            << QString() << QStringLiteral("widen");
    }

    void invalidConfigurationsAreExplainedNotDestroyed()
    {
        QFETCH(Map, cmd);
        QFETCH(QString, target);
        QFETCH(QString, needle);
        const Map valid = department();
        const StudioCommands::Result result = StudioCommands::apply(valid, cmd);
        QVERIFY2(result.ok, qPrintable(result.message));
        const StudioDocument::Validation validation = StudioDocument::validate(result.document);
        QVERIFY(!validation.executable);
        QVERIFY(validation.spec.isEmpty());
        const QStringList errors = errorsOf(validation);
        QCOMPARE(errors.size(), 1);
        if (!target.isEmpty()) {
            QVERIFY2(errors.first().startsWith(target + QLatin1Char(' ')), qPrintable(errors.first()));
        }
        QVERIFY2(errors.first().contains(needle), qPrintable(errors.first()));
        // Nothing was lost: every agent and its text are still there.
        QCOMPARE(StudioDocument::memberIds(result.document), StudioDocument::memberIds(valid));
        QCOMPARE(result.document.value(QStringLiteral("personalities")), valid.value(QStringLiteral("personalities")));
    }

    void delegationLoopsAreRefusedByTheRuntimeRules()
    {
        Map document = department();
        document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("developer")}, {QStringLiteral("to"), QStringLiteral("reviewer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
        document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
        const StudioDocument::Validation validation = StudioDocument::validate(document);
        QVERIFY(!validation.executable);
        QVERIFY(validation.spec.isEmpty());
        QVERIFY(!errorsOf(validation).isEmpty());
        QCOMPARE(StudioDocument::memberIds(document).size(), 3);
    }

    // informs is reserved by the runtime. Studio lets a person draw it, keeps
    // it out of what runs, and says so; it never sneaks into the harness.
    void unsupportedRelationshipsAreSketchesThatNeverRun()
    {
        Map document = department();
        const StudioCommands::Result added = StudioCommands::apply(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("architect")}, {QStringLiteral("kind"), QStringLiteral("informs")}}));
        QVERIFY2(added.ok, qPrintable(added.message));
        document = added.document;
        const StudioDocument::Validation validation = StudioDocument::validate(document);
        QVERIFY(validation.executable);
        QCOMPARE(validation.spec.value(QStringLiteral("connections")).toList().size(), 2);
        for (const QVariant &connection : validation.spec.value(QStringLiteral("connections")).toList()) {
            QVERIFY(connection.toMap().value(QStringLiteral("kind")).toString() != QStringLiteral("informs"));
        }
        bool noted = false;
        for (const QVariant &item : validation.issues) {
            const Map entry = item.toMap();
            noted = noted || (entry.value(QStringLiteral("target")).toString() == QStringLiteral("@reviewer->architect:informs")
                              && entry.value(QStringLiteral("severity")).toString() == QStringLiteral("note")
                              && entry.value(QStringLiteral("message")).toString().contains(QStringLiteral("only a note")));
        }
        QVERIFY(noted);
        const List edges = StudioDocument::graph(document, validation).value(QStringLiteral("edges")).toList();
        QCOMPARE(edges.size(), 3);
        QCOMPARE(edges.last().toMap().value(QStringLiteral("executable")).toBool(), false);
        // A sketch has no runtime settings to pretend with.
        QCOMPARE(refusal(document, command(QStringLiteral("connection.set"), {{QStringLiteral("connection"), QStringLiteral("@reviewer->architect:informs")}, {QStringLiteral("field"), QStringLiteral("maxRounds")}, {QStringLiteral("value"), 2}})), QStringLiteral("INVALID_COMMAND"));
        // Typed straight into the harness, informs is refused by the runtime's parser.
        Map harness = document.value(QStringLiteral("harness")).toMap();
        List connections = harness.value(QStringLiteral("connections")).toList();
        connections.append(Map{{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("architect")}, {QStringLiteral("kind"), QStringLiteral("informs")}});
        harness.insert(QStringLiteral("connections"), connections);
        Map typed = document;
        typed.insert(QStringLiteral("harness"), harness);
        QVERIFY(!StudioDocument::validate(typed).executable);
        // Making it a real relationship moves it into the harness.
        document = must(document, command(QStringLiteral("connection.set"), {{QStringLiteral("connection"), QStringLiteral("@reviewer->architect:informs")}, {QStringLiteral("field"), QStringLiteral("kind")}, {QStringLiteral("value"), QStringLiteral("delegates")}}));
        QVERIFY(document.value(QStringLiteral("sketch")).toMap().value(QStringLiteral("connections")).toList().isEmpty());
        QCOMPARE(document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("connections")).toList().size(), 3);
    }

    void commandsRefuseWithoutChangingAnything()
    {
        const Map document = department();
        QCOMPARE(refusal(document, command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("nobody")}})), QStringLiteral("NOT_FOUND"));
        QCOMPARE(refusal(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("architect")}, {QStringLiteral("kind"), QStringLiteral("delegates")}})), QStringLiteral("INVALID_COMMAND"));
        QCOMPARE(refusal(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}})), QStringLiteral("DUPLICATE"));
        QCOMPARE(refusal(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("commands")}})), QStringLiteral("INVALID_COMMAND"));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("permissions")}, {QStringLiteral("value"), List{QStringLiteral("root.everything")}}})), QStringLiteral("INVALID_COMMAND"));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("name")}, {QStringLiteral("value"), QStringLiteral("  ")}})), QStringLiteral("INVALID_COMMAND"));
        // A blank personality is allowed (Agents start neutral), so blanking
        // one that is already blank changes nothing.
        QCOMPARE(refusal(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("  ")}})), QStringLiteral("NO_CHANGE"));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("libraries")}, {QStringLiteral("value"), List{QStringLiteral("undeclared")}}})), QStringLiteral("NOT_FOUND"));
        QCOMPARE(refusal(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("name")}, {QStringLiteral("value"), QStringLiteral("Reviewer")}})), QStringLiteral("NO_CHANGE"));
        QCOMPARE(refusal(document, command(QStringLiteral("fly.away"))), QStringLiteral("INVALID_COMMAND"));
    }

    // ---- memory scopes ----------------------------------------------------

    void memoryScopesComeWithThePermissionToRead()
    {
        Map document = department();
        document = must(document, command(QStringLiteral("library.add"), {{QStringLiteral("scope"), QStringLiteral("workspace")}, {QStringLiteral("description"), QStringLiteral("The project")}}));
        for (const QString &id : {QStringLiteral("architect"), QStringLiteral("developer")}) {
            document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), id}, {QStringLiteral("field"), QStringLiteral("libraries")}, {QStringLiteral("value"), List{QStringLiteral("workspace")}}}));
        }
        const StudioDocument::Validation validation = StudioDocument::validate(document);
        QVERIFY2(validation.executable, qPrintable(errorsOf(validation).join(QStringLiteral("; "))));
        QVERIFY(StudioDocument::member(document, QStringLiteral("developer")).value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("library.read")));
        document = must(document, command(QStringLiteral("library.remove"), {{QStringLiteral("scope"), QStringLiteral("workspace")}}));
        QVERIFY(!StudioDocument::member(document, QStringLiteral("developer")).contains(QStringLiteral("memory")));
        QVERIFY(StudioDocument::validate(document).executable);
    }

    // ---- variants ---------------------------------------------------------

    void variantsSwitchWithoutLosingText()
    {
        const QString skeptical = QStringLiteral("You are %1. Doubt every claim until you have read its source.").arg(randomWord());
        const QString concise = QStringLiteral("You are %1. Answer in one line.").arg(randomWord());
        Map document = department();
        const QString original = StudioDocument::fieldText(document, QStringLiteral("reviewer"), QStringLiteral("personality"));

        document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), skeptical}}));
        document = must(document, command(QStringLiteral("variant.save"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("Skeptical")}}));
        document = must(document, command(QStringLiteral("variant.save"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("Concise")}, {QStringLiteral("value"), concise}}));

        List variants = StudioDocument::variantsOf(document, QStringLiteral("reviewer"), QStringLiteral("personality"));
        QCOMPARE(variants.size(), 2);
        QCOMPARE(variants.at(0).toMap().value(QStringLiteral("active")).toBool(), true);
        QCOMPARE(variants.at(1).toMap().value(QStringLiteral("active")).toBool(), false);

        document = must(document, command(QStringLiteral("variant.use"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("concise")}}));
        QCOMPARE(StudioDocument::fieldText(document, QStringLiteral("reviewer"), QStringLiteral("personality")), concise);
        QCOMPARE(StudioDocument::variantsOf(document, QStringLiteral("reviewer"), QStringLiteral("personality")).size(), 2);
        QVERIFY(StudioDocument::validate(document).executable);

        // Text that no variant holds is kept when switching away from it.
        const QString scratch = QStringLiteral("Unsaved thought %1").arg(randomWord());
        document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), scratch}}));
        document = must(document, command(QStringLiteral("variant.use"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("Skeptical")}}));
        QCOMPARE(StudioDocument::fieldText(document, QStringLiteral("reviewer"), QStringLiteral("personality")), skeptical);
        variants = StudioDocument::variantsOf(document, QStringLiteral("reviewer"), QStringLiteral("personality"));
        QCOMPARE(variants.size(), 3);
        QCOMPARE(variants.last().toMap().value(QStringLiteral("value")).toString(), scratch);

        QCOMPARE(refusal(document, command(QStringLiteral("variant.use"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("Skeptical")}})), QStringLiteral("NO_CHANGE"));
        QCOMPARE(refusal(document, command(QStringLiteral("variant.use"), {{QStringLiteral("target"), QStringLiteral("@reviewer.personality")}, {QStringLiteral("name"), QStringLiteral("Missing")}})), QStringLiteral("NOT_FOUND"));
        QCOMPARE(refusal(document, command(QStringLiteral("variant.save"), {{QStringLiteral("target"), QStringLiteral("@reviewer.engine")}, {QStringLiteral("name"), QStringLiteral("X")}})), QStringLiteral("INVALID_COMMAND"));
        Q_UNUSED(original)

        // Variants travel with the definition.
        StudioYaml::Error error;
        const auto reread = StudioDocument::fromYaml(StudioDocument::toYaml(document), document, &error);
        QVERIFY2(reread.has_value(), qPrintable(error.message));
        QCOMPARE(StudioDocument::variantsOf(*reread, QStringLiteral("reviewer"), QStringLiteral("personality")), variants);
    }

    // ---- presentation -----------------------------------------------------

    // Where an agent is drawn is not part of what runs.
    void movingAgentsNeverChangesTheDefinition()
    {
        const Map document = department();
        const QString hash = StudioDocument::definitionHash(document);
        const QString specHash = StudioDocument::validate(document).spec.value(QStringLiteral("specHash")).toString();
        const StudioCommands::Result moved = StudioCommands::apply(document, command(QStringLiteral("layout.move"), {{QStringLiteral("positions"), Map{{QStringLiteral("reviewer"), Map{{QStringLiteral("x"), 47.5}, {QStringLiteral("y"), -12.5}}}}}}));
        QVERIFY2(moved.ok, qPrintable(moved.message));
        QVERIFY(moved.presentationOnly);
        QCOMPARE(StudioDocument::definitionHash(moved.document), hash);
        QCOMPARE(StudioDocument::validate(moved.document).spec.value(QStringLiteral("specHash")).toString(), specHash);
        QVERIFY(!StudioDocument::toYaml(moved.document).contains(QStringLiteral("presentation")));
        QVERIFY(StudioDocument::toYaml(moved.document, true).contains(QStringLiteral("presentation")));
    }

    // "Tidy up" is an org chart: whoever gives work stands over the middle
    // of the agents who get it, a reviewer under what it checks, and no two
    // cards or teams run into each other, whatever order it was built in.
    void aTeamIsLaidOutAsAnOrgChart()
    {
        const auto build = [](const QStringList &members, const QList<QStringList> &links) {
            Map document = StudioDocument::blank(QStringLiteral("Paper"));
            for (const QString &id : members) {
                document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("id"), id}, {QStringLiteral("name"), id}, {QStringLiteral("coordinator"), id == QStringLiteral("chief")}, {QStringLiteral("x"), 35.0}, {QStringLiteral("y"), -15.0}}));
            }
            for (const QStringList &link : links) {
                document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), link.at(0)}, {QStringLiteral("to"), link.at(1)}, {QStringLiteral("kind"), link.at(2)}}));
            }
            return must(document, command(QStringLiteral("layout.arrange")));
        };
        const auto at = [](const Map &doc, const QString &id) {
            const Map node = doc.value(QStringLiteral("presentation")).toMap().value(QStringLiteral("nodes")).toMap().value(id).toMap();
            return QPointF(node.value(QStringLiteral("x")).toDouble(), node.value(QStringLiteral("y")).toDouble());
        };
        const auto clear = [&at](const Map &doc) {
            const QStringList ids = StudioDocument::memberIds(doc);
            for (const QString &one : ids) {
                if (std::fmod(at(doc, one).x(), StudioDocument::gridStep) != 0 || std::fmod(at(doc, one).y(), StudioDocument::gridStep) != 0) {
                    return false;
                }
                for (const QString &other : ids) {
                    const QPointF gap = at(doc, one) - at(doc, other);
                    if (one != other && std::abs(gap.x()) < 30 && std::abs(gap.y()) < 20) {
                        return false;
                    }
                }
            }
            return true;
        };
        const QString gives = HarnessSpec::delegates;
        const QString checks = HarnessSpec::reviews;

        const Map paper = build({QStringLiteral("proof"), QStringLiteral("writer"), QStringLiteral("chief"), QStringLiteral("desk"), QStringLiteral("scout"), QStringLiteral("photo"), QStringLiteral("spare")}, {
            {QStringLiteral("chief"), QStringLiteral("desk"), gives},
            {QStringLiteral("chief"), QStringLiteral("photo"), gives},
            {QStringLiteral("desk"), QStringLiteral("writer"), gives},
            {QStringLiteral("desk"), QStringLiteral("scout"), gives},
            {QStringLiteral("proof"), QStringLiteral("writer"), checks},
            {QStringLiteral("scout"), QStringLiteral("writer"), HarnessSpec::informs},
        });
        QVERIFY(clear(paper));
        QVERIFY(at(paper, QStringLiteral("chief")).y() < at(paper, QStringLiteral("desk")).y());
        QCOMPARE(at(paper, QStringLiteral("desk")).y(), at(paper, QStringLiteral("photo")).y());
        QVERIFY(at(paper, QStringLiteral("desk")).y() < at(paper, QStringLiteral("writer")).y());
        QCOMPARE(at(paper, QStringLiteral("desk")).x() * 2, at(paper, QStringLiteral("scout")).x() + at(paper, QStringLiteral("writer")).x());
        QVERIFY(at(paper, QStringLiteral("scout")).x() < at(paper, QStringLiteral("writer")).x());
        QCOMPARE(at(paper, QStringLiteral("proof")).x(), at(paper, QStringLiteral("writer")).x());
        QVERIFY(at(paper, QStringLiteral("proof")).y() > at(paper, QStringLiteral("writer")).y());
        QVERIFY(at(paper, QStringLiteral("spare")).y() > at(paper, QStringLiteral("proof")).y());
        QCOMPARE(refusal(paper, command(QStringLiteral("layout.arrange"))), QStringLiteral("NO_CHANGE"));

        // A big team wraps instead of running off the canvas.
        QStringList crew{QStringLiteral("chief")};
        QList<QStringList> links;
        for (int index = 1; index <= 7; ++index) {
            crew.append(QStringLiteral("w%1").arg(index));
            links.append({QStringLiteral("chief"), crew.last(), gives});
        }
        const Map big = build(crew, links);
        QVERIFY(clear(big));
        double left = 0;
        double right = 0;
        for (const QString &id : crew) {
            left = std::min(left, at(big, id).x());
            right = std::max(right, at(big, id).x());
            QVERIFY(id == QStringLiteral("chief") || at(big, id).y() > at(big, QStringLiteral("chief")).y());
        }
        QVERIFY(right - left <= 160);
    }

    void recenteringKeepsTheGraphsShape()
    {
        Map document = department();
        document = must(document, command(QStringLiteral("layout.move"), {{QStringLiteral("positions"), Map{
            {QStringLiteral("architect"), Map{{QStringLiteral("x"), 100.0}, {QStringLiteral("y"), 50.0}}},
            {QStringLiteral("developer"), Map{{QStringLiteral("x"), 140.0}, {QStringLiteral("y"), 70.0}}},
            {QStringLiteral("reviewer"), Map{{QStringLiteral("x"), 120.0}, {QStringLiteral("y"), 90.0}}},
        }}}));
        const auto at = [](const Map &doc, const QString &id) {
            const Map node = doc.value(QStringLiteral("presentation")).toMap().value(QStringLiteral("nodes")).toMap().value(id).toMap();
            return QPointF(node.value(QStringLiteral("x")).toDouble(), node.value(QStringLiteral("y")).toDouble());
        };
        const Map centred = must(document, command(QStringLiteral("layout.recenter")));
        const QPointF shift = at(centred, QStringLiteral("architect")) - at(document, QStringLiteral("architect"));
        for (const QString &id : StudioDocument::memberIds(document)) {
            QCOMPARE(at(centred, id) - at(document, id), shift);
        }
        QCOMPARE(at(centred, QStringLiteral("architect")), QPointF(-20, -20));
        QCOMPARE(at(centred, QStringLiteral("developer")), QPointF(20, 0));
        QCOMPARE(refusal(centred, command(QStringLiteral("layout.recenter"))), QStringLiteral("NO_CHANGE"));
    }

    // ---- the YAML editor --------------------------------------------------

    // An edit made as text is the same edit made as a command, and text that
    // doesn't parse changes nothing.
    void textEditsAndCommandsMeet()
    {
        const Map document = department();
        const QString word = randomWord();
        QString yaml = StudioDocument::toYaml(document);
        QVERIFY(yaml.contains(QStringLiteral("name: Reviewer")));
        yaml.replace(QStringLiteral("name: Reviewer"), QStringLiteral("name: Reviewer %1").arg(word));

        StudioYaml::Error error;
        const auto edited = StudioDocument::fromYaml(yaml, document, &error);
        QVERIFY2(edited.has_value(), qPrintable(error.message));
        const Map viaText = must(document, command(QStringLiteral("document.replace"), {{QStringLiteral("document"), *edited}}));
        const Map viaCommand = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("name")}, {QStringLiteral("value"), QStringLiteral("Reviewer %1").arg(word)}}));
        QCOMPARE(StudioDocument::definitionHash(viaText), StudioDocument::definitionHash(viaCommand));
        // The text didn't mention positions, so the agents stayed put.
        QCOMPARE(viaText.value(QStringLiteral("presentation")), document.value(QStringLiteral("presentation")));

        const QList<QVariantMap> changes = [&] {
            QList<QVariantMap> out;
            for (const QVariant &item : StudioDocument::diff(document, viaText)) {
                out.append(item.toMap());
            }
            return out;
        }();
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes.first().value(QStringLiteral("target")).toString(), QStringLiteral("@reviewer"));
        QCOMPARE(changes.first().value(QStringLiteral("after")).toString(), QStringLiteral("Reviewer %1").arg(word));

        QVERIFY(!StudioDocument::fromYaml(yaml + QStringLiteral("\n  broken: [\n"), document, &error).has_value());
        QVERIFY(error.line > 0);
        QVERIFY(!StudioDocument::fromYaml(QStringLiteral("harness: {}\nsecrets: {apiKey: x}\n"), document, &error).has_value());
        QVERIFY2(error.message.contains(QStringLiteral("secrets")), qPrintable(error.message));
        QVERIFY(!StudioDocument::fromYaml(QStringLiteral("harness:\n  members: []\npersonalities:\n  lead:\n    permissions: [models.paid]\n"), document, &error).has_value());
        QVERIFY2(error.message.contains(QStringLiteral("belong to the harness member")), qPrintable(error.message));
    }

    // An agent added as text gets a place on the canvas; one deleted as
    // text leaves no stray position behind.
    void textEditsKeepThePresentationTidy()
    {
        const Map document = department();
        Map edited = document;
        Map harness = edited.value(QStringLiteral("harness")).toMap();
        List members = harness.value(QStringLiteral("members")).toList();
        Map extra = members.last().toMap();
        extra.insert(QStringLiteral("id"), QStringLiteral("tester"));
        extra.insert(QStringLiteral("personality"), Map{{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("version"), 1}});
        members.removeFirst();
        members.append(extra);
        harness.insert(QStringLiteral("members"), members);
        harness.insert(QStringLiteral("connections"), List{});
        harness.insert(QStringLiteral("coordinator"), QStringLiteral("developer"));
        edited.insert(QStringLiteral("harness"), harness);
        const Map replaced = must(document, command(QStringLiteral("document.replace"), {{QStringLiteral("document"), edited}}));
        const QStringList placed = replaced.value(QStringLiteral("presentation")).toMap().value(QStringLiteral("nodes")).toMap().keys();
        QCOMPARE(placed, (QStringList{QStringLiteral("developer"), QStringLiteral("reviewer"), QStringLiteral("tester")}));
    }

    // ---- references -------------------------------------------------------

    void referencesNameWhatIsEdited()
    {
        const Map document = department();
        QCOMPARE(StudioDocument::targetLabel(document, QStringLiteral("@reviewer.personality")), QStringLiteral("Reviewer · personality"));
        QCOMPARE(StudioDocument::targetLabel(document, QStringLiteral("@architect->developer")), QStringLiteral("Architect → Developer · delegates"));
        QCOMPARE(StudioDocument::targetLabel(document, QStringLiteral("@swarm")), QStringLiteral("The whole swarm"));
        const auto relationship = StudioDocument::parseTarget(QStringLiteral("@reviewer->developer"));
        QVERIFY(relationship.has_value());
        QCOMPARE(StudioDocument::connectionIdFor(document, *relationship), QStringLiteral("reviewer->developer:reviews"));
        QVERIFY(!StudioDocument::parseTarget(QStringLiteral("@reviewer.password")).has_value());
        QVERIFY(!StudioDocument::parseTarget(QStringLiteral("@Bad Name")).has_value());
    }

    void everyCommandIsDocumented()
    {
        // The catalog and apply() list the same commands.
        const Map document = department();
        for (const QVariant &item : StudioCommands::catalog()) {
            const QString op = item.toMap().value(QStringLiteral("op")).toString();
            const StudioCommands::Result result = StudioCommands::apply(document, command(op));
            QVERIFY2(result.ok || !result.message.contains(QStringLiteral("has no command")), qPrintable(op));
            QVERIFY(!item.toMap().value(QStringLiteral("summary")).toString().isEmpty());
        }
        QCOMPARE(StudioCommands::catalog().size(), 23);
    }
};

QTEST_GUILESS_MAIN(CoreStudioTest)
#include "core_studio_test.moc"
