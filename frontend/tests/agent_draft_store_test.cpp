// The Agent editor's draft (AgentDraftStore) over the real Core runtime and
// the real lab with a scripted model. One draft serves the Workbench sheet,
// the Studio inspector and the conversation beside them:
//
//   - the conversation edits only the draft it read, at the revision it
//     read (finding 3), and never permissions, approvals or budgets
//   - only the chat the editor is open beside reaches the draft
//   - a save that started before someone else's is refused, and keeps
//     both versions to choose from (finding 11)
//   - Try runs the unsaved draft, never the saved Agent (finding 10), and
//     nothing paid is sent without the person's limit
#include "support/scripted_agents.h"

#include "App/Domains/Agent/agent_draft_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QMutex>
#include <QTemporaryDir>
#include <QJSEngine>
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

Map set(const QString &field, const QVariant &value)
{
    return command(QStringLiteral("agent.set"), {{QStringLiteral("field"), field}, {QStringLiteral("value"), value}});
}

struct Seen
{
    QMutex mutex;
    QStringList systems;
    std::atomic<int> requests{0};
};

const QString chat = QStringLiteral("chat-beside-the-editor");
}

class AgentDraftStoreTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    std::unique_ptr<CoreRuntime> m_core;
    std::unique_ptr<AgentDraftStore> m_store;
    std::shared_ptr<Seen> m_seen = std::make_shared<Seen>();

    Map edit(const Map &fields)
    {
        Map asked = fields;
        asked.insert(QStringLiteral("action"), QStringLiteral("edit"));
        if (!asked.contains(QStringLiteral("chatId"))) {
            asked.insert(QStringLiteral("chatId"), chat);
        }
        return m_store->handleRequest(asked);
    }

    Map read()
    {
        return m_store->handleRequest({{QStringLiteral("action"), QStringLiteral("read")}, {QStringLiteral("chatId"), chat}});
    }

    QString saveAndWait()
    {
        QSignalSpy saved(m_store.get(), &AgentDraftStore::agentSaved);
        m_store->save();
        QTest::qWaitFor([this] { return !m_store->saving(); }, 10000);
        if (!saved.isEmpty()) {
            return {};
        }
        return m_store->conflict().isEmpty() ? m_store->errorMessage() : QStringLiteral("CONFLICT");
    }

    Map saveAgent(const QString &name, const QString &role)
    {
        CoreDatabase database;
        database.open(m_databasePath);
        return AgentRepository::createAgent(database, {{QStringLiteral("name"), name}, {QStringLiteral("role"), role}});
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_databasePath = QDir(m_directory.path()).filePath(QStringLiteral("archivist.db"));
        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
    }

    void cleanupTestCase()
    {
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
        m_store = std::make_unique<AgentDraftStore>();
        const std::shared_ptr<Seen> seen = m_seen;
        m_store->setLabModelFactory([seen](QNetworkAccessManager *) -> std::unique_ptr<TaskModel> {
            auto log = std::make_shared<ScriptedAgents::ModelLog>();
            log->script = [seen](const ScriptedAgents::Request &request) -> std::optional<TaskModel::Outcome> {
                {
                    QMutexLocker lock(&seen->mutex);
                    seen->systems.append(request.system);
                }
                seen->requests.fetch_add(1);
                const QString voice = ScriptedAgents::firstMatch(request.system, QStringLiteral("VOICE-(\\w+)"));
                return ScriptedAgents::text(ScriptedAgents::result(QStringLiteral("%1 answered").arg(voice), ScriptedAgents::criterionOf(request), true));
            };
            return std::make_unique<ScriptedAgents::ScriptedModel>(log);
        });
        m_store->start(m_databasePath, m_directory.path());
        QMutexLocker lock(&m_seen->mutex);
        m_seen->systems.clear();
        m_seen->requests = 0;
    }

    void theConversationEditsOnlyTheDraftItRead()
    {
        QVERIFY(m_store->openNew(QStringLiteral("blank"), chat).value(QStringLiteral("ok")).toBool());
        const Map state = read();
        QVERIFY(state.value(QStringLiteral("ok")).toBool());
        const QString draftId = state.value(QStringLiteral("draftId")).toString();
        const int revision = state.value(QStringLiteral("revision")).toInt();

        // Another chat can't reach it.
        const Map elsewhere = edit({{QStringLiteral("chatId"), QStringLiteral("another-chat")}, {QStringLiteral("draftId"), draftId}, {QStringLiteral("expectedRevision"), revision}, {QStringLiteral("commands"), List{set(QStringLiteral("role"), QStringLiteral("x"))}}});
        QCOMPARE(elsewhere.value(QStringLiteral("code")).toString(), QStringLiteral("NO_DRAFT"));

        // The right revision of another draft is still refused.
        const Map otherDraft = edit({{QStringLiteral("draftId"), QStringLiteral("not-this-one")}, {QStringLiteral("expectedRevision"), revision}, {QStringLiteral("commands"), List{set(QStringLiteral("role"), QStringLiteral("x"))}}});
        QCOMPARE(otherDraft.value(QStringLiteral("code")).toString(), QStringLiteral("STALE_DRAFT"));

        // The person edits; the conversation's read is now stale.
        QVERIFY(m_store->set(QStringLiteral("role"), QStringLiteral("Mine")).value(QStringLiteral("ok")).toBool());
        const Map stale = edit({{QStringLiteral("draftId"), draftId}, {QStringLiteral("expectedRevision"), revision}, {QStringLiteral("commands"), List{set(QStringLiteral("role"), QStringLiteral("Theirs"))}}});
        QCOMPARE(stale.value(QStringLiteral("code")).toString(), QStringLiteral("STALE_REVISION"));
        QCOMPARE(m_store->definition().value(QStringLiteral("role")).toString(), QStringLiteral("Mine"));

        // Permissions and budgets are the person's to change.
        const int current = read().value(QStringLiteral("revision")).toInt();
        const Map grant = edit({{QStringLiteral("draftId"), draftId}, {QStringLiteral("expectedRevision"), current}, {QStringLiteral("commands"), List{set(QStringLiteral("permissions"), List{AgentPolicy::modelsPaid})}}});
        QCOMPARE(grant.value(QStringLiteral("code")).toString(), QStringLiteral("permission_denied"));

        // A current edit applies, says who made it, and is one undo step.
        const Map applied = edit({{QStringLiteral("draftId"), draftId}, {QStringLiteral("expectedRevision"), current}, {QStringLiteral("commands"), List{
            set(QStringLiteral("personality"), QStringLiteral("Wry.")),
            command(QStringLiteral("trait.set"), {{QStringLiteral("extension"), QStringLiteral("hexaco")}, {QStringLiteral("trait"), QStringLiteral("openness")}, {QStringLiteral("value"), 0.9}}),
        }}});
        QVERIFY2(applied.value(QStringLiteral("ok")).toBool(), qPrintable(applied.value(QStringLiteral("message")).toString()));
        QCOMPARE(m_store->lastChange().value(QStringLiteral("source")).toString(), QStringLiteral("conversation"));
        m_store->undo();
        QCOMPARE(m_store->definition().value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString(), QString());
        QCOMPARE(m_store->definition().value(QStringLiteral("role")).toString(), QStringLiteral("Mine"));
        m_store->close(true);
    }

    // Audit finding 5: YAML text taken at an older revision never replaces
    // a newer draft unasked, permissions included; applying it over the
    // newer draft is an explicit choice, and can be undone.
    void staleYamlNeverOverwritesANewerEdit()
    {
        QVERIFY(m_store->openNew(QStringLiteral("blank"), chat).value(QStringLiteral("ok")).toBool());
        const int base = m_store->revision();
        QString text = m_store->yaml();
        text.replace(QStringLiteral("role: \"\""), QStringLiteral("role: From the YAML"));
        QVERIFY(text.contains(QStringLiteral("From the YAML")));

        // Meanwhile the person removes a permission in the editor.
        QStringList permissions = m_store->definition().value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList();
        QVERIFY(!permissions.isEmpty());
        const QString removed = permissions.takeFirst();
        QVERIFY(m_store->set(QStringLiteral("permissions"), permissions).value(QStringLiteral("ok")).toBool());

        const Map stale = m_store->applyYaml(text, base);
        QCOMPARE(stale.value(QStringLiteral("code")).toString(), QStringLiteral("STALE_YAML"));
        QVERIFY(!m_store->definition().value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList().contains(removed));
        QVERIFY(m_store->definition().value(QStringLiteral("role")).toString().isEmpty());

        // Applied on purpose, over the newer draft: one undo step back.
        const Map over = m_store->applyYaml(text, m_store->revision());
        QVERIFY2(over.value(QStringLiteral("ok")).toBool(), qPrintable(over.value(QStringLiteral("message")).toString()));
        QCOMPARE(m_store->definition().value(QStringLiteral("role")).toString(), QStringLiteral("From the YAML"));
        m_store->undo();
        QVERIFY(!m_store->definition().value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList().contains(removed));
        m_store->close(true);
    }

    // The editor's Skills section: one setting, validated, undoable, and
    // part of the YAML.
    void theSkillsSettingIsEditedAndChecked()
    {
        QVERIFY(m_store->openNew(QStringLiteral("blank"), chat).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->definition().value(QStringLiteral("skills")).toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("auto"));
        const Map chosen = m_store->set(QStringLiteral("skills"), Map{{QStringLiteral("mode"), QStringLiteral("assigned")},
                                                                     {QStringLiteral("assigned"), QStringList{QStringLiteral("review-diff")}},
                                                                     {QStringLiteral("pinned"), Map{}}});
        QVERIFY2(chosen.value(QStringLiteral("ok")).toBool(), qPrintable(chosen.value(QStringLiteral("message")).toString()));
        const Map skills = m_store->definition().value(QStringLiteral("skills")).toMap();
        QCOMPARE(skills.value(QStringLiteral("mode")).toString(), QStringLiteral("assigned"));
        QCOMPARE(skills.value(QStringLiteral("assigned")).toStringList(), QStringList{QStringLiteral("review-diff")});
        QVERIFY(m_store->yaml().contains(QStringLiteral("review-diff")));

        // As the editor's QML sends it: a JavaScript object (a QJSValue).
        QJSEngine engine;
        const QJSValue fromQml = engine.evaluate(QStringLiteral("({ mode: 'auto', assigned: ['review-diff', 'verify-solution'], pinned: {} })"));
        const Map viaQml = m_store->set(QStringLiteral("skills"), QVariant::fromValue(fromQml));
        QVERIFY2(viaQml.value(QStringLiteral("ok")).toBool() && !viaQml.contains(QStringLiteral("code")), qPrintable(viaQml.value(QStringLiteral("message")).toString()));
        QCOMPARE(m_store->definition().value(QStringLiteral("skills")).toMap().value(QStringLiteral("assigned")).toStringList().size(), 2);
        QVERIFY(m_store->set(QStringLiteral("skills"), Map{{QStringLiteral("mode"), QStringLiteral("assigned")}, {QStringLiteral("assigned"), QStringList{QStringLiteral("review-diff")}}})
                    .value(QStringLiteral("ok")).toBool());

        QVERIFY(!m_store->set(QStringLiteral("skills"), Map{{QStringLiteral("mode"), QStringLiteral("always")}}).value(QStringLiteral("ok")).toBool());
        QVERIFY(!m_store->set(QStringLiteral("skills"), Map{{QStringLiteral("assigned"), QStringList{QStringLiteral("Bad Name")}}}).value(QStringLiteral("ok")).toBool());
        QCOMPARE(m_store->definition().value(QStringLiteral("skills")).toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("assigned"));

        m_store->undo();
        QCOMPARE(m_store->definition().value(QStringLiteral("skills")).toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("auto"));
        m_store->close(true);

        // Saved with the Agent, and read back from the database.
        const QString agentId = saveAgent(QStringLiteral("Reviewer"), QStringLiteral("Reviews changes.")).value(QStringLiteral("id")).toString();
        QVERIFY(m_store->openAgent(agentId, chat).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->set(QStringLiteral("skills"), Map{{QStringLiteral("mode"), QStringLiteral("off")}}).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->dirty());
        QCOMPARE(saveAndWait(), QString());
        CoreDatabase database;
        database.open(m_databasePath);
        QCOMPARE(AgentRepository::agentById(database, agentId)->value(QStringLiteral("skills")).toMap().value(QStringLiteral("mode")).toString(), QStringLiteral("off"));
        m_store->close(true);
    }

    void aSaveThatStartedBeforeAnotherIsRefusedAndKeepsBoth()
    {
        const Map agent = saveAgent(QStringLiteral("Scout"), QStringLiteral("Finds things."));
        const QString agentId = agent.value(QStringLiteral("id")).toString();
        QVERIFY(m_store->openAgent(agentId, chat).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->set(QStringLiteral("instructions"), QStringLiteral("Mine.")).value(QStringLiteral("ok")).toBool());

        // Somewhere else saves first.
        QTest::qWait(5);
        {
            CoreDatabase database;
            database.open(m_databasePath);
            const Map after = AgentRepository::updateAgent(database, agentId, {{QStringLiteral("role"), QStringLiteral("Saved elsewhere.")}});
            QVERIFY(after.value(QStringLiteral("updatedAt")) != agent.value(QStringLiteral("updatedAt")));
        }
        QCOMPARE(saveAndWait(), QStringLiteral("CONFLICT"));
        QVERIFY(!m_store->conflict().isEmpty());
        QCOMPARE(m_store->conflict().value(QStringLiteral("theirs")).toMap().value(QStringLiteral("definition")).toMap().value(QStringLiteral("role")).toString(), QStringLiteral("Saved elsewhere."));
        // Nothing was overwritten, and the draft is still the person's.
        {
            CoreDatabase database;
            database.open(m_databasePath);
            QCOMPARE(AgentRepository::agentById(database, agentId)->value(QStringLiteral("instructions")).toString(), QString());
        }
        QCOMPARE(m_store->definition().value(QStringLiteral("instructions")).toString(), QStringLiteral("Mine."));

        // Keeping mine saves over the newer one on purpose.
        QSignalSpy saved(m_store.get(), &AgentDraftStore::agentSaved);
        m_store->keepMine();
        QVERIFY(saved.wait(10000));
        CoreDatabase database;
        database.open(m_databasePath);
        QCOMPARE(AgentRepository::agentById(database, agentId)->value(QStringLiteral("instructions")).toString(), QStringLiteral("Mine."));
        m_store->close(true);
    }

    void tryRunsTheUnsavedDraftAndNeedsALimit()
    {
        const Map agent = saveAgent(QStringLiteral("Mira"), QStringLiteral("Keeps the archive."));
        QVERIFY(m_store->openAgent(agent.value(QStringLiteral("id")).toString(), chat).value(QStringLiteral("ok")).toBool());
        QVERIFY(m_store->set(QStringLiteral("personality"), QStringLiteral("Unsaved. VOICE-unsaved")).value(QStringLiteral("ok")).toBool());

        // Paid and no limit: nothing is sent.
        const Map refused = m_store->sendTrial(QStringLiteral("Hello"));
        QCOMPARE(refused.value(QStringLiteral("code")).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));
        QCOMPARE(m_seen->requests.load(), 0);

        m_store->authorizeTrialSpending(0.5);
        QVERIFY(m_store->sendTrial(QStringLiteral("Hello")).value(QStringLiteral("ok")).toBool());
        QVERIFY(QTest::qWaitFor([this] { return !m_store->trialBusy(); }, 20000));
        const List messages = m_store->trialMessages();
        QVERIFY(!messages.isEmpty());
        QCOMPARE(messages.last().toMap().value(QStringLiteral("text")).toString(), QStringLiteral("unsaved answered"));
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY(m_seen->systems.first().contains(QStringLiteral("VOICE-unsaved")));
        }
        // The saved Agent is untouched.
        CoreDatabase database;
        database.open(m_databasePath);
        QCOMPARE(AgentRepository::agentById(database, agent.value(QStringLiteral("id")).toString())->value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString(), QString());

        // Audit finding 8: the limit was set for Mira. Another Agent starts
        // without one, and nothing is sent for it until the person sets one.
        m_store->close(true);
        const int sent = m_seen->requests.load();
        const Map other = saveAgent(QStringLiteral("Other"), QStringLiteral("Something else."));
        QVERIFY(m_store->openAgent(other.value(QStringLiteral("id")).toString(), chat).value(QStringLiteral("ok")).toBool());
        QVERIFY(!m_store->trialSpending().value(QStringLiteral("allowed")).toBool());
        QCOMPARE(m_store->sendTrial(QStringLiteral("Hello")).value(QStringLiteral("code")).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));
        QCOMPARE(m_seen->requests.load(), sent);
        m_store->close(true);
    }
};

QTEST_GUILESS_MAIN(AgentDraftStoreTest)
#include "agent_draft_store_test.moc"
