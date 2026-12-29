// The Tools and Skills view's store against a real CoreRuntime in a
// disposable profile: tool use from the records, a review that turns
// failures into a finding, a request filed from it, the person's decision,
// and promotion refused before an evaluation.

#include "App/Domains/Toolbox/toolbox_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Improvement/improvement_store.h"
#include "Core/Domains/Improvement/improvement_tools.h"
#include "Core/Domains/Improvement/toolsmith.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_tools.h"
#include "Core/Domains/Mcp/mcp_tools.h"
#include "Core/Domains/Skills/skill_tools.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <vector>

class ToolboxStoreTest final : public QObject
{
    Q_OBJECT

    QTemporaryDir m_root;
    std::unique_ptr<CoreRuntime> m_core;
    std::vector<std::unique_ptr<Lab::Engine>> m_engines;

    static QVariantMap byKey(const QVariantList &list, const QString &key, const QString &value)
    {
        for (const QVariant &item : list) {
            if (item.toMap().value(key).toString() == value) {
                return item.toMap();
            }
        }
        return {};
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_root.isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_root.filePath(QStringLiteral("profile"))));
        qputenv("ARCHIVIST_LAB_DIR", QFile::encodeName(m_root.filePath(QStringLiteral("lab"))));
        // The one way runs start (the app spawns archivist-lab execute); here
        // the same engine runs in this process.
        LabTools::registerLabTools([this](const QString &labRoot, const QString &runId, QString *) {
            Lab::EngineOptions options;
            options.mockLatencyScale = 0;
            m_engines.push_back(std::make_unique<Lab::Engine>(labRoot, runId, options));
            QString error;
            return m_engines.back()->start(&error);
        });
        ExecutionTools::registerExecutionTools();
        SkillTools::registerSkillTools();
        ImprovementTools::registerImprovementTools();

        const QString path = m_root.filePath(QStringLiteral("toolbox.db"));
        {
            CoreDatabase database;
            database.open(path);
            database.runMigrations();
            database.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
            // Six replies; git_diff fails in four of them.
            for (int i = 0; i < 6; ++i) {
                const QString run = QStringLiteral("run-%1").arg(i);
                database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, "
                                                "context_compiler_version, status, provider, model) VALUES (?, 'chat', 'agent-1', ?, ?, 'recent-history', 1, "
                                                "'completed', 'local', 'qwen3-4b')"))
                    .bindAll({run, run + QStringLiteral("-u"), run + QStringLiteral("-a")})
                    .run();
                database.prepare(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, status, input_json, output_json, "
                                                "error_code, duration_ms) VALUES (?, ?, 'git_diff', 'read-only', ?, '{}', ?, ?, ?)"))
                    .bindAll({QStringLiteral("call-%1").arg(i), run, i < 4 ? QStringLiteral("failed") : QStringLiteral("completed"),
                              i < 4 ? QVariant() : QVariant(QStringLiteral("{}")), i < 4 ? QVariant(QStringLiteral("execution_failed")) : QVariant(), 10 + i})
                    .run();
            }
            // One command a delegated task ran: tasks count too.
            database.exec(QStringLiteral("INSERT INTO agent_task_tool_calls (id, task_id, attempt, round, call_id, tool_id, permission, status, input_json, duration_ms) "
                                         "VALUES ('task-call', 'task-1', 1, 1, 'c1', 'run_command', 'local-execution', 'completed', '{}', 40)"));
        }
        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(path));
    }

    void cleanupTestCase()
    {
        m_engines.clear();
        m_core.reset();
    }

    void listsToolsWithTheirPermissionAndUse()
    {
        ToolboxStore store;
        store.reload();
        QVERIFY(store.errorMessage().isEmpty());
        const QVariantMap command = byKey(store.tools(), QStringLiteral("id"), QStringLiteral("run_command"));
        QCOMPARE(command.value(QStringLiteral("permission")).toString(), QStringLiteral("code.execute"));
        QCOMPARE(command.value(QStringLiteral("permissionTitle")).toString(), QStringLiteral("Run commands"));
        QCOMPARE(command.value(QStringLiteral("calls")).toInt(), 1);
        const QVariantMap diff = byKey(store.tools(), QStringLiteral("id"), QStringLiteral("git_diff"));
        QCOMPARE(diff.value(QStringLiteral("calls")).toInt(), 6);
        QCOMPARE(diff.value(QStringLiteral("failed")).toInt(), 4);
        QCOMPARE(diff.value(QStringLiteral("p95Ms")).toInt(), 15);
        QCOMPARE(byKey(store.tools(), QStringLiteral("id"), QStringLiteral("capability_request")).value(QStringLiteral("permission")).toString(), QString());
        QVERIFY(!byKey(store.skills(), QStringLiteral("name"), QStringLiteral("review-diff")).isEmpty());
        QCOMPARE(store.counts().value(QStringLiteral("findings")).toInt(), 0);
    }

    void aReviewBecomesARequestOnlyThePersonDecides()
    {
        ToolboxStore store;
        store.review();
        QTRY_VERIFY(!store.busy());
        QVERIFY2(store.errorMessage().isEmpty(), qPrintable(store.errorMessage()));
        QVERIFY(!store.reviewedAt().isEmpty());
        const QVariantMap failing = byKey(store.findings(), QStringLiteral("kind"), QStringLiteral("failing-tool"));
        QCOMPARE(failing.value(QStringLiteral("subject")).toString(), QStringLiteral("git_diff"));
        QCOMPARE(failing.value(QStringLiteral("status")).toString(), QStringLiteral("open"));
        // Open problems come first.
        QCOMPARE(store.findings().first().toMap().value(QStringLiteral("severity")).toString(), QStringLiteral("problem"));
        QVERIFY(store.counts().value(QStringLiteral("findings")).toInt() >= 1);

        store.requestFromFinding(failing.value(QStringLiteral("id")).toString());
        QTRY_VERIFY(!store.busy());
        QCOMPARE(store.requests().size(), 1);
        QVariantMap request = store.requests().first().toMap();
        QCOMPARE(request.value(QStringLiteral("kind")).toString(), QStringLiteral("improve-tool"));
        QCOMPARE(request.value(QStringLiteral("status")).toString(), QStringLiteral("open"));
        QCOMPARE(request.value(QStringLiteral("requestedBy")).toString(), QStringLiteral("person"));
        QCOMPARE(byKey(store.findings(), QStringLiteral("id"), failing.value(QStringLiteral("id")).toString()).value(QStringLiteral("status")).toString(),
                 QStringLiteral("requested"));
        QCOMPARE(store.counts().value(QStringLiteral("requests")).toInt(), 1);

        // Promotion needs an evaluated candidate: refused, and nothing changes.
        const QString id = request.value(QStringLiteral("id")).toString();
        store.decide(id, QStringLiteral("approve"));
        QTRY_VERIFY(!store.busy());
        QCOMPARE(store.requests().first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("approved"));
        store.promote(id);
        QTRY_VERIFY(!store.busy());
        QVERIFY(!store.errorMessage().isEmpty());
        QCOMPARE(store.requests().first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("approved"));

        // Dismissed findings stay dismissed after another review.
        const QVariantList findings = store.findings();
        QString other;
        for (const QVariant &item : findings) {
            if (item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("open")) {
                other = item.toMap().value(QStringLiteral("id")).toString();
                break;
            }
        }
        if (!other.isEmpty()) {
            store.dismissFinding(other);
            QTRY_VERIFY(!store.busy());
            store.review();
            QTRY_VERIFY(!store.busy());
            QCOMPARE(byKey(store.findings(), QStringLiteral("id"), other).value(QStringLiteral("status")).toString(), QStringLiteral("dismissed"));
        }
    }

    // A connected server is listed from the person's file; Refresh asks it
    // for its tools off the UI thread and shows what is offered.
    void listsAndRefreshesConnectedServers()
    {
        const QString config = m_root.filePath(QStringLiteral("mcp-servers.json"));
        const QString folder = m_root.filePath(QStringLiteral("shared"));
        QDir().mkpath(folder);
        qputenv("ARCHIVIST_MCP_CONFIG", QFile::encodeName(config));
        McpTools::ServerConfig server;
        server.server.id = QStringLiteral("notes");
        server.server.command = {QStringLiteral(ARCHIVIST_MCP_BINARY), QStringLiteral("--folder"), folder};
        QVERIFY(McpTools::save(config, {server}));

        ToolboxStore store;
        store.reload();
        QCOMPARE(store.servers().size(), 1);
        QCOMPARE(store.servers().first().toMap().value(QStringLiteral("refreshedAt")).toString(), QString());
        QVERIFY(store.serversFileUrl().endsWith(QStringLiteral("mcp-servers.json")));

        store.refreshServer(QStringLiteral("notes"));
        QVERIFY(store.busy());
        // Longer than the server's own 30 s limit, so a slow start shows as
        // that error. macOS can hold a newly built program for many seconds.
        QTRY_VERIFY_WITH_TIMEOUT(!store.busy(), 60000);
        QVERIFY2(store.errorMessage().isEmpty(), qPrintable(store.errorMessage()));
        const QVariantMap refreshed = store.servers().first().toMap();
        QCOMPARE(refreshed.value(QStringLiteral("offered")).toStringList().size(), 3);
        QVERIFY(!refreshed.value(QStringLiteral("refreshedAt")).toString().isEmpty());

        // A server that can't start: the error is shown and kept in the file.
        server.server.command = {m_root.filePath(QStringLiteral("no-such-program"))};
        QVERIFY(McpTools::save(config, {server}));
        store.refreshServer(QStringLiteral("notes"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.busy(), 20000);
        QVERIFY(!store.errorMessage().isEmpty());
        QVERIFY(!store.servers().first().toMap().value(QStringLiteral("lastError")).toString().isEmpty());
        qunsetenv("ARCHIVIST_MCP_CONFIG");
    }

    // Audit §8-10 through the view's store: Evaluate starts a Lab run the
    // way every run starts, the card learns the result from the Lab's
    // records on its own, and Promote follows the core's eligibility.
    void anEvaluationReachesTheCardThroughTheLab()
    {
        QString id;
        {
            CoreDatabase database;
            database.open(m_root.filePath(QStringLiteral("toolbox.db")));
            id = ImprovementStore::fileRequest(database, {{QStringLiteral("kind"), QStringLiteral("new-skill")},
                                                          {QStringLiteral("subject"), QStringLiteral("run_command")},
                                                          {QStringLiteral("title"), QStringLiteral("Teach running a project's tests")},
                                                          {QStringLiteral("outcome"), QStringLiteral("Tests run on the first try.")},
                                                          {QStringLiteral("limitation"), QStringLiteral("argv passed as a string.")}})
                     .value(QStringLiteral("request")).toMap().value(QStringLiteral("id")).toString();
        }
        ToolboxStore store;
        store.decide(id, QStringLiteral("approve"));
        QTRY_VERIFY(!store.busy());
        {
            CoreDatabase database;
            database.open(m_root.filePath(QStringLiteral("toolbox.db")));
            Toolsmith::proposeSkill(database, LabTools::labRoot(), id, QStringLiteral("store-run-tests"),
                                    QStringLiteral("Run a project's own tests and name what fails. Use when asked to run tests."),
                                    QStringLiteral("1. project_commands.\n2. run_command with argv as a list.\n3. Name the failing test."));
        }
        store.reload();
        QCOMPARE(byKey(store.requests(), QStringLiteral("id"), id).value(QStringLiteral("eligibility")).toMap().value(QStringLiteral("blockers")).toList().first().toMap()
                     .value(QStringLiteral("code")).toString(), QStringLiteral("NOT_EVALUATED"));

        store.evaluate(id);
        QTRY_VERIFY(!store.busy());
        QVERIFY2(store.errorMessage().isEmpty(), qPrintable(store.errorMessage()));
        // Nobody calls anything: the store's timer reads the Lab's records.
        QTRY_COMPARE_WITH_TIMEOUT(byKey(store.requests(), QStringLiteral("id"), id).value(QStringLiteral("status")).toString(), QStringLiteral("evaluated"), 120000);
        const QVariantMap request = byKey(store.requests(), QStringLiteral("id"), id);
        QCOMPARE(request.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString(), Lab::Records::completed);
        const QVariantMap eligibility = request.value(QStringLiteral("eligibility")).toMap();
        QVERIFY2(eligibility.value(QStringLiteral("eligible")).toBool(), qPrintable(QString::fromUtf8(QJsonDocument::fromVariant(eligibility).toJson())));
        QVERIFY(eligibility.value(QStringLiteral("needsDecision")).toBool());

        // Scripted evidence: refused until the person accepts its limits.
        store.promote(id);
        QTRY_VERIFY(!store.busy());
        QVERIFY(!store.errorMessage().isEmpty());
        QCOMPARE(byKey(store.requests(), QStringLiteral("id"), id).value(QStringLiteral("status")).toString(), QStringLiteral("evaluated"));
        store.promote(id, QString(), true, QStringLiteral("checked the wiring"));
        QTRY_VERIFY(!store.busy());
        QVERIFY2(store.errorMessage().isEmpty(), qPrintable(store.errorMessage()));
        QCOMPARE(byKey(store.requests(), QStringLiteral("id"), id).value(QStringLiteral("status")).toString(), QStringLiteral("promoted"));
        QVERIFY(!byKey(store.skills(), QStringLiteral("name"), QStringLiteral("store-run-tests")).isEmpty());
    }
};

QTEST_GUILESS_MAIN(ToolboxStoreTest)
#include "toolbox_store_test.moc"
