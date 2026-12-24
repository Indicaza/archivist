// Studio persistence and the lab that tries drafts out.
//
// The model is scripted (tests/support/scripted_agents.h); everything else
// is real: the repository, the disposable profile, HarnessRuns and the task
// runner. Nothing here can reach a provider.

#include "support/scripted_agents.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Studio/studio_document.h"
#include "Core/Domains/Studio/studio_lab.h"
#include "Core/Domains/Studio/studio_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QMutex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include "Core/Domains/Agents/agent_defaults.h"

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

Map must(const Map &document, const Map &cmd)
{
    const StudioCommands::Result result = StudioCommands::apply(document, cmd);
    if (!result.ok) {
        qFatal("command %s refused: %s", qPrintable(cmd.value(QStringLiteral("op")).toString()), qPrintable(result.message));
    }
    return result.document;
}

Map department()
{
    Map document = StudioDocument::blank(QStringLiteral("Software department"));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Architect")}}));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Developer")}}));
    document = must(document, command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Reviewer")}}));
    document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("architect")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
    document = must(document, command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("developer")}, {QStringLiteral("kind"), QStringLiteral("reviews")}}));
    return document;
}

QString codeOf(const std::function<void()> &work)
{
    try {
        work();
    } catch (const CoreError &error) {
        return error.details().value(QStringLiteral("code")).toString();
    }
    return {};
}

int rowCount(CoreDatabase &database, const QString &table)
{
    return database.prepare(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)).scalar().toInt();
}

// What the scripted model saw, readable from the test thread.
struct Seen
{
    QMutex mutex;
    QStringList systems;
    QStringList users;
    std::atomic<int> requests{0};
    std::atomic<bool> hold{false};
    std::atomic<bool> fail{false};
};
}

class CoreStudioLabTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_labRoot;
    std::unique_ptr<StudioLab> m_lab;
    std::shared_ptr<Seen> m_seen;

    StudioLabPlan::Authorization allowed(qint64 micros = 200000)
    {
        StudioLabPlan::Authorization authorization;
        authorization.paid = true;
        authorization.maxSpendMicros = micros;
        return authorization;
    }

    // -> [status, result, code, message]
    QList<QVariant> runToEnd(const StudioLab::Request &request)
    {
        QSignalSpy finished(m_lab.get(), &StudioLab::finished);
        m_lab->start(request);
        if (!finished.wait(20000)) {
            return {};
        }
        QList<QVariant> row = finished.takeFirst();
        row.removeFirst();
        return row;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_database.open(QDir(m_directory.path()).filePath(QStringLiteral("archivist.db")));
        m_database.runMigrations();
        m_labRoot = QDir(m_directory.path()).filePath(QStringLiteral("studio-lab"));
        m_seen = std::make_shared<Seen>();
        m_lab = std::make_unique<StudioLab>();
        m_lab->configure(m_labRoot, m_database.path());
        const std::shared_ptr<Seen> seen = m_seen;
        m_lab->setModelFactory([seen](QNetworkAccessManager *) -> std::unique_ptr<TaskModel> {
            auto log = std::make_shared<ScriptedAgents::ModelLog>();
            // The reply is built from what the request says: who the agent
            // is told it is, and the last line of what it was asked.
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
                if (seen->fail.load()) {
                    TaskModel::Outcome outcome;
                    outcome.ok = false;
                    outcome.message = QStringLiteral("The scripted provider refused.");
                    return outcome;
                }
                const QString voice = ScriptedAgents::firstMatch(request.system, QStringLiteral("VOICE-(\\w+)"));
                const QString asked = ScriptedAgents::firstMatch(request.user, QStringLiteral("ASK-(\\w+)"));
                return ScriptedAgents::text(ScriptedAgents::result(QStringLiteral("%1 heard %2").arg(voice, asked), ScriptedAgents::criterionOf(request), true));
            };
            return std::make_unique<ScriptedAgents::ScriptedModel>(log);
        });
    }

    void cleanupTestCase()
    {
        m_lab.reset();
    }

    void init()
    {
        QMutexLocker lock(&m_seen->mutex);
        m_seen->systems.clear();
        m_seen->users.clear();
        m_seen->requests = 0;
        m_seen->hold = false;
        m_seen->fail = false;
    }

    // --- Drafts and versions ---------------------------------------------

    void aStaleWriteIsRefusedAndChangesNothing()
    {
        const Map created = StudioRepository::createDraft(m_database, department());
        const QString id = created.value(QStringLiteral("id")).toString();
        QCOMPARE(created.value(QStringLiteral("revision")).toInt(), 1);
        QCOMPARE(created.value(QStringLiteral("title")).toString(), QStringLiteral("Software department"));

        const Map edited = must(created.value(QStringLiteral("document")).toMap(), command(QStringLiteral("agent.add"), {{QStringLiteral("name"), QStringLiteral("Tester")}}));
        const Map written = StudioRepository::writeDraft(m_database, id, 1, edited, {});
        QCOMPARE(written.value(QStringLiteral("revision")).toInt(), 2);

        // A second writer that still holds revision 1.
        const Map other = must(created.value(QStringLiteral("document")).toMap(), command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("reviewer")}}));
        QCOMPARE(codeOf([&] { StudioRepository::writeDraft(m_database, id, 1, other, {}); }), QStringLiteral("STALE_DRAFT"));
        const Map now = *StudioRepository::draft(m_database, id);
        QCOMPARE(now.value(QStringLiteral("revision")).toInt(), 2);
        QCOMPARE(StudioDocument::memberIds(now.value(QStringLiteral("document")).toMap()), StudioDocument::memberIds(edited));
        QCOMPARE(codeOf([&] { StudioRepository::saveVersion(m_database, id, 1); }), QStringLiteral("STALE_DRAFT"));
    }

    void versionsAreExplicitAndImmutable()
    {
        const Map created = StudioRepository::createDraft(m_database, department());
        const QString id = created.value(QStringLiteral("id")).toString();
        QVERIFY(created.value(QStringLiteral("dirty")).toBool());

        const Map first = StudioRepository::saveVersion(m_database, id, 1, QStringLiteral("First cut"));
        QCOMPARE(first.value(QStringLiteral("version")).toInt(), 1);
        QVERIFY(first.value(QStringLiteral("created")).toBool());
        QVERIFY(first.value(QStringLiteral("executable")).toBool());
        QVERIFY(!StudioRepository::draft(m_database, id)->value(QStringLiteral("dirty")).toBool());
        // Saving the same definition again makes no new version.
        const Map again = StudioRepository::saveVersion(m_database, id, 1);
        QVERIFY(!again.value(QStringLiteral("created")).toBool());
        QCOMPARE(StudioRepository::versions(m_database, id).size(), 1);

        // Moving a card is not a new definition; editing an agent is.
        const Map document = created.value(QStringLiteral("document")).toMap();
        const Map moved = must(document, command(QStringLiteral("layout.move"), {{QStringLiteral("positions"), Map{{QStringLiteral("developer"), Map{{QStringLiteral("x"), 40.0}, {QStringLiteral("y"), 15.0}}}}}}));
        QVERIFY(!StudioRepository::writeDraft(m_database, id, 1, moved, {}).value(QStringLiteral("dirty")).toBool());
        const Map renamed = must(moved, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("field"), QStringLiteral("name")}, {QStringLiteral("value"), QStringLiteral("Engineer")}}));
        QVERIFY(StudioRepository::writeDraft(m_database, id, 2, renamed, {}).value(QStringLiteral("dirty")).toBool());
        QCOMPARE(StudioRepository::saveVersion(m_database, id, 3).value(QStringLiteral("version")).toInt(), 2);

        // Version 1 still says what it said.
        const Map kept = StudioRepository::version(m_database, id, 1)->value(QStringLiteral("document")).toMap();
        QCOMPARE(StudioDocument::definitionHash(kept), StudioDocument::definitionHash(document));
        QCOMPARE(StudioDocument::member(kept, QStringLiteral("developer")).value(QStringLiteral("name")).toString(), QStringLiteral("Developer"));
    }

    void undoHistoryIsKeptWithTheDraftAndBounded()
    {
        const Map created = StudioRepository::createDraft(m_database, department());
        List undo;
        for (int index = 0; index < 120; ++index) {
            undo.append(Map{{QStringLiteral("summary"), QStringLiteral("step %1").arg(index)}, {QStringLiteral("document"), Map{}}});
        }
        const Map written = StudioRepository::writeDraft(m_database, created.value(QStringLiteral("id")).toString(), 1, created.value(QStringLiteral("document")).toMap(), {{QStringLiteral("undo"), undo}});
        const List kept = written.value(QStringLiteral("history")).toMap().value(QStringLiteral("undo")).toList();
        QVERIFY(kept.size() < 120);
        QCOMPARE(kept.last().toMap().value(QStringLiteral("summary")).toString(), QStringLiteral("step 119"));
    }

    // Finding 2: a private conversation belongs to the member's identity,
    // not its handle. A rename keeps it; a new member that reuses an old
    // handle doesn't inherit it.
    void conversationsBelongToOneAgent()
    {
        const QString id = StudioRepository::createDraft(m_database, department()).value(QStringLiteral("id")).toString();
        const QString reviewerUid = CoreValues::newId();
        const QString developerUid = CoreValues::newId();
        const Map reviewer = StudioRepository::conversationFor(m_database, id, QStringLiteral("reviewer"), reviewerUid);
        const Map developer = StudioRepository::conversationFor(m_database, id, QStringLiteral("developer"), developerUid);
        QVERIFY(reviewer.value(QStringLiteral("id")) != developer.value(QStringLiteral("id")));
        StudioRepository::appendMessage(m_database, reviewer.value(QStringLiteral("id")).toString(), QStringLiteral("user"), QStringLiteral("only the reviewer hears this"));
        QCOMPARE(StudioRepository::messages(m_database, reviewer.value(QStringLiteral("id")).toString()).size(), 1);
        QVERIFY(StudioRepository::messages(m_database, developer.value(QStringLiteral("id")).toString()).isEmpty());
        // The same conversation comes back; a rename keeps it.
        QCOMPARE(StudioRepository::conversationFor(m_database, id, QStringLiteral("reviewer"), reviewerUid).value(QStringLiteral("id")), reviewer.value(QStringLiteral("id")));
        StudioRepository::renameConversationMember(m_database, id, QStringLiteral("reviewer"), QStringLiteral("critic"));
        QCOMPARE(StudioRepository::conversationFor(m_database, id, QStringLiteral("critic"), reviewerUid).value(QStringLiteral("id")), reviewer.value(QStringLiteral("id")));
        // Someone new named "reviewer" starts fresh.
        const Map newcomer = StudioRepository::conversationFor(m_database, id, QStringLiteral("reviewer"), CoreValues::newId());
        QVERIFY(newcomer.value(QStringLiteral("id")) != reviewer.value(QStringLiteral("id")));
        QVERIFY(StudioRepository::messages(m_database, newcomer.value(QStringLiteral("id")).toString()).isEmpty());
    }

    void aRunKeepsTheDocumentItStartedWith()
    {
        const Map created = StudioRepository::createDraft(m_database, department());
        const QString id = created.value(QStringLiteral("id")).toString();
        const Map document = created.value(QStringLiteral("document")).toMap();
        const Map run = StudioRepository::createRun(m_database, {{QStringLiteral("draftId"), id}, {QStringLiteral("kind"), QStringLiteral("test")}, {QStringLiteral("objective"), QStringLiteral("x")}, {QStringLiteral("document"), document}});
        QCOMPARE(run.value(QStringLiteral("status")).toString(), QStringLiteral("queued"));
        // The draft moves on while the run is going.
        StudioRepository::writeDraft(m_database, id, 1, must(document, command(QStringLiteral("agent.remove"), {{QStringLiteral("id"), QStringLiteral("developer")}})), {});
        const Map kept = *StudioRepository::run(m_database, run.value(QStringLiteral("id")).toString(), true);
        QCOMPARE(kept.value(QStringLiteral("definitionHash")).toString(), StudioDocument::definitionHash(document));
        QCOMPARE(StudioDocument::memberIds(kept.value(QStringLiteral("document")).toMap()).size(), 3);
        QCOMPARE(kept.value(QStringLiteral("draftRevision")).toInt(), 1);

        // A run a previous session left going is closed honestly, once.
        QCOMPARE(StudioRepository::failInterruptedRuns(m_database), 1);
        const Map closed = *StudioRepository::run(m_database, run.value(QStringLiteral("id")).toString());
        QCOMPARE(closed.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QCOMPARE(closed.value(QStringLiteral("errorCode")).toString(), QStringLiteral("INTERRUPTED"));
        StudioRepository::finishRun(m_database, run.value(QStringLiteral("id")).toString(), QStringLiteral("completed"), {});
        QCOMPARE(StudioRepository::run(m_database, run.value(QStringLiteral("id")).toString())->value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    }

    // --- The lab ---------------------------------------------------------

    void paidRunsNeedAuthorizationAndSendNothingWithoutIt()
    {
        StudioLab::Request request;
        request.runId = QStringLiteral("refused-run");
        request.kind = QStringLiteral("test");
        request.document = StudioLabPlan::withObjective(department(), StudioLabPlan::testObjective(QStringLiteral("ASK-anything")));
        QVERIFY(StudioLabPlan::costProfile(request.document).value(QStringLiteral("paid")).toBool());
        const QList<QVariant> ended = runToEnd(request);
        QCOMPARE(ended.value(0).toString(), QStringLiteral("refused"));
        QCOMPARE(ended.value(2).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));
        QCOMPARE(m_seen->requests.load(), 0);
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("refused-run")));

        // Allowed, but a limit of nothing is not a limit.
        request.authorization.paid = true;
        QCOMPARE(runToEnd(request).value(2).toString(), QStringLiteral("PAID_NOT_AUTHORIZED"));
        QCOMPARE(m_seen->requests.load(), 0);
    }

    void theAllowedSpendLowersBudgetsAndNeverRaisesThem()
    {
        const Map document = department();
        const qint64 authored = document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong();
        QVERIFY(authored > 1000);
        Map refusal;
        const auto lowered = StudioLabPlan::authorized(document, allowed(authored / 4), &refusal);
        QVERIFY2(lowered.has_value(), qPrintable(refusal.value(QStringLiteral("message")).toString()));
        QCOMPARE(lowered->value(QStringLiteral("harness")).toMap().value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong(), authored / 4);
        for (const QVariant &member : lowered->value(QStringLiteral("harness")).toMap().value(QStringLiteral("members")).toList()) {
            QVERIFY(member.toMap().value(QStringLiteral("budgetMicros")).toLongLong() <= authored / 4);
        }
        const auto generous = StudioLabPlan::authorized(document, allowed(authored * 10), &refusal);
        QCOMPARE(generous->value(QStringLiteral("harness")).toMap().value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong(), authored);
    }

    // Final audit, issue 4: budgets are clamped to the run's effective limit,
    // the smaller of the draft's own and the authorization: $1 allowed for a
    // draft limited to $0.50 runs every member and the objective within $0.50.
    void budgetsFitTheEffectiveRunLimitNotJustTheAuthorization()
    {
        Map document = StudioLabPlan::withObjective(department(), StudioLabPlan::testObjective(QStringLiteral("ASK-anything")));
        Map harness = document.value(QStringLiteral("harness")).toMap();
        Map limits = harness.value(QStringLiteral("limits")).toMap();
        limits.insert(QStringLiteral("budgetMicros"), 500000);
        harness.insert(QStringLiteral("limits"), limits);
        List members = harness.value(QStringLiteral("members")).toList();
        Map first = members.first().toMap();
        first.insert(QStringLiteral("budgetMicros"), 800000);
        members[0] = first;
        harness.insert(QStringLiteral("members"), members);
        Map objective = harness.value(QStringLiteral("objective")).toMap();
        objective.insert(QStringLiteral("budget"), Map{{QStringLiteral("limitMicros"), 900000}});
        harness.insert(QStringLiteral("objective"), objective);
        document.insert(QStringLiteral("harness"), harness);

        Map refusal;
        const auto prepared = StudioLabPlan::authorized(document, allowed(1000000), &refusal);
        QVERIFY2(prepared.has_value(), qPrintable(refusal.value(QStringLiteral("message")).toString()));
        const Map out = prepared->value(QStringLiteral("harness")).toMap();
        QCOMPARE(out.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong(), 500000);
        for (const QVariant &member : out.value(QStringLiteral("members")).toList()) {
            QVERIFY(member.toMap().value(QStringLiteral("budgetMicros")).toLongLong() <= 500000);
        }
        QCOMPARE(out.value(QStringLiteral("members")).toList().first().toMap().value(QStringLiteral("budgetMicros")).toLongLong(), 500000);
        QCOMPARE(out.value(QStringLiteral("objective")).toMap().value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")).toLongLong(), 500000);
    }

    void aDraftThatCannotRunIsRefusedWithTheReason()
    {
        Map document = must(department(), command(QStringLiteral("connection.add"), {{QStringLiteral("from"), QStringLiteral("developer")}, {QStringLiteral("to"), QStringLiteral("architect")}, {QStringLiteral("kind"), QStringLiteral("delegates")}}));
        StudioLab::Request request;
        request.runId = QStringLiteral("invalid-run");
        request.kind = QStringLiteral("test");
        request.document = document;
        request.authorization = allowed();
        const QList<QVariant> ended = runToEnd(request);
        QCOMPARE(ended.value(0).toString(), QStringLiteral("refused"));
        QCOMPARE(ended.value(2).toString(), QStringLiteral("NOT_EXECUTABLE"));
        QVERIFY2(ended.value(3).toString().contains(QStringLiteral("coordinator")), qPrintable(ended.value(3).toString()));
        QCOMPARE(m_seen->requests.load(), 0);
    }

    void talkingToOneAgentIsPrivateAndIsolated()
    {
        const int agentsBefore = rowCount(m_database, QStringLiteral("agents"));
        const int tasksBefore = rowCount(m_database, QStringLiteral("agent_tasks"));
        Map document = department();
        const QString word = QStringLiteral("w%1").arg(QRandomGenerator::global()->bounded(100000, 999999));
        document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("reviewer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("You are exacting. VOICE-%1").arg(word)}}));
        document = must(document, command(QStringLiteral("agent.set"), {{QStringLiteral("id"), QStringLiteral("developer")}, {QStringLiteral("field"), QStringLiteral("personality")}, {QStringLiteral("value"), QStringLiteral("You build. VOICE-developersecret")}}));

        const Map solo = StudioLabPlan::soloDocument(document, QStringLiteral("reviewer"));
        QCOMPARE(StudioDocument::memberIds(solo), QStringList{QStringLiteral("reviewer")});
        const List history{
            Map{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("text"), QStringLiteral("earlier question")}, {QStringLiteral("status"), QStringLiteral("completed")}},
            Map{{QStringLiteral("role"), QStringLiteral("agent")}, {QStringLiteral("text"), QStringLiteral("earlier answer")}, {QStringLiteral("status"), QStringLiteral("completed")}},
            Map{{QStringLiteral("role"), QStringLiteral("agent")}, {QStringLiteral("text"), QStringLiteral("half a reply")}, {QStringLiteral("status"), QStringLiteral("failed")}},
        };
        StudioLab::Request request;
        request.runId = QStringLiteral("talk-run");
        request.kind = QStringLiteral("talk");
        request.document = StudioLabPlan::withObjective(solo, StudioLabPlan::talkObjective(QStringLiteral("Reviewer"), history, QStringLiteral("Be honest. ASK-%1").arg(word)));
        request.authorization = allowed();
        QSignalSpy progress(m_lab.get(), &StudioLab::progress);
        const QList<QVariant> ended = runToEnd(request);
        QVERIFY2(ended.value(0).toString() == QStringLiteral("completed"), qPrintable(ended.value(2).toString() + QStringLiteral(": ") + ended.value(3).toString()));
        const Map result = ended.value(1).toMap();
        // The reply came from this agent's text and this message.
        QCOMPARE(result.value(QStringLiteral("outcome")).toMap().value(QStringLiteral("summary")).toString(), QStringLiteral("%1 heard %1").arg(word));
        QCOMPARE(m_seen->requests.load(), 1);
        QVERIFY(progress.size() > 0);
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY(m_seen->systems.first().contains(QStringLiteral("VOICE-%1").arg(word)));
            // Nothing of another agent reached this one.
            QVERIFY(!m_seen->systems.first().contains(QStringLiteral("developersecret")));
            QVERIFY(!m_seen->users.first().contains(QStringLiteral("developersecret")));
            QVERIFY(m_seen->users.first().contains(QStringLiteral("earlier answer")));
            QVERIFY(!m_seen->users.first().contains(QStringLiteral("half a reply")));
        }
        const Map usage = result.value(QStringLiteral("usage")).toMap();
        QCOMPARE(usage.value(QStringLiteral("inputTokens")).toInt(), 100);
        QCOMPARE(usage.value(QStringLiteral("outputTokens")).toInt(), 20);
        QCOMPARE(result.value(QStringLiteral("tasks")).toList().size(), 1);
        // The lab left nothing behind, and the person's profile is as it was.
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("talk-run")));
        QCOMPARE(rowCount(m_database, QStringLiteral("agents")), agentsBefore);
        QCOMPARE(rowCount(m_database, QStringLiteral("agent_tasks")), tasksBefore);
        QCOMPARE(rowCount(m_database, QStringLiteral("agent_harness_runs")), 0);
    }

    // Finding 10: the Try panel runs the unsaved draft, as a snapshot in the
    // lab, never the saved Agent and never in the person's profile.
    void aTrialRunsTheUnsavedDraftAsASnapshot()
    {
        const int agentsBefore = rowCount(m_database, QStringLiteral("agents"));
        const QString word = QStringLiteral("t%1").arg(QRandomGenerator::global()->bounded(100000, 999999));
        const QString agentId = CoreValues::newId();
        Map definition{
            {QStringLiteral("name"), QStringLiteral("Mira")},
            {QStringLiteral("role"), QStringLiteral("Keeps the archive.")},
            {QStringLiteral("personality"), Map{{QStringLiteral("text"), QStringLiteral("Unsaved edit. VOICE-%1").arg(word)}, {QStringLiteral("extensions"), Map{}}}},
            {QStringLiteral("instructions"), QString()},
            {QStringLiteral("policy"), Map{{QStringLiteral("permissions"), List{QStringLiteral("library.read"), QStringLiteral("tasks.delegate"), QStringLiteral("models.paid")}}}},
        };
        const Map document = StudioLabPlan::trialDocument(definition, agentId);
        QCOMPARE(StudioLabPlan::boundAgents(document), QStringList{agentId});
        // Delegation is never part of a trial.
        QVERIFY(!StudioDocument::member(document, QStringLiteral("agent")).value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("tasks.delegate")));

        StudioLab::Request request;
        request.runId = QStringLiteral("trial-run");
        request.kind = QStringLiteral("talk");
        request.document = StudioLabPlan::withObjective(document, StudioLabPlan::talkObjective(QStringLiteral("Mira"), {}, QStringLiteral("ASK-%1").arg(word)));
        request.authorization = allowed();
        request.snapshots = Map{{agentId, definition}};
        const QList<QVariant> ended = runToEnd(request);
        QVERIFY2(ended.value(0).toString() == QStringLiteral("completed"), qPrintable(ended.value(2).toString() + QStringLiteral(": ") + ended.value(3).toString()));
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY2(m_seen->systems.first().contains(QStringLiteral("VOICE-%1").arg(word)), qPrintable(m_seen->systems.first()));
        }
        QCOMPARE(rowCount(m_database, QStringLiteral("agents")), agentsBefore);
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("trial-run")));
    }

    // Audit finding 4: trying the built-in assistant runs its draft in the
    // lab, whose fresh profile already holds a built-in Agent under the same
    // reserved id. The draft takes its place there; the real one is untouched.
    void aTrialOfTheBuiltInAssistantRunsItsDraft()
    {
        const QString word = QStringLiteral("b%1").arg(QRandomGenerator::global()->bounded(100000, 999999));
        const QString builtIn = AgentDefaults::defaultAgentId;
        const QString realBefore = m_database.prepare(QStringLiteral("SELECT personality || '|' || updated_at FROM agents WHERE id = ?")).bind(1, builtIn).scalar().toString();
        Map definition{
            {QStringLiteral("name"), QStringLiteral("Archivist")},
            {QStringLiteral("role"), QStringLiteral("Helps in this workspace.")},
            {QStringLiteral("personality"), Map{{QStringLiteral("text"), QStringLiteral("Edited, not saved. VOICE-%1").arg(word)}, {QStringLiteral("extensions"), Map{}}}},
            {QStringLiteral("instructions"), QString()},
            {QStringLiteral("policy"), Map{{QStringLiteral("permissions"), List{QStringLiteral("library.read"), QStringLiteral("models.paid")}}}},
        };
        StudioLab::Request request;
        request.runId = QStringLiteral("builtin-trial");
        request.kind = QStringLiteral("talk");
        request.document = StudioLabPlan::withObjective(StudioLabPlan::trialDocument(definition, builtIn), StudioLabPlan::talkObjective(QStringLiteral("Archivist"), {}, QStringLiteral("ASK-%1").arg(word)));
        request.authorization = allowed();
        request.snapshots = Map{{builtIn, definition}};
        const QList<QVariant> ended = runToEnd(request);
        QVERIFY2(ended.value(0).toString() == QStringLiteral("completed"), qPrintable(ended.value(2).toString() + QStringLiteral(": ") + ended.value(3).toString()));
        {
            QMutexLocker lock(&m_seen->mutex);
            QVERIFY2(m_seen->systems.last().contains(QStringLiteral("VOICE-%1").arg(word)), qPrintable(m_seen->systems.last()));
        }
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT personality || '|' || updated_at FROM agents WHERE id = ?")).bind(1, builtIn).scalar().toString(), realBefore);
    }

    // Audit finding 8: a saved Agent's own per-task budget and the run's
    // limit are one calculation. The first task asks for the smaller, so a
    // trial of an Agent with a small budget of its own runs instead of
    // being refused, and never asks for more than the Agent allows.
    void aSavedAgentsOwnBudgetAndTheRunLimitAgree()
    {
        const QString agentId = CoreValues::newId();
        Map definition{
            {QStringLiteral("name"), QStringLiteral("Penny")},
            {QStringLiteral("personality"), Map{{QStringLiteral("text"), QStringLiteral("VOICE-penny")}, {QStringLiteral("extensions"), Map{}}}},
            {QStringLiteral("policy"), Map{{QStringLiteral("permissions"), List{QStringLiteral("models.paid")}}, {QStringLiteral("taskBudgetMicros"), 120000}}},
        };
        const Map document = StudioLabPlan::withObjective(StudioLabPlan::trialDocument(definition, agentId), StudioLabPlan::talkObjective(QStringLiteral("Penny"), {}, QStringLiteral("ASK-budget")));
        StudioLabPlan::Authorization authorization = allowed();
        authorization.maxSpendMicros = 900000;
        QVariantMap refusal;
        const auto prepared = StudioLabPlan::authorized(document, authorization, &refusal, Map{{agentId, definition}});
        QVERIFY2(prepared, qPrintable(refusal.value(QStringLiteral("message")).toString()));
        const qint64 asked = prepared->value(QStringLiteral("harness")).toMap().value(QStringLiteral("objective")).toMap().value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")).toLongLong();
        QVERIFY2(asked > 0 && asked <= 120000, qPrintable(QString::number(asked)));

        StudioLab::Request request;
        request.runId = QStringLiteral("budget-trial");
        request.kind = QStringLiteral("talk");
        request.document = document;
        request.authorization = authorization;
        request.snapshots = Map{{agentId, definition}};
        const QList<QVariant> ended = runToEnd(request);
        QVERIFY2(ended.value(0).toString() == QStringLiteral("completed"), qPrintable(ended.value(2).toString() + QStringLiteral(": ") + ended.value(3).toString()));
    }

    // Finding 4: a member bound to a saved Agent needs that Agent's
    // snapshot; without one the run is refused instead of failing inside.
    void aBoundMemberWithoutASnapshotIsRefused()
    {
        const QString agentId = CoreValues::newId();
        const Map document = StudioLabPlan::trialDocument(Map{{QStringLiteral("name"), QStringLiteral("Mira")}}, agentId);
        QVariantMap refusal;
        QVERIFY(!StudioLabPlan::authorized(document, allowed(), &refusal));
        QCOMPARE(refusal.value(QStringLiteral("code")).toString(), QStringLiteral("HARNESS_BINDING"));
        QVERIFY(StudioLabPlan::authorized(document, allowed(), &refusal, Map{{agentId, Map{{QStringLiteral("name"), QStringLiteral("Mira")}}}}));
    }

    // Finding 5: each Library scope gets its own folder holding only its
    // own fixtures.
    void eachScopeGetsItsOwnFixtureLibrary()
    {
        m_seen->hold = true;
        Map document = department();
        document = must(document, command(QStringLiteral("library.add"), {{QStringLiteral("scope"), QStringLiteral("workspace")}, {QStringLiteral("description"), QStringLiteral("The project")}}));
        document = must(document, command(QStringLiteral("library.add"), {{QStringLiteral("scope"), QStringLiteral("private")}, {QStringLiteral("description"), QStringLiteral("Notes")}}));
        StudioLab::Request request;
        request.runId = QStringLiteral("fixture-run");
        request.kind = QStringLiteral("test");
        request.document = StudioLabPlan::withObjective(document, StudioLabPlan::testObjective(QStringLiteral("ASK-files")));
        request.authorization = allowed();
        request.fixtures = Map{
            {QStringLiteral("workspace"), List{Map{{QStringLiteral("name"), QStringLiteral("plan.md")}, {QStringLiteral("text"), QStringLiteral("the plan")}}}},
            {QStringLiteral("private"), List{Map{{QStringLiteral("name"), QStringLiteral("../escape.md")}, {QStringLiteral("text"), QStringLiteral("secret")}}}},
        };
        QSignalSpy finished(m_lab.get(), &StudioLab::finished);
        m_lab->start(request);
        QTRY_VERIFY_WITH_TIMEOUT(m_seen->requests.load() >= 1, 15000);
        const QDir libraries(QDir(m_labRoot).filePath(QStringLiteral("fixture-run/libraries")));
        QStringList found;
        for (const QString &folder : libraries.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            found.append(folder + QStringLiteral(":") + QDir(libraries.filePath(folder)).entryList(QDir::Files, QDir::Name).join(QStringLiteral(",")));
        }
        // Two scopes, two folders, one file each; the path is flattened.
        QCOMPARE(found.size(), 2);
        QVERIFY2(found.contains(QStringLiteral("0:escape.md")) || found.contains(QStringLiteral("1:escape.md")), qPrintable(found.join(QStringLiteral(" "))));
        QVERIFY2(found.contains(QStringLiteral("0:plan.md")) || found.contains(QStringLiteral("1:plan.md")), qPrintable(found.join(QStringLiteral(" "))));
        QVERIFY(!QFile::exists(QDir(m_labRoot).filePath(QStringLiteral("fixture-run/escape.md"))));
        m_lab->cancel(QStringLiteral("fixture-run"));
        QVERIFY(finished.wait(10000));
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("fixture-run")));
    }

    void aFailedRunSaysSo()
    {
        m_seen->fail = true;
        StudioLab::Request request;
        request.runId = QStringLiteral("failing-run");
        request.kind = QStringLiteral("test");
        request.document = StudioLabPlan::withObjective(department(), StudioLabPlan::testObjective(QStringLiteral("ASK-fail")));
        request.authorization = allowed();
        request.timeoutSeconds = 15;
        const QList<QVariant> ended = runToEnd(request);
        QVERIFY2(ended.value(0).toString() == QStringLiteral("failed"), qPrintable(ended.value(0).toString() + ended.value(2).toString() + QStringLiteral(": ") + ended.value(3).toString()));
        QVERIFY(!ended.value(2).toString().isEmpty());
        QVERIFY(!ended.value(3).toString().isEmpty());
        QVERIFY(m_seen->requests.load() >= 1);
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("failing-run")));
    }

    void aRunCanBeStopped()
    {
        m_seen->hold = true;
        StudioLab::Request request;
        request.runId = QStringLiteral("held-run");
        request.kind = QStringLiteral("test");
        request.document = StudioLabPlan::withObjective(department(), StudioLabPlan::testObjective(QStringLiteral("ASK-wait")));
        request.authorization = allowed();
        QSignalSpy finished(m_lab.get(), &StudioLab::finished);
        m_lab->start(request);
        QTRY_COMPARE_WITH_TIMEOUT(m_seen->requests.load(), 1, 15000);
        QVERIFY(QDir(m_labRoot).exists(QStringLiteral("held-run")));
        QVERIFY(HarnessProfile::isDisposable(QDir(m_labRoot).filePath(QStringLiteral("held-run"))));
        QVERIFY(finished.isEmpty());
        m_lab->cancel(QStringLiteral("held-run"));
        QVERIFY(finished.wait(10000));
        QCOMPARE(finished.first().value(1).toString(), QStringLiteral("cancelled"));
        QVERIFY(!QDir(m_labRoot).exists(QStringLiteral("held-run")));
        // Stopped means stopped: nothing more is sent afterwards.
        QTest::qWait(600);
        QCOMPARE(m_seen->requests.load(), 1);
    }
};

QTEST_GUILESS_MAIN(CoreStudioLabTest)
#include "core_studio_lab_test.moc"
