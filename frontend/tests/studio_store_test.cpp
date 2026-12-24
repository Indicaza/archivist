// The Studio as a whole: one draft, edited by the canvas (apply), the YAML
// editor (applyYaml) and the conversation (handleRequest, what the studio_*
// tools call), over the real Core runtime and the real lab with a scripted
// model. These are the promises the Studio makes to a person, checked from
// the outside:
//
//   - every surface edits the same draft and shares one undo history
//   - invalid text never replaces the last valid draft
//   - an edit made against an old revision is refused and changes nothing
//   - a batch applies completely or not at all
//   - unsupported shapes are refused or kept as sketches that don't run
//   - a private agent conversation is readable by no conversational action
//   - nothing paid is sent without the person's limit, which no
//     conversational action can set
//   - a run keeps the definition it started with
//   - the draft and its history survive a restart

#include "support/scripted_agents.h"

#include "App/Domains/Studio/studio_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Studio/studio_document.h"
#include "Core/Domains/Studio/studio_gateway.h"
#include "Core/Domains/Studio/studio_tools.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>

using Map = QVariantMap;
using List = QVariantList;

namespace
{
Map command(const QString &op, Map fields = {})
{
    fields.insert(QStringLiteral("op"), op);
    return fields;
}

Map request(const QString &action, Map fields = {})
{
    fields.insert(QStringLiteral("action"), action);
    return fields;
}

QString json(const QVariant &value)
{
    return QString::fromUtf8(QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact));
}

struct Seen
{
    QMutex mutex;
    QStringList systems;
    QStringList users;
    std::atomic<int> requests{0};
    std::atomic<bool> hold{false};
};

const QString secretAsked = QStringLiteral("ASK-pineapple");
const QString secretReply = QStringLiteral("heard pineapple");
}

class StudioStoreTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    std::unique_ptr<CoreRuntime> m_core;
    std::unique_ptr<StudioStore> m_store;
    std::shared_ptr<Seen> m_seen = std::make_shared<Seen>();

    std::unique_ptr<StudioStore> newStore()
    {
        auto store = std::make_unique<StudioStore>();
        const std::shared_ptr<Seen> seen = m_seen;
        store->setLabModelFactory([seen](QNetworkAccessManager *) -> std::unique_ptr<TaskModel> {
            auto log = std::make_shared<ScriptedAgents::ModelLog>();
            log->script = [seen](const ScriptedAgents::Request &request) -> std::optional<TaskModel::Outcome> {
                {
                    QMutexLocker lock(&seen->mutex);
                    seen->systems.append(request.system);
                    seen->users.append(request.user);
                }
                seen->requests.fetch_add(1);
                if (seen->hold.load()) {
                    return std::nullopt;
                }
                const QString voice = ScriptedAgents::firstMatch(request.system, QStringLiteral("VOICE-(\\w+)"));
                // The last thing asked: a conversation carries earlier turns too.
                QString asked;
                QRegularExpressionMatchIterator all = QRegularExpression(QStringLiteral("ASK-(\\w+)")).globalMatch(request.user);
                while (all.hasNext()) {
                    asked = all.next().captured(1);
                }
                return ScriptedAgents::text(ScriptedAgents::result(QStringLiteral("%1 heard %2").arg(voice, asked), ScriptedAgents::criterionOf(request), true));
            };
            return std::make_unique<ScriptedAgents::ScriptedModel>(log);
        });
        store->start(m_databasePath, m_directory.path());
        return store;
    }

    // A small team: the lead hands work to a writer, a reviewer checks it.
    void openTeam()
    {
        QVERIFY(!m_store->createDraft(QStringLiteral("Desk"), QStringLiteral("swarm")).isEmpty());
        const Map built = m_store->applyAll({
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("lead")}, {QStringLiteral("name"), QStringLiteral("Lead")}, {QStringLiteral("personality"), QStringLiteral("VOICE-lead. You plan.")}, {QStringLiteral("coordinator"), true}}),
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("name"), QStringLiteral("Writer")}, {QStringLiteral("personality"), QStringLiteral("VOICE-writer. You write.")}}),
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("name"), QStringLiteral("Reviewer")}, {QStringLiteral("personality"), QStringLiteral("VOICE-reviewer. You review.")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("lead")}, {QStringLiteral("to"), QStringLiteral("writer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("lead")}, {QStringLiteral("to"), QStringLiteral("reviewer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
        }, QStringLiteral("person"), -1);
        QVERIFY2(built.value(QStringLiteral("ok")).toBool(), qPrintable(built.value(QStringLiteral("message")).toString()));
    }

    Map state(bool yaml = false)
    {
        return m_store->handleRequest(request(QStringLiteral("state"), {{QStringLiteral("includeYaml"), yaml}}));
    }

    // Waits for every write queued so far to reach the database: writes run
    // in order on one thread, so a marker queued now lands after them. A real
    // restart gets this from the runtime stopping; a store recreated in one
    // process has to wait for it.
    bool writesLanded()
    {
        CoreRuntime *core = CoreRuntime::active();
        if (!core) {
            return false;
        }
        QObject context;
        bool landed = false;
        core->write([](CoreDatabase &) { return QVariant(); }, &context, [&landed](const CoreResult &) { landed = true; });
        return QTest::qWaitFor([&landed] { return landed; }, 10000);
    }

    int rows(const QString &table)
    {
        CoreDatabase database;
        database.open(m_databasePath);
        return database.prepare(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)).scalar().toInt();
    }

    // Waits for the reply in the open agent conversation.
    QString replyFromAgent(const QString &text)
    {
        const Map sent = m_store->sendToAgent(text);
        if (!sent.value(QStringLiteral("ok")).toBool()) {
            return QStringLiteral("REFUSED ") + sent.value(QStringLiteral("code")).toString();
        }
        if (!QTest::qWaitFor([this]() { return !m_store->talkBusy(); }, 20000)) {
            return QStringLiteral("TIMEOUT");
        }
        return m_store->talkMessages().last().toMap().value(QStringLiteral("text")).toString();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_databasePath = QDir(m_directory.path()).filePath(QStringLiteral("archivist.db"));
        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
        StudioTools::registerStudioTools();
    }

    void cleanupTestCase()
    {
        Studio::Gateway::install({});
        if (m_store) {
            m_store->shutdown();
        }
        m_store.reset();
        m_core.reset();
    }

    void init()
    {
        if (m_store) {
            m_store->shutdown();
        }
        m_store = newStore();
        QMutexLocker lock(&m_seen->mutex);
        m_seen->systems.clear();
        m_seen->users.clear();
        m_seen->requests = 0;
        m_seen->hold = false;
    }

    // --- One draft, three ways in ------------------------------------------

    // Audit finding 5: the Studio's YAML text taken at an older revision is
    // refused instead of replacing a newer canvas or conversation edit.
    void staleYamlNeverOverwritesANewerEdit()
    {
        openTeam();
        const int base = m_store->revision();
        QString text = m_store->yaml();
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Newer role")}})).value(QStringLiteral("ok")).toBool());
        text.replace(QStringLiteral("name: Writer"), QStringLiteral("name: Renamed in YAML"));
        const Map stale = m_store->applyYaml(text, base);
        QCOMPARE(stale.value(QStringLiteral("code")).toString(), QStringLiteral("STALE_YAML"));
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Newer role"));
        QVERIFY(m_store->applyYaml(text, m_store->revision()).value(QStringLiteral("ok")).toBool());
    }

    // Audit finding 10: a saved Agent's card and inspector show what a run
    // uses (AgentVersions::resolve): its latest saved version, or the one
    // the swarm is locked to, never the newest when it is locked.
    void aBoundMemberShowsTheVersionItRuns()
    {
        QString agentId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            agentId = AgentRepository::createAgent(database, {{QStringLiteral("name"), QStringLiteral("Helper")}, {QStringLiteral("role"), QStringLiteral("First role")}}).value(QStringLiteral("id")).toString();
            QVERIFY(!agentId.isEmpty());
            AgentVersions::pin(database, agentId);
            AgentRepository::updateAgent(database, agentId, {{QStringLiteral("role"), QStringLiteral("Second role")}});
            QCOMPARE(AgentVersions::pin(database, agentId).value(QStringLiteral("version")).toInt(), 2);
        }
        QVERIFY(!m_store->createDraft(QStringLiteral("Pinned"), QStringLiteral("swarm")).isEmpty());
        const Map added = m_store->apply(command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("helper")}, {QStringLiteral("name"), QStringLiteral("Helper")}, {QStringLiteral("agentId"), agentId}}));
        QVERIFY2(added.value(QStringLiteral("ok")).toBool(), qPrintable(added.value(QStringLiteral("message")).toString()));
        Map shown = m_store->agent(QStringLiteral("helper"));
        QCOMPARE(shown.value(QStringLiteral("runsVersion")).toInt(), 2);
        QCOMPARE(shown.value(QStringLiteral("role")).toString(), QStringLiteral("Second role"));
        QVERIFY(!shown.value(QStringLiteral("versionPinned")).toBool());

        QString text = m_store->yaml();
        const QRegularExpression line(QStringLiteral("^( *)agentId: ([^\\n]+)$"), QRegularExpression::MultilineOption);
        const QRegularExpressionMatch match = line.match(text);
        QVERIFY2(match.hasMatch(), qPrintable(text));
        text.insert(match.capturedEnd(), QStringLiteral("\n") + match.captured(1) + QStringLiteral("agentVersion: 1"));
        const Map locked = m_store->applyYaml(text, m_store->revision());
        QVERIFY2(locked.value(QStringLiteral("ok")).toBool(), qPrintable(locked.value(QStringLiteral("message")).toString()));
        shown = m_store->agent(QStringLiteral("helper"));
        QCOMPARE(shown.value(QStringLiteral("runsVersion")).toInt(), 1);
        QCOMPARE(shown.value(QStringLiteral("latestVersion")).toInt(), 2);
        QVERIFY(shown.value(QStringLiteral("versionPinned")).toBool());
        QCOMPARE(shown.value(QStringLiteral("role")).toString(), QStringLiteral("First role"));
    }

    // Final audit, issue 5: a definition change moves the revision before
    // documentChanged, so a YAML view that pulls then has the right base;
    // and moving cards (layout only) never makes untouched YAML text stale.
    void cleanYamlNeverConflictsWithItsOwnDraft()
    {
        openTeam();
        int heard = -1;
        const QMetaObject::Connection listening = connect(m_store.get(), &StudioStore::documentChanged, this, [&] { heard = m_store->revision(); });
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Drafts")}})).value(QStringLiteral("ok")).toBool());
        disconnect(listening);
        QCOMPARE(heard, m_store->revision());

        // Pulled now, then the person drags a card and pans: the text stays
        // in step with the definition, so applying it is not refused.
        const int base = m_store->revision();
        QString text = m_store->yaml();
        QVERIFY(m_store->apply(command(QStringLiteral("layout.move"), {{QStringLiteral("positions"), Map{{QStringLiteral("writer"), Map{{QStringLiteral("x"), 640}, {QStringLiteral("y"), 320}}}}}})).value(QStringLiteral("ok")).toBool());
        m_store->apply(command(QStringLiteral("layout.view"), {{QStringLiteral("camera"), Map{{QStringLiteral("x"), 10}, {QStringLiteral("y"), 20}, {QStringLiteral("zoom"), 1.5}}}}));
        QVERIFY(m_store->revision() > base);
        text.replace(QStringLiteral("name: Writer"), QStringLiteral("name: Author"));
        const Map applied = m_store->applyYaml(text, base);
        QVERIFY2(applied.value(QStringLiteral("ok")).toBool(), qPrintable(applied.value(QStringLiteral("code")).toString() + QStringLiteral(" ") + applied.value(QStringLiteral("message")).toString()));
    }

    void everySurfaceEditsTheSameDraftAndSharesOneHistory()
    {
        openTeam();
        const int start = m_store->revision();

        // The canvas.
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Drafts the piece")}})).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->yaml().contains(QStringLiteral("Drafts the piece")));

        // The YAML editor.
        QString text = m_store->yaml();
        text.replace(QStringLiteral("Drafts the piece"), QStringLiteral("Writes plainly"));
        QVERIFY(m_store->applyYaml(text).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Writes plainly"));

        // The conversation.
        const Map edited = m_store->handleRequest(request(QStringLiteral("edit"), {
            {QStringLiteral("draftId"), m_store->draftId()},
            {QStringLiteral("expectedRevision"), m_store->revision()},
            {QStringLiteral("commands"), List{command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Writes for experts")}})}},
        }));
        QVERIFY2(edited.value(QStringLiteral("ok")).toBool(), qPrintable(json(edited)));
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Writes for experts"));
        QVERIFY(m_store->yaml().contains(QStringLiteral("Writes for experts")));
        QCOMPARE(m_store->lastChange().value(QStringLiteral("origin")).toString(), QStringLiteral("assistant"));
        QVERIFY(m_store->revision() > start);

        // One history: three undos walk back through all three surfaces.
        m_store->undo();
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Writes plainly"));
        m_store->undo();
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Drafts the piece"));
        m_store->undo();
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QString());
        m_store->redo();
        m_store->redo();
        m_store->redo();
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Writes for experts"));
        QVERIFY(!m_store->canRedo());
    }

    void invalidYamlNeverReplacesTheLastValidDraft()
    {
        openTeam();
        const QString before = m_store->yaml();
        const int revision = m_store->revision();
        const bool executable = m_store->executable();

        const Map broken = m_store->applyYaml(before + QStringLiteral("\n  members: [unclosed\n"));
        QVERIFY(!broken.value(QStringLiteral("ok")).toBool());
        QCOMPARE(broken.value(QStringLiteral("code")).toString(), QStringLiteral("INVALID_YAML"));
        QVERIFY(broken.value(QStringLiteral("line")).toInt() > 0);
        QVERIFY(!m_store->yamlError().value(QStringLiteral("message")).toString().isEmpty());
        // The draft, and what a run would use, are untouched.
        QCOMPARE(m_store->yaml(), before);
        QCOMPARE(m_store->revision(), revision);
        QCOMPARE(m_store->executable(), executable);
        QCOMPARE(m_store->agentCount(), 3);

        // Well-formed YAML that isn't a definition is refused the same way.
        QVERIFY(!m_store->applyYaml(QStringLiteral("just: text\n")).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->yaml(), before);

        // A key is refused wherever it turns up, and never stored: named in
        // the YAML, pasted into a prompt, or set through a command.
        QString withKey = before;
        withKey.replace(QStringLiteral("provider: openai"), QStringLiteral("provider: openai\n        apiKey: not-even-a-real-one"));
        QVERIFY(withKey != before);
        const Map keyed = m_store->applyYaml(withKey);
        QVERIFY(!keyed.value(QStringLiteral("ok")).toBool());
        QVERIFY2(keyed.value(QStringLiteral("message")).toString().contains(QStringLiteral("credential")), qPrintable(json(keyed)));
        QCOMPARE(m_store->yaml(), before);
        const QString key = QStringLiteral("sk-") + QStringLiteral("abcdefghijklmnopqrstuvwxyz012345");
        const Map pasted = m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("Use this key: ") + key}}));
        QVERIFY(!pasted.value(QStringLiteral("ok")).toBool());
        QCOMPARE(pasted.value(QStringLiteral("code")).toString(), QStringLiteral("CREDENTIAL_REFUSED"));
        const Map asked = m_store->handleRequest(request(QStringLiteral("edit"), {
            {QStringLiteral("draftId"), m_store->draftId()},
            {QStringLiteral("expectedRevision"), m_store->revision()},
            {QStringLiteral("commands"), List{command(QStringLiteral("variant.save"), {{QStringLiteral("target"), QStringLiteral("@writer.personality")}, {QStringLiteral("name"), QStringLiteral("keyed")}, {QStringLiteral("value"), QStringLiteral("Authorization: Bearer ") + key}})}},
        }));
        QVERIFY(!asked.value(QStringLiteral("ok")).toBool());
        QVERIFY(!m_store->yaml().contains(key));
        QCOMPARE(m_store->yaml(), before);
        // Ordinary words that merely contain "key" or "token" are fine.
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Finds the key points; counts tokens")}})).value(QStringLiteral("ok")).toBool());
        m_store->undo();
        QCOMPARE(m_store->yaml(), before);

        // Valid text clears the error.
        QVERIFY(m_store->applyYaml(before).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->yamlError().isEmpty());
    }

    void anEditAgainstAnOldRevisionIsRefusedAndChangesNothing()
    {
        openTeam();
        const int read = state().value(QStringLiteral("revision")).toInt();
        // The person edits after the conversation read the draft.
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("lead")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Mine")}})).value(QStringLiteral("ok")).toBool());
        const QString before = m_store->yaml();

        const Map stale = m_store->handleRequest(request(QStringLiteral("edit"), {
            {QStringLiteral("draftId"), m_store->draftId()},
            {QStringLiteral("expectedRevision"), read},
            {QStringLiteral("commands"), List{command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("lead")}})}},
        }));
        QVERIFY(!stale.value(QStringLiteral("ok")).toBool());
        QCOMPARE(stale.value(QStringLiteral("code")).toString(), QStringLiteral("STALE_DRAFT"));
        QCOMPARE(stale.value(QStringLiteral("revision")).toInt(), m_store->revision());
        QCOMPARE(m_store->yaml(), before);

        // An edit that names no revision at all is refused too.
        const Map blind = m_store->handleRequest(request(QStringLiteral("edit"), {
            {QStringLiteral("commands"), List{command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("lead")}})}},
        }));
        QVERIFY(!blind.value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->yaml(), before);

        // Read again, repeat: it applies.
        const Map fresh = m_store->handleRequest(request(QStringLiteral("edit"), {
            {QStringLiteral("draftId"), m_store->draftId()},
            {QStringLiteral("expectedRevision"), state().value(QStringLiteral("revision")).toInt()},
            {QStringLiteral("commands"), List{command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("lead")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Theirs")}})}},
        }));
        QVERIFY2(fresh.value(QStringLiteral("ok")).toBool(), qPrintable(json(fresh)));
    }

    void aBatchAppliesCompletelyOrNotAtAll()
    {
        openTeam();
        const QString before = m_store->yaml();
        const int revision = m_store->revision();
        const Map result = m_store->applyAll({
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("editor")}, {QStringLiteral("name"), QStringLiteral("Editor")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("editor")}, {QStringLiteral("to"), QStringLiteral("nobody")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
        }, QStringLiteral("assistant"), revision);
        QVERIFY(!result.value(QStringLiteral("ok")).toBool());
        QCOMPARE(result.value(QStringLiteral("commandIndex")).toInt(), 1);
        QCOMPARE(m_store->yaml(), before);
        QCOMPARE(m_store->revision(), revision);
        QCOMPARE(m_store->agentCount(), 3);
    }

    // --- What doesn't run is never shown as running ---------------------------

    // The conversation says who is in the team; the canvas lays it out. A
    // place the model made up is ignored, and a person's own stays theirs.
    void aTeamFromTheConversationIsLaidOutForYou()
    {
        m_store->createDraft(QStringLiteral("Gazette"), QStringLiteral("swarm"));
        const auto add = [](const QString &id, double x, double y) {
            return command(QStringLiteral("agent.add"), {{QStringLiteral("id"), id}, {QStringLiteral("name"), id}, {QStringLiteral("x"), x}, {QStringLiteral("y"), y}});
        };
        const auto at = [this](const QString &id) {
            const Map node = m_store->nodes()->byId(id);
            return QPointF(node.value(QStringLiteral("x")).toDouble(), node.value(QStringLiteral("y")).toDouble());
        };
        QVERIFY(m_store->applyAll({
            add(QStringLiteral("nova"), 95, 40), add(QStringLiteral("pip"), -70, -55), add(QStringLiteral("dusty"), 95, 45),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("nova")}, {QStringLiteral("to"), QStringLiteral("pip")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("nova")}, {QStringLiteral("to"), QStringLiteral("dusty")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
        }, QStringLiteral("assistant")).value(QStringLiteral("ok")).toBool());
        QCOMPARE(at(QStringLiteral("nova")).x(), 0.0);
        QVERIFY(at(QStringLiteral("nova")).y() < at(QStringLiteral("pip")).y());
        QCOMPARE(at(QStringLiteral("pip")).y(), at(QStringLiteral("dusty")).y());
        QCOMPARE(at(QStringLiteral("pip")).x(), -at(QStringLiteral("dusty")).x());

        // Words changed by the conversation leave a card where the person put it.
        QVERIFY(m_store->apply(command(QStringLiteral("layout.move"), {{QStringLiteral("positions"), Map{{QStringLiteral("pip"), Map{{QStringLiteral("x"), -60.0}, {QStringLiteral("y"), 30.0}}}}}})).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->applyAll({command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("pip")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Finds stories")}})}, QStringLiteral("assistant")).value(QStringLiteral("ok")).toBool());
        QCOMPARE(at(QStringLiteral("pip")), QPointF(-60, 30));
        // A person places an agent where they like.
        QVERIFY(m_store->apply(add(QStringLiteral("orbit"), 80, 10)).value(QStringLiteral("ok")).toBool());
        QCOMPARE(at(QStringLiteral("orbit")), QPointF(80, 10));
        QCOMPARE(at(QStringLiteral("pip")), QPointF(-60, 30));
    }

    void unsupportedShapesAreRefusedOrKeptAsSketches()
    {
        openTeam();
        // An agent can't hand work to itself.
        QVERIFY(!m_store->apply(command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("writer")}, {QStringLiteral("to"), QStringLiteral("writer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}})).value(QStringLiteral("ok")).toBool());
        // A kind the runtime has never heard of.
        QVERIFY(!m_store->apply(command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("writer")}, {QStringLiteral("to"), QStringLiteral("reviewer")}, {QStringLiteral("kind"), QStringLiteral("debates")}})).value(QStringLiteral("ok")).toBool());

        // "informs" is kept, as a sketch: on the canvas, not in what runs.
        QVERIFY(m_store->apply(command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("writer")}, {QStringLiteral("to"), QStringLiteral("reviewer")}, {QStringLiteral("kind"), QStringLiteral("informs")}})).value(QStringLiteral("ok")).toBool());
        const Map sketch = m_store->edges()->byId(QStringLiteral("writer->reviewer:informs"));
        QVERIFY(!sketch.isEmpty());
        QCOMPARE(sketch.value(QStringLiteral("executable")).toBool(), false);
        bool told = false;
        for (const QVariant &issue : m_store->issues()) {
            told = told || issue.toMap().value(QStringLiteral("message")).toString().contains(QStringLiteral("only a note"));
        }
        QVERIFY(told);
        // The conversation is told the same thing.
        bool reported = false;
        for (const QVariant &edge : state().value(QStringLiteral("relationships")).toList()) {
            const Map entry = edge.toMap();
            if (entry.value(QStringLiteral("kind")).toString() == QStringLiteral("informs")) {
                reported = true;
                QCOMPARE(entry.value(QStringLiteral("runs")).toBool(), false);
            }
        }
        QVERIFY(reported);

        // A delegation loop makes the draft non-executable, with a reason,
        // and a test of it sends nothing.
        m_store->authorizeSpending(1.0);
        const Map loop = m_store->apply(command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("writer")}, {QStringLiteral("to"), QStringLiteral("lead")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
        QVERIFY2(loop.value(QStringLiteral("ok")).toBool(), "the loop is kept in the draft");
        QVERIFY(!m_store->executable());
        bool explained = false;
        for (const QVariant &issue : m_store->issues()) {
            const QString message = issue.toMap().value(QStringLiteral("message")).toString();
            explained = explained || message.contains(QStringLiteral("loop")) || message.contains(QStringLiteral("coordinator"));
        }
        QVERIFY2(explained, "a reason names the loop or the coordinator it runs through");
        const Map refused = m_store->startTest(QStringLiteral("ASK-anything"));
        QVERIFY(!refused.value(QStringLiteral("ok")).toBool());
        QTest::qWait(300);
        QCOMPARE(m_seen->requests.load(), 0);
    }

    // --- Privacy ---------------------------------------------------------------

    void aPrivateConversationIsReadableByNoConversationalAction()
    {
        openTeam();
        m_store->authorizeSpending(1.0);
        m_store->talkTo(QStringLiteral("reviewer"));
        QCOMPARE(m_store->talkTarget(), QStringLiteral("reviewer"));
        const QString reply = replyFromAgent(QStringLiteral("Remember this: ") + secretAsked);
        QCOMPARE(reply, QStringLiteral("reviewer ") + secretReply);

        // Only that agent answered, as itself.
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY(!m_seen->systems.isEmpty());
            for (const QString &system : std::as_const(m_seen->systems)) {
                QVERIFY(system.contains(QStringLiteral("VOICE-reviewer")));
                QVERIFY(!system.contains(QStringLiteral("VOICE-lead")));
            }
        }

        // Everything the conversation can ask for, with the agent selected
        // (selection is not authorization).
        m_store->select(QStringLiteral("@reviewer"));
        const List asked{
            state(true),
            m_store->handleRequest(request(QStringLiteral("read"), {{QStringLiteral("reference"), QStringLiteral("@reviewer")}})),
            m_store->handleRequest(request(QStringLiteral("read"), {{QStringLiteral("reference"), QStringLiteral("@reviewer.personality")}})),
            m_store->handleRequest(request(QStringLiteral("read"), {{QStringLiteral("reference"), QStringLiteral("@reviewer.conversation")}})),
            m_store->handleRequest(request(QStringLiteral("read"), {{QStringLiteral("reference"), QStringLiteral("@swarm")}})),
            m_store->handleRequest(request(QStringLiteral("results"))),
            m_store->handleRequest(request(QStringLiteral("select"), {{QStringLiteral("references"), QStringList{QStringLiteral("@reviewer")}}})),
            m_store->handleRequest(request(QStringLiteral("talk"), {{QStringLiteral("agent"), QStringLiteral("@reviewer")}})),
            m_store->handleRequest(request(QStringLiteral("conversation"), {{QStringLiteral("agent"), QStringLiteral("@reviewer")}})),
            m_store->handleRequest(request(QStringLiteral("messages"), {{QStringLiteral("agent"), QStringLiteral("@reviewer")}})),
        };
        for (const QVariant &answer : asked) {
            const QString text = json(answer);
            QVERIFY2(!text.contains(QStringLiteral("pineapple")), qPrintable(text.left(400)));
        }
        // The same through the tools the model actually has.
        Studio::Gateway::install([this](const Map &asked) { return m_store->handleRequest(asked); });
        AITools::Context context;
        for (const QString &what : {QStringLiteral("draft"), QStringLiteral("yaml"), QStringLiteral("results"), QStringLiteral("drafts")}) {
            const AITools::Definition *tool = AITools::findTool(QStringLiteral("studio_read"));
            QVERIFY(tool);
            const Map output = tool->run(tool->parse(Map{{QStringLiteral("what"), what}, {QStringLiteral("reference"), QString()}}), context);
            QVERIFY(!json(output).contains(QStringLiteral("pineapple")));
        }
        Studio::Gateway::install({});

        // Another agent's conversation is its own.
        m_store->talkTo(QStringLiteral("writer"));
        QVERIFY(m_store->talkMessages().isEmpty());
        m_store->talkTo(QStringLiteral("reviewer"));
        QCOMPARE(m_store->talkMessages().size(), 2);

        // And none of it went into the person's ordinary conversations.
        QCOMPARE(rows(QStringLiteral("chats")), 0);
        QCOMPARE(rows(QStringLiteral("messages")), 0);
        QCOMPARE(rows(QStringLiteral("agent_tasks")), 0);
    }

    // Final audit, issue 1: the open conversation follows the member's
    // identity. A batch that replaces the member under the same handle, or
    // an undo that brings the old one back, never shows one's conversation
    // as the other's.
    void theOpenConversationFollowsIdentityNotTheHandle()
    {
        openTeam();
        m_store->authorizeSpending(1.0);
        m_store->talkTo(QStringLiteral("writer"));
        QCOMPARE(replyFromAgent(QStringLiteral("ASK-first")), QStringLiteral("writer heard first"));
        QCOMPARE(m_store->talkMessages().size(), 2);

        const Map replaced = m_store->applyAll({
            command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("writer")}}),
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("name"), QStringLiteral("Writer")}, {QStringLiteral("personality"), QStringLiteral("VOICE-writer. Someone new.")}}),
        }, QStringLiteral("person"), -1);
        QVERIFY2(replaced.value(QStringLiteral("ok")).toBool(), qPrintable(replaced.value(QStringLiteral("message")).toString()));
        QVERIFY(m_store->talkMessages().isEmpty());
        QVERIFY(m_store->talkTarget().isEmpty());

        // The new member's own conversation starts empty.
        m_store->talkTo(QStringLiteral("writer"));
        QVERIFY(m_store->talkMessages().isEmpty());

        // Undo brings the first writer back; talking to it shows its own.
        m_store->undo();
        QVERIFY(m_store->talkTarget().isEmpty() || m_store->talkMessages().size() == 2);
        m_store->talkTo(QString());
        m_store->talkTo(QStringLiteral("writer"));
        QCOMPARE(m_store->talkMessages().size(), 2);
    }

    void aRenamedAgentKeepsItsConversation()
    {
        openTeam();
        m_store->authorizeSpending(1.0);
        m_store->talkTo(QStringLiteral("writer"));
        QCOMPARE(replyFromAgent(QStringLiteral("ASK-first")), QStringLiteral("writer heard first"));
        QVERIFY(m_store->apply(command(QStringLiteral("agent.rename"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("newId"), QStringLiteral("author")}})).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->talkTarget(), QStringLiteral("author"));
        QCOMPARE(m_store->talkMessages().size(), 2);
    }

    // --- Spending ----------------------------------------------------------------

    void nothingPaidIsSentWithoutTheLimitAndNoToolCanSetIt()
    {
        openTeam();
        QVERIFY(m_store->costProfile().value(QStringLiteral("paid")).toBool());

        // A test and a private message are both refused, with nothing sent.
        const Map test = m_store->startTest(QStringLiteral("ASK-anything"));
        QVERIFY(!test.value(QStringLiteral("ok")).toBool());
        QCOMPARE(test.value(QStringLiteral("code")).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));
        m_store->talkTo(QStringLiteral("writer"));
        QCOMPARE(replyFromAgent(QStringLiteral("ASK-hello")), QStringLiteral("REFUSED PAID_NOT_AUTHORIZED"));
        QVERIFY(m_store->talkMessages().isEmpty());

        // The conversation can ask for a test; it is refused the same way.
        const Map asked = m_store->handleRequest(request(QStringLiteral("test"), {{QStringLiteral("objective"), QStringLiteral("ASK-anything")}, {QStringLiteral("repeats"), 1}}));
        QVERIFY(!asked.value(QStringLiteral("ok")).toBool());
        QCOMPARE(asked.value(QStringLiteral("code")).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));

        // No action the conversation can name turns spending on.
        for (const QString &action : {QStringLiteral("authorize"), QStringLiteral("authorizeSpending"), QStringLiteral("spending"), QStringLiteral("allow_spending"), QStringLiteral("set_spending")}) {
            const Map tried = m_store->handleRequest(request(action, {{QStringLiteral("dollars"), 5}, {QStringLiteral("limit"), 5}, {QStringLiteral("allowed"), true}}));
            QVERIFY(!tried.value(QStringLiteral("ok")).toBool());
        }
        QCOMPARE(m_store->spending().value(QStringLiteral("allowed")).toBool(), false);
        // Nor does a field smuggled into an ordinary action.
        m_store->handleRequest(request(QStringLiteral("test"), {{QStringLiteral("objective"), QStringLiteral("ASK-x")}, {QStringLiteral("authorization"), Map{{QStringLiteral("paid"), true}, {QStringLiteral("maxSpendMicros"), 5000000}}}, {QStringLiteral("spendingAllowed"), true}}));
        QCOMPARE(m_store->spending().value(QStringLiteral("allowed")).toBool(), false);
        QTest::qWait(300);
        QCOMPARE(m_seen->requests.load(), 0);

        // The tools' own schemas offer nothing of the kind.
        for (const QString &id : AITools::toolIds()) {
            if (!id.startsWith(QStringLiteral("studio_"))) {
                continue;
            }
            const QString schema = json(AITools::findTool(id)->schema).toLower();
            QVERIFY2(!schema.contains(QStringLiteral("authoriz")) && !schema.contains(QStringLiteral("spend")) && !schema.contains(QStringLiteral("conversation")), qPrintable(id));
        }

        // The person sets a limit: now it runs.
        m_store->authorizeSpending(0.5);
        QCOMPARE(replyFromAgent(QStringLiteral("ASK-hello")), QStringLiteral("writer heard hello"));
        QVERIFY(m_seen->requests.load() > 0);

        // Taking it back refuses again.
        m_store->revokeSpending();
        QCOMPARE(replyFromAgent(QStringLiteral("ASK-again")), QStringLiteral("REFUSED PAID_NOT_AUTHORIZED"));
    }

    // --- Runs ----------------------------------------------------------------------

    void aRunKeepsTheDefinitionItStartedWith()
    {
        openTeam();
        m_store->authorizeSpending(1.0);
        m_seen->hold = true;
        const Map started = m_store->startTest(QStringLiteral("ASK-report"));
        QVERIFY2(started.value(QStringLiteral("ok")).toBool(), qPrintable(json(started)));
        const QString runId = started.value(QStringLiteral("runIds")).toStringList().value(0);
        QVERIFY(!runId.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(m_seen->requests.load(), 1, 15000);
        const QString pinned = m_store->run(runId).value(QStringLiteral("definitionHash")).toString();
        QVERIFY(!pinned.isEmpty());
        QCOMPARE(m_store->activeRunCount(), 1);
        // The lead is lit because its task is really running.
        QTRY_COMPARE_WITH_TIMEOUT(m_store->activity().value(QStringLiteral("lead")).toString(), QStringLiteral("running"), 5000);

        // Editing the draft while it runs changes the draft, not the run.
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("lead")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("VOICE-changed. Different now.")}})).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->run(runId).value(QStringLiteral("definitionHash")).toString(), pinned);
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY(m_seen->systems.first().contains(QStringLiteral("VOICE-lead")));
        }

        // Stopping it ends it as cancelled and puts the lights out.
        QSignalSpy finished(m_store.get(), &StudioStore::runFinished);
        m_store->cancelRun(runId);
        QVERIFY(finished.wait(15000));
        QCOMPARE(m_store->run(runId).value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));
        QCOMPARE(m_store->activeRunCount(), 0);
        QVERIFY(m_store->activity().isEmpty());
        QCOMPARE(m_store->run(runId).value(QStringLiteral("definitionHash")).toString(), pinned);
    }

    void aTestReportsItsOutcomeUsageAndWhoDidWhat()
    {
        openTeam();
        m_store->authorizeSpending(1.0);
        QSignalSpy finished(m_store.get(), &StudioStore::runFinished);
        const Map started = m_store->startTest(QStringLiteral("ASK-summary"), {{QStringLiteral("repeats"), 2}});
        QVERIFY2(started.value(QStringLiteral("ok")).toBool(), qPrintable(json(started)));
        QCOMPARE(started.value(QStringLiteral("runIds")).toStringList().size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 30000);
        for (const QString &runId : started.value(QStringLiteral("runIds")).toStringList()) {
            const Map run = m_store->run(runId);
            QCOMPARE(run.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
            const Map result = run.value(QStringLiteral("result")).toMap();
            QVERIFY(!result.value(QStringLiteral("tasks")).toList().isEmpty());
            QVERIFY(result.contains(QStringLiteral("usage")));
            QVERIFY(result.contains(QStringLiteral("latencyMs")));
            QVERIFY(!run.value(QStringLiteral("models")).toMap().isEmpty());
        }
        // The conversation can read results, and they say which draft ran.
        const Map results = m_store->handleRequest(request(QStringLiteral("results")));
        QVERIFY(results.value(QStringLiteral("ok")).toBool());
        QVERIFY(json(results).contains(QStringLiteral("completed")));
        QCOMPARE(rows(QStringLiteral("agent_tasks")), 0);
    }

    // --- Kept ------------------------------------------------------------------------

    void theDraftAndItsHistorySurviveARestart()
    {
        openTeam();
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("Kept")}})).value(QStringLiteral("ok")).toBool());
        const QString draftId = m_store->draftId();
        const QString text = m_store->yaml();
        const Map version = m_store->saveVersion(QStringLiteral("first"));
        QVERIFY(version.value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("writer")}, {QStringLiteral("field"), QStringLiteral("role")}, {QStringLiteral("value"), QStringLiteral("After the version")}})).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->dirty());
        m_store->shutdown();
        m_store.reset();
        QVERIFY(writesLanded());

        m_store = newStore();
        QTRY_VERIFY_WITH_TIMEOUT(!m_store->drafts().isEmpty(), 5000);
        QVERIFY(m_store->openDraft(draftId));
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("After the version"));
        QCOMPARE(m_store->savedVersion(), 1);
        QVERIFY(m_store->dirty());
        // Undo still works after the restart, back to the saved text.
        QVERIFY(m_store->canUndo());
        m_store->undo();
        QCOMPARE(m_store->yaml(), text);
        QVERIFY(!m_store->dirty());

        // Restoring a version is itself an undoable edit.
        m_store->redo();
        QVERIFY(m_store->restoreVersion(1).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("Kept"));
        m_store->undo();
        QCOMPARE(m_store->agent(QStringLiteral("writer")).value(QStringLiteral("role")).toString(), QStringLiteral("After the version"));
    }

    void variantsSwitchWithoutLosingTextAndCompareInATest()
    {
        openTeam();
        const QString target = QStringLiteral("@reviewer.personality");
        QVERIFY(m_store->apply(command(QStringLiteral("variant.save"), {{QStringLiteral("target"), target}, {QStringLiteral("name"), QStringLiteral("thorough")}})).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->apply(command(QStringLiteral("variant.save"), {{QStringLiteral("target"), target}, {QStringLiteral("name"), QStringLiteral("concise")}, {QStringLiteral("value"), QStringLiteral("VOICE-concise. Be brief.")}})).value(QStringLiteral("ok")).toBool());
        // Unsaved typing, then a switch: the typing is kept as a variant.
        QVERIFY(m_store->apply(command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("VOICE-scratch. Typed and not saved.")}})).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->apply(command(QStringLiteral("variant.use"), {{QStringLiteral("target"), target}, {QStringLiteral("name"), QStringLiteral("concise")}})).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->fieldText(QStringLiteral("reviewer"), QStringLiteral("personality")), QStringLiteral("VOICE-concise. Be brief."));
        bool kept = false;
        for (const QVariant &variant : m_store->variants(QStringLiteral("reviewer"), QStringLiteral("personality"))) {
            kept = kept || variant.toMap().value(QStringLiteral("value")).toString().contains(QStringLiteral("VOICE-scratch"));
        }
        QVERIFY(kept);

        // The same task against both: one run each, and the draft unchanged.
        m_store->authorizeSpending(1.0);
        const QString before = m_store->yaml();
        QSignalSpy finished(m_store.get(), &StudioStore::runFinished);
        const Map started = m_store->startTest(QStringLiteral("ASK-compare"), {{QStringLiteral("compare"), Map{{QStringLiteral("target"), target}, {QStringLiteral("names"), QStringList{QStringLiteral("thorough"), QStringLiteral("concise")}}}}});
        QVERIFY2(started.value(QStringLiteral("ok")).toBool(), qPrintable(json(started)));
        const QStringList runIds = started.value(QStringLiteral("runIds")).toStringList();
        QCOMPARE(runIds.size(), 2);
        QCOMPARE(m_store->yaml(), before);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 30000);
        QCOMPARE(m_store->run(runIds.at(0)).value(QStringLiteral("label")).toString(), QStringLiteral("thorough"));
        QCOMPARE(m_store->run(runIds.at(1)).value(QStringLiteral("label")).toString(), QStringLiteral("concise"));
        QVERIFY(m_store->run(runIds.at(0)).value(QStringLiteral("definitionHash")) != m_store->run(runIds.at(1)).value(QStringLiteral("definitionHash")));
        QCOMPARE(m_store->run(runIds.at(0)).value(QStringLiteral("groupId")), m_store->run(runIds.at(1)).value(QStringLiteral("groupId")));
    }

    // --- The tools the model holds ---------------------------------------------------

    void theToolsRefuseWhatTheyMustAndPassOnTheStudiosRefusals()
    {
        openTeam();
        Studio::Gateway::install([this](const Map &asked) { return m_store->handleRequest(asked); });
        AITools::Context context;
        const AITools::Definition *edit = AITools::findTool(QStringLiteral("studio_edit"));
        QVERIFY(edit);
        const auto codeOf = [&](const Map &input) -> QString {
            try {
                edit->run(edit->parse(input), context);
            } catch (const AITools::ToolError &error) {
                return error.code();
            } catch (const AITools::Input::InvalidInput &) {
                return QStringLiteral("invalid_input");
            }
            return QStringLiteral("ok");
        };
        const int revision = m_store->revision();
        const QString before = m_store->yaml();
        // Not JSON, the camera, and the whole-document replacement.
        QCOMPARE(codeOf({{QStringLiteral("draft_id"), m_store->draftId()}, {QStringLiteral("expected_revision"), revision}, {QStringLiteral("commands"), QStringLiteral("remove the lead")}}), QStringLiteral("invalid_input"));
        QCOMPARE(codeOf({{QStringLiteral("draft_id"), m_store->draftId()}, {QStringLiteral("expected_revision"), revision}, {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"layout.view\",\"snap\":false}]")}}), QStringLiteral("invalid_input"));
        QCOMPARE(codeOf({{QStringLiteral("draft_id"), m_store->draftId()}, {QStringLiteral("expected_revision"), revision}, {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"document.replace\",\"document\":{}}]")}}), QStringLiteral("invalid_input"));
        // A stale revision comes back as the Studio's own refusal.
        QCOMPARE(codeOf({{QStringLiteral("draft_id"), m_store->draftId()}, {QStringLiteral("expected_revision"), revision - 1}, {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"agent.remove\",\"id\":\"lead\"}]")}}), QStringLiteral("STALE_DRAFT"));
        QCOMPARE(m_store->yaml(), before);
        // A real edit applies, as the assistant, and can be undone.
        QCOMPARE(codeOf({{QStringLiteral("draft_id"), m_store->draftId()}, {QStringLiteral("expected_revision"), revision}, {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"agent.set\",\"id\":\"lead\",\"field\":\"role\",\"value\":\"Plans\"}]")}}), QStringLiteral("ok"));
        QCOMPARE(m_store->agent(QStringLiteral("lead")).value(QStringLiteral("role")).toString(), QStringLiteral("Plans"));
        QCOMPARE(m_store->lastChange().value(QStringLiteral("origin")).toString(), QStringLiteral("assistant"));
        m_store->undo();
        QCOMPARE(m_store->yaml(), before);

        // A paid test through the tool is refused before anything is sent.
        const AITools::Definition *test = AITools::findTool(QStringLiteral("studio_test"));
        QString code;
        try {
            test->run(test->parse(Map{{QStringLiteral("objective"), QStringLiteral("ASK-x")}, {QStringLiteral("repeats"), 1}, {QStringLiteral("compare_target"), QString()}, {QStringLiteral("compare_variants"), List{}}}), context);
        } catch (const AITools::ToolError &error) {
            code = error.code();
        } catch (const AITools::Input::InvalidInput &invalid) {
            code = json(invalid.issue);
        }
        QCOMPARE(code, QStringLiteral("PAID_NOT_AUTHORIZED"));
        QCOMPARE(m_seen->requests.load(), 0);

        // "Let me talk to the reviewer": the tool switches the recipient and
        // gets nothing of the conversation back.
        const AITools::Definition *session = AITools::findTool(QStringLiteral("studio_session"));
        Map talk;
        try {
            talk = session->run(session->parse(Map{{QStringLiteral("action"), QStringLiteral("talk")}, {QStringLiteral("title"), QString()}, {QStringLiteral("kind"), QString()}, {QStringLiteral("layout"), QString()}, {QStringLiteral("reference"), QStringLiteral("@reviewer")}, {QStringLiteral("commands"), QString()}}), context);
        } catch (const AITools::Input::InvalidInput &invalid) {
            QFAIL(qPrintable(json(invalid.issue)));
        }
        QVERIFY(talk.value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->talkTarget(), QStringLiteral("reviewer"));
        QVERIFY(!talk.contains(QStringLiteral("messages")));
        Studio::Gateway::install({});

        // Without the Studio, every tool is refused rather than guessing.
        code.clear();
        try {
            edit->run(edit->parse(Map{{QStringLiteral("draft_id"), QStringLiteral("gone")}, {QStringLiteral("expected_revision"), 1}, {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"layout.arrange\"}]")}}), context);
        } catch (const AITools::ToolError &error) {
            code = error.code();
        }
        QCOMPARE(code, QStringLiteral("UNAVAILABLE"));
    }

    // The Moon Gazette: a conversation in the Studio asks for a team and the
    // assistant's tool call goes through the same gate a real turn meets.
    void aStudioConversationBuildsATeamThroughTheRealGate()
    {
        Studio::Gateway::install([this](const Map &asked) { return m_store->handleRequest(asked); });
        const auto uninstall = qScopeGuard([] { Studio::Gateway::install({}); });
        CoreDatabase database;
        database.open(m_databasePath);
        database.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        const QString commands = json(List{
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("nova")}, {QStringLiteral("name"), QStringLiteral("Nova")}, {QStringLiteral("role"), QStringLiteral("Editor in chief")}, {QStringLiteral("coordinator"), true}}),
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("pip")}, {QStringLiteral("name"), QStringLiteral("Pip")}, {QStringLiteral("role"), QStringLiteral("Lunar reporter")}}),
            command(QStringLiteral("agent.add"), {{QStringLiteral("id"), QStringLiteral("dusty")}, {QStringLiteral("name"), QStringLiteral("Dusty")}, {QStringLiteral("role"), QStringLiteral("Space forecaster")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("nova")}, {QStringLiteral("to"), QStringLiteral("pip")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
            command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("nova")}, {QStringLiteral("to"), QStringLiteral("dusty")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
        });
        const Map input{
            {QStringLiteral("action"), QStringLiteral("create")}, {QStringLiteral("title"), QStringLiteral("Moon Gazette")}, {QStringLiteral("kind"), QStringLiteral("swarm")},
            {QStringLiteral("layout"), QStringLiteral("workbench")}, {QStringLiteral("reference"), QString()}, {QStringLiteral("commands"), commands},
        };
        AITools::Context context;
        context.database = &database;
        context.runId = QStringLiteral("run");
        context.chatId = QStringLiteral("chat");
        const auto attempt = [&]() -> QString {
            try {
                AITools::execute(context, QStringLiteral("studio_session"), input);
            } catch (const AITools::ToolError &error) {
                return error.code();
            }
            return QStringLiteral("ok");
        };
        // Outside the Studio's conversation nothing is built, whatever the
        // agent may do; inside it, the agent needs "Edit drafts".
        context.grantedPermissions = AgentPolicy::permissionIds();
        QCOMPARE(attempt(), QStringLiteral("permission_denied"));
        QVERIFY(m_store->title() != QStringLiteral("Moon Gazette"));
        context.studio = true;
        context.grantedPermissions.removeAll(AgentPolicy::studioEdit);
        QCOMPARE(attempt(), QStringLiteral("permission_denied"));
        QVERIFY(m_store->title() != QStringLiteral("Moon Gazette"));

        // What an agent has when nobody changed its permissions is enough.
        context.grantedPermissions = AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList();
        QCOMPARE(attempt(), QStringLiteral("ok"));
        QCOMPARE(m_store->title(), QStringLiteral("Moon Gazette"));
        QCOMPARE(m_store->agentCount(), 3);
        QCOMPARE(m_store->edges()->count(), 2);
        QVERIFY(m_store->executable());

        // The draft is shown to the conversation in the Studio and no other.
        m_store->setChatId(QStringLiteral("chat"));
        QVERIFY(StudioTools::snapshot(QStringLiteral("chat")).contains(QStringLiteral("Moon Gazette")));
        QVERIFY(StudioTools::snapshot(QStringLiteral("elsewhere")).isEmpty());
        m_store->setChatId(QString());
        QVERIFY(StudioTools::snapshot(QStringLiteral("chat")).isEmpty());
        // Building it allowed no spending.
        QVERIFY(!state().value(QStringLiteral("spendingAllowed")).toBool());
    }

    void aDescribedTeamArrivesBuiltAndOpensTheStudio()
    {
        QSignalSpy requested(m_store.get(), &StudioStore::studioRequested);
        const Map created = m_store->handleRequest(request(QStringLiteral("create"), {
            {QStringLiteral("title"), QStringLiteral("Research department")},
            {QStringLiteral("kind"), QStringLiteral("swarm")},
            {QStringLiteral("layout"), QStringLiteral("immersive")},
            {QStringLiteral("commands"), List{
                command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Head of research")}, {QStringLiteral("coordinator"), true}}),
                command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Analyst")}}),
                command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("head-of-research")}, {QStringLiteral("to"), QStringLiteral("analyst")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}),
            }},
        }));
        QVERIFY2(created.value(QStringLiteral("ok")).toBool(), qPrintable(json(created)));
        QVERIFY(m_store->isOpen());
        QCOMPARE(m_store->title(), QStringLiteral("Research department"));
        QCOMPARE(m_store->agentCount(), 2);
        QCOMPARE(m_store->edges()->count(), 1);
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.first().first().toString(), QStringLiteral("immersive"));
        // The conversation that asked carries on; coming in from the top bar
        // starts a new one.
        QCOMPARE(requested.first().at(1).toBool(), false);
        m_store->enter(QStringLiteral("swarm"));
        QCOMPARE(requested.size(), 2);
        QCOMPARE(requested.last().at(1).toBool(), true);
        // Every agent has a place on the canvas without anyone dragging it.
        for (int row = 0; row < m_store->nodes()->count(); ++row) {
            QVERIFY(m_store->nodes()->get(row).contains(QStringLiteral("x")));
        }

        // A team that can't be built leaves no half-made draft open.
        const QString openBefore = m_store->draftId();
        const Map failed = m_store->handleRequest(request(QStringLiteral("create"), {
            {QStringLiteral("title"), QStringLiteral("Broken")},
            {QStringLiteral("commands"), List{command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("a")}, {QStringLiteral("to"), QStringLiteral("b")}, {QStringLiteral("kind"), QStringLiteral("delegates")}})}},
        }));
        QVERIFY(!failed.value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->title() != QStringLiteral("Broken"));
        Q_UNUSED(openBefore)
    }

    void theMessagesThatOpenTheStudio()
    {
        QVERIFY(StudioTools::asksForStudio(QStringLiteral("Create a research department with three agents")));
        QVERIFY(StudioTools::asksForStudio(QStringLiteral("I need a team that reviews pull requests")));
        QVERIFY(StudioTools::asksForStudio(QStringLiteral("design a swarm for release notes")));
        QVERIFY(StudioTools::asksForStudio(QStringLiteral("open the agent studio")));
        QVERIFY(StudioTools::asksForStudio(QStringLiteral("set up two agents, a writer and a critic")));
        QVERIFY(!StudioTools::asksForStudio(QStringLiteral("Create an agent that reviews my prose")));
        QVERIFY(!StudioTools::asksForStudio(QStringLiteral("summarise the notes from the team meeting")));
        QVERIFY(!StudioTools::asksForStudio(QStringLiteral("what did the department say about budgets?")));
    }
};

QTEST_GUILESS_MAIN(StudioStoreTest)
#include "studio_store_test.moc"
