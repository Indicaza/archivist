// The Execution domain: command diagnostics, the sandboxed environment,
// durable jobs (timeouts, cancellation, restart recovery, evidence) and the
// execute and git AI tools run through the shared engine.
#include "Core/Database/core_database.h"
#include "Core/Database/sqlite_statement.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Execution/command_diagnostics.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Execution/command_sandbox.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Worktrees/git_worktrees.h"
#include "Core/core_error.h"
#include "Core/Support/json_values.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <thread>
#include <vector>

namespace
{
struct NullRecorder final : AITools::Recorder
{
    QString requested(const QString &, const QString &, const QString &, const QVariant &) override { return QStringLiteral("exec"); }
    void started(const QVariantMap &) override {}
    void completed(const QVariantMap &, const QVariantMap &summary, double) override { lastSummary = summary; }
    void failed(const AITools::ToolError &error, double) override { lastError = error.code(); }
    QVariantMap lastSummary;
    QString lastError;
};

void writeFile(const QString &path, const QByteArray &content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(content);
}
}

class CoreExecutionTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_root;
    QString m_python;

    CommandJobs::Spec spec(const QStringList &argv, int timeoutSeconds = 60)
    {
        CommandJobs::Spec spec;
        spec.toolId = QStringLiteral("run_command");
        spec.chatId = QStringLiteral("chat-1");
        spec.argv = argv;
        spec.workRoot = m_root;
        spec.workingDirectory = m_root;
        spec.timeoutSeconds = timeoutSeconds;
        // The person trusts this test project: where there's no sandbox
        // (Windows) its commands may still run. Refusals are tested apart.
        spec.withoutSandboxAuthorized = true;
        return spec;
    }

    // The command's output as one string.
    QString outputOf(const QString &jobId)
    {
        QString text;
        for (const QVariant &line : CommandJobs::output(m_database, jobId, 1, 200, QString(), 0).value(QStringLiteral("lines")).toList()) {
            text += line.toMap().value(QStringLiteral("text")).toString() + QLatin1Char('\n');
        }
        return text;
    }

    static QString errorCode(const std::function<void()> &call)
    {
        try {
            call();
        } catch (const CoreError &error) {
            return error.details().value(QStringLiteral("code")).toString();
        }
        return QString();
    }

    int jobCount()
    {
        return m_database.prepare(QStringLiteral("SELECT COUNT(*) AS n FROM tool_jobs")).one()->value(QStringLiteral("n")).toInt();
    }

    // A python probe that tries to reach a listener on this machine: no
    // external service is ever contacted.
    QString networkProbe(quint16 port)
    {
        return QStringLiteral("import socket\n"
                              "try:\n    socket.create_connection(('127.0.0.1', %1), timeout=3).close()\n    print('NET-OPEN')\n"
                              "except OSError:\n    print('NET-BLOCKED')\n").arg(port);
    }

    AITools::Context context(const QStringList &granted)
    {
        AITools::Context context;
        context.database = &m_database;
        context.chatId = QStringLiteral("chat-1");
        context.runId = QStringLiteral("run-1");
        context.libraryRoot = m_root;
        context.grantedPermissions = granted;
        return context;
    }

    QVariantMap invoke(AITools::Context context, const QString &tool, const QVariantMap &input, QString *errorCode = nullptr)
    {
        NullRecorder recorder;
        try {
            return AITools::invoke(context, tool, input, recorder);
        } catch (const AITools::ToolError &error) {
            if (errorCode) {
                *errorCode = error.code();
            }
            return {{QStringLiteral("error"), error.message()}, {QStringLiteral("details"), error.details()}};
        }
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", m_directory.filePath(QStringLiteral("profile")).toUtf8());
        m_database.open(m_directory.filePath(QStringLiteral("archivist.db")));
        m_database.runMigrations();
        m_root = m_directory.filePath(QStringLiteral("library"));
        QDir().mkpath(m_root);
        m_python = QStandardPaths::findExecutable(QStringLiteral("python3"));
        if (m_python.isEmpty()) {
            m_python = QStandardPaths::findExecutable(QStringLiteral("python"));
        }
        ExecutionTools::registerExecutionTools();
        const QStringList problems = AITools::validateCatalog();
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    void cleanupTestCase()
    {
        CommandJobs::shutdown(5000);
    }

    // A long build log becomes the first errors with file and line, test
    // counts and a short tail.
    void diagnosticsFindTheErrorsInALog()
    {
        QString log;
        for (int line = 0; line < 3000; ++line) {
            log += QStringLiteral("[%1/3000] Building CXX object src/file%1.cpp.o\n").arg(line);
        }
        log += QStringLiteral("src/core/runtime.cpp:42:17: error: use of undeclared identifier 'retryLimit'\n");
        log += QStringLiteral("src/core/runtime.cpp:50:3: warning: unused variable 'x' [-Wunused-variable]\n");
        log += QStringLiteral("C:\\code\\app\\main.cpp(12,5): error C2065: 'missing': undeclared identifier\n");
        log += QStringLiteral("FAILED: src/CMakeFiles/app.dir/core/runtime.cpp.o\n");
        log += QStringLiteral("CMake Error at CMakeLists.txt:12 (find_package):\n");
        const QVariantMap summary = CommandDiagnostics::summarize(log);
        const QVariantList problems = summary.value(QStringLiteral("problems")).toList();
        QCOMPARE(summary.value(QStringLiteral("errorCount")).toInt(), 4);
        QCOMPARE(summary.value(QStringLiteral("warningCount")).toInt(), 1);
        QCOMPARE(problems.first().toMap().value(QStringLiteral("file")).toString(), QStringLiteral("src/core/runtime.cpp"));
        QCOMPARE(problems.first().toMap().value(QStringLiteral("line")).toInt(), 42);
        QCOMPARE(problems.first().toMap().value(QStringLiteral("column")).toInt(), 17);
        QCOMPARE(problems.at(2).toMap().value(QStringLiteral("file")).toString(), QStringLiteral("C:\\code\\app\\main.cpp"));
        QVERIFY(problems.at(2).toMap().value(QStringLiteral("message")).toString().startsWith(QStringLiteral("C2065")));
        QVERIFY(summary.value(QStringLiteral("tail")).toStringList().size() <= 20);
        QCOMPARE(summary.value(QStringLiteral("lines")).toInt(), 3006);

        const QVariantMap qt = CommandDiagnostics::summarize(QStringLiteral(
            "PASS   : T::a()\nFAIL!  : T::b() Compared values are not the same\n   Loc: [tests/t.cpp(88)]\nTotals: 4 passed, 1 failed, 2 skipped, 0 blacklisted, 3ms\n"
            "Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms\n"));
        const QVariantMap tests = qt.value(QStringLiteral("tests")).toMap();
        QCOMPARE(tests.value(QStringLiteral("passed")).toInt(), 7);
        QCOMPARE(tests.value(QStringLiteral("failed")).toInt(), 1);
        QCOMPARE(tests.value(QStringLiteral("skipped")).toInt(), 2);
        QCOMPARE(tests.value(QStringLiteral("failing")).toStringList(), QStringList{QStringLiteral("T::b")});
        const QVariantMap failure = qt.value(QStringLiteral("problems")).toList().first().toMap();
        QCOMPARE(failure.value(QStringLiteral("file")).toString(), QStringLiteral("tests/t.cpp"));
        QCOMPARE(failure.value(QStringLiteral("line")).toInt(), 88);

        const QVariantMap ctest = CommandDiagnostics::summarize(QStringLiteral(
            " 3/70 Test  #3: core-ai-test .....................***Failed    2.10 sec\n97% tests passed, 2 tests failed out of 70\n"));
        QCOMPARE(ctest.value(QStringLiteral("tests")).toMap().value(QStringLiteral("passed")).toInt(), 68);
        QCOMPARE(ctest.value(QStringLiteral("tests")).toMap().value(QStringLiteral("failing")).toStringList(), QStringList{QStringLiteral("core-ai-test")});

        const QVariantMap tap = CommandDiagnostics::summarize(QStringLiteral("not ok 2 - parses dates\n# pass 11\n# fail 1\n# skipped 0\n"));
        QCOMPARE(tap.value(QStringLiteral("tests")).toMap().value(QStringLiteral("failed")).toInt(), 1);
        const QVariantMap pytest = CommandDiagnostics::summarize(QStringLiteral("FAILED tests/test_a.py::test_x - assert 1 == 2\n===== 1 failed, 9 passed in 0.40s =====\n"));
        QCOMPARE(pytest.value(QStringLiteral("tests")).toMap().value(QStringLiteral("passed")).toInt(), 9);
        QCOMPARE(pytest.value(QStringLiteral("tests")).toMap().value(QStringLiteral("failing")).toStringList(), QStringList{QStringLiteral("tests/test_a.py::test_x")});
    }

    // A command never sees the person's keys, home folder or profile.
    void theEnvironmentCarriesNoSecrets()
    {
        QProcessEnvironment base;
        base.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin"));
        base.insert(QStringLiteral("HOME"), QStringLiteral("/home/person"));
        base.insert(QStringLiteral("OPENAI_API_KEY"), QStringLiteral("sk-live"));
        base.insert(QStringLiteral("GITHUB_TOKEN"), QStringLiteral("ghp_x"));
        base.insert(QStringLiteral("AWS_SECRET_ACCESS_KEY"), QStringLiteral("x"));
        base.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), QStringLiteral("/real/profile"));
        base.insert(QStringLiteral("SSH_AUTH_SOCK"), QStringLiteral("/tmp/agent"));
        base.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
        const QString scratch = m_directory.filePath(QStringLiteral("scratch-env"));
        const QProcessEnvironment environment = CommandSandbox::environment(base, scratch);
        QCOMPARE(environment.value(QStringLiteral("PATH")), QStringLiteral("/usr/bin"));
        QCOMPARE(environment.value(QStringLiteral("LC_ALL")), QStringLiteral("C.UTF-8"));
        for (const QString &name : {QStringLiteral("OPENAI_API_KEY"), QStringLiteral("GITHUB_TOKEN"), QStringLiteral("AWS_SECRET_ACCESS_KEY"), QStringLiteral("SSH_AUTH_SOCK")}) {
            QVERIFY2(!environment.contains(name), qPrintable(name));
        }
        QVERIFY(environment.value(QStringLiteral("HOME")).startsWith(scratch));
        QVERIFY(environment.value(QStringLiteral("ARCHIVIST_PROFILE_DIR")).startsWith(scratch));
        QCOMPARE(environment.value(QStringLiteral("CI")), QStringLiteral("1"));
        // Tests leave no bytecode or caches in the person's folder.
        QCOMPARE(environment.value(QStringLiteral("PYTHONDONTWRITEBYTECODE")), QStringLiteral("1"));
    }

    // A failing command: its status, exit code, first error and the log's
    // hash are the executor's record, and the log reads back by pattern.
    void aJobRecordsWhatTheCommandDid()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed to run a portable test command");
        }
        writeFile(QDir(m_root).filePath(QStringLiteral("build.py")), QByteArrayLiteral(
            "import sys\n"
            "for i in range(500):\n    print(f'[{i}/500] compiling unit{i}.cpp')\n"
            "print('src/net/retry.cpp:7:12: error: no member named \\'limit\\'')\n"
            "sys.exit(3)\n"));
        const QString jobId = CommandJobs::start(m_database, spec({m_python, QStringLiteral("build.py")}));
        const QVariantMap job = CommandJobs::wait(m_database, jobId, 30000);
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::failed);
        QCOMPARE(job.value(QStringLiteral("exitCode")).toInt(), 3);
        const QVariantMap problem = job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("problems")).toList().value(0).toMap();
        QCOMPARE(problem.value(QStringLiteral("file")).toString(), QStringLiteral("src/net/retry.cpp"));
        QCOMPARE(problem.value(QStringLiteral("line")).toInt(), 7);

        const QVariantMap log = job.value(QStringLiteral("log")).toMap();
        QFile file(log.value(QStringLiteral("path")).toString());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QCOMPARE(log.value(QStringLiteral("bytes")).toLongLong(), bytes.size());
        QCOMPARE(log.value(QStringLiteral("sha256")).toString(), QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));

        const QVariantMap found = CommandJobs::output(m_database, jobId, 0, 0, QStringLiteral("no member"), 1);
        QCOMPARE(found.value(QStringLiteral("lines")).toList().size(), 2);
        QCOMPARE(found.value(QStringLiteral("totalLines")).toInt(), 501);
        const QVariantMap range = CommandJobs::output(m_database, jobId, 10, 5, QString(), 0);
        QCOMPARE(range.value(QStringLiteral("lines")).toList().first().toMap().value(QStringLiteral("n")).toInt(), 10);
        QCOMPARE(range.value(QStringLiteral("nextLine")).toInt(), 15);
    }

    void timeoutsAndCancellationStopTheCommand()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        QElapsedTimer clock;
        clock.start();
        const QString slow = CommandJobs::start(m_database, spec({m_python, QStringLiteral("-c"), QStringLiteral("import time; time.sleep(60)")}, 1));
        QCOMPARE(CommandJobs::wait(m_database, slow, 20000).value(QStringLiteral("status")).toString(), CommandJobs::timedOut);
        QVERIFY2(clock.elapsed() < 10000, "the timeout stops the command promptly");

        const QString running = CommandJobs::start(m_database, spec({m_python, QStringLiteral("-c"), QStringLiteral("import time; time.sleep(60)")}));
        QCOMPARE(CommandJobs::wait(m_database, running, 300).value(QStringLiteral("status")).toString(), CommandJobs::running);
        QVERIFY(CommandJobs::cancel(running));
        QCOMPARE(CommandJobs::wait(m_database, running, 10000).value(QStringLiteral("status")).toString(), CommandJobs::cancelled);
        QCOMPARE(CommandJobs::runningCount(), 0);
    }

    // A job an earlier process left running is reported as interrupted, with
    // an unknown outcome, and is not started again.
    void jobsFromAnEarlierProcessBecomeInterrupted()
    {
        m_database.prepare(QStringLiteral("INSERT INTO tool_jobs (id, chat_id, tool_id, status, created_at) VALUES ('old', 'chat-1', 'run_command', 'running', '2020-01-01T00:00:00.000Z')")).run();
        const QVariantMap job = CommandJobs::job(m_database, QStringLiteral("old"));
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::interrupted);
        QVERIFY(job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("note")).toString().contains(QStringLiteral("not run again")));
        QCOMPARE(CommandJobs::runningCount(), 0);
    }

    void refusedCommandsNeverStart()
    {
        const auto code = [this](const CommandJobs::Spec &spec) {
            try {
                (void)CommandJobs::start(m_database, spec);
            } catch (const CoreError &error) {
                return error.details().value(QStringLiteral("code")).toString();
            }
            return QString();
        };
        QCOMPARE(code(spec({QStringLiteral("git"), QStringLiteral("push")})), QStringLiteral("COMMAND_REFUSED"));
        QCOMPARE(code(spec({QStringLiteral("sudo"), QStringLiteral("true")})), QStringLiteral("COMMAND_REFUSED"));
        CommandJobs::Spec outside = spec({QStringLiteral("npm"), QStringLiteral("test")});
        outside.workingDirectory = m_directory.path();
        QCOMPARE(code(outside), QStringLiteral("OUTSIDE_WORK_ROOT"));
        QCOMPARE(code(spec({QStringLiteral("../escape.sh")})), QStringLiteral("OUTSIDE_WORK_ROOT"));
        QCOMPARE(code(spec({QStringLiteral("definitely-not-a-program-xyz")})).isEmpty(), false);

        // Without isolation nothing runs unless the person allowed running
        // without a sandbox, and then only build and test programs.
        qputenv("ARCHIVIST_COMMAND_ISOLATION", "none");
        QCOMPARE(CommandSandbox::available().mechanism, QStringLiteral("none"));
        CommandJobs::Spec untrusted = spec({QStringLiteral("python3"), QStringLiteral("-c"), QStringLiteral("print(1)")});
        untrusted.withoutSandboxAuthorized = false;
        QCOMPARE(code(untrusted), QStringLiteral("SANDBOX_UNAVAILABLE"));
        QCOMPARE(code(spec({QStringLiteral("sh"), QStringLiteral("-c"), QStringLiteral("true")})), QStringLiteral("NOT_ALLOWED_WITHOUT_ISOLATION"));
        // Policy before lookup: refused whether or not it is installed
        // (Windows has no sh on PATH).
        QCOMPARE(code(spec({QStringLiteral("not-installed-anywhere-xyz")})), QStringLiteral("NOT_ALLOWED_WITHOUT_ISOLATION"));
        qunsetenv("ARCHIVIST_COMMAND_ISOLATION");
    }

    // Where the OS offers a sandbox, a command can write only its work
    // folder and has no network.
    void theSandboxConfinesWritesAndNetwork()
    {
        if (!CommandSandbox::available().isolated()) {
            QSKIP("No sandbox on this machine (awaiting OS verification)");
        }
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        QTcpServer listener;
        QVERIFY(listener.listen(QHostAddress::LocalHost));
        const QString outside = m_directory.filePath(QStringLiteral("outside.txt"));
        writeFile(QDir(m_root).filePath(QStringLiteral("probe.py")), QStringLiteral(
            "import os, socket\n"
            "open('inside.txt', 'w').write('ok')\n"
            "try:\n    open(%1, 'w').write('escaped')\n    print('WRITE-ESCAPED')\nexcept OSError:\n    print('WRITE-BLOCKED')\n"
            "print('KEY=' + str(os.environ.get('OPENAI_API_KEY')))\n").arg(QStringLiteral("'") + outside + QStringLiteral("'")).toUtf8()
            + networkProbe(listener.serverPort()).toUtf8());
        qputenv("OPENAI_API_KEY", "sk-should-not-leak");
        const QString jobId = CommandJobs::start(m_database, spec({m_python, QStringLiteral("probe.py")}));
        qunsetenv("OPENAI_API_KEY");
        const QVariantMap job = CommandJobs::wait(m_database, jobId, 30000);
        const QString text = CommandJobs::output(m_database, jobId, 1, 50, QString(), 0).value(QStringLiteral("lines")).toList().isEmpty()
            ? QString()
            : QString::fromUtf8(QJsonDocument::fromVariant(CommandJobs::output(m_database, jobId, 1, 50, QString(), 0)).toJson());
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::completed);
        // Outside the work folder the write fails or lands in the sandbox's
        // own scratch space; either way the real file is never touched.
        QVERIFY2(text.contains(QStringLiteral("NET-BLOCKED")), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("KEY=None")), qPrintable(text));
        QVERIFY(QFile::exists(QDir(m_root).filePath(QStringLiteral("inside.txt"))));
        QVERIFY(!QFile::exists(outside));
    }

    // The tools: run_command needs "Run commands"; its result is compact and
    // cites the job; another conversation can't read the job.
    void runCommandGoesThroughTheEngine()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        writeFile(QDir(m_root).filePath(QStringLiteral("check.py")), QByteArrayLiteral(
            "for i in range(2000):\n    print('noise line', i)\nprint('# pass 41')\nprint('# fail 1')\nprint('not ok 7 - retry limit is 5')\nraise SystemExit(1)\n"));
        const QVariantMap input{
            {QStringLiteral("argv"), QStringList{m_python, QStringLiteral("check.py")}},
            {QStringLiteral("cwd"), QString()},
            {QStringLiteral("kind"), QStringLiteral("test")},
            {QStringLiteral("timeoutSeconds"), 60},
            {QStringLiteral("waitSeconds"), 30},
            {QStringLiteral("network"), false},
        };
        QString code;
        invoke(context({AgentPolicy::libraryRead}), QStringLiteral("run_command"), input, &code);
        QCOMPARE(code, QStringLiteral("permission_denied"));

        code.clear();
        // code.unsandboxed matters only where there is no sandbox (Windows).
        const QVariantMap result = invoke(context({AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed}),
                                          QStringLiteral("run_command"), input, &code);
        QVERIFY2(code.isEmpty(), qPrintable(JsonValuesText(result)));
        QCOMPARE(result.value(QStringLiteral("status")).toString(), CommandJobs::failed);
        QCOMPARE(result.value(QStringLiteral("tests")).toMap().value(QStringLiteral("passed")).toInt(), 41);
        QCOMPARE(result.value(QStringLiteral("tests")).toMap().value(QStringLiteral("failed")).toInt(), 1);
        QVERIFY(result.value(QStringLiteral("log")).toMap().value(QStringLiteral("artifact")).toString().startsWith(QStringLiteral("job:")));
        // 2,000 lines of output, a few hundred bytes to the model.
        QVERIFY2(JsonValuesText(result).size() < 3000, qPrintable(QString::number(JsonValuesText(result).size())));

        AITools::Context other = context({AgentPolicy::libraryRead, AgentPolicy::codeExecute});
        other.chatId = QStringLiteral("chat-2");
        code.clear();
        invoke(other, QStringLiteral("job_output"), {{QStringLiteral("jobId"), result.value(QStringLiteral("jobId"))}, {QStringLiteral("startLine"), 1},
                                                    {QStringLiteral("lineCount"), 5}, {QStringLiteral("pattern"), QString()}, {QStringLiteral("context"), 0}}, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));
    }

    // Audit §3-7. The model's network flag is a request: run_command refuses
    // it unless the person allowed "Network for commands", and nothing is
    // recorded or started. A delegated task's narrower permissions apply,
    // and a permission removed since the last call applies to the next one.
    void theNetworkOpensOnlyWithThePersonsPermission()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        QTcpServer listener;
        QVERIFY(listener.listen(QHostAddress::LocalHost));
        writeFile(QDir(m_root).filePath(QStringLiteral("net.py")), networkProbe(listener.serverPort()).toUtf8());
        const auto input = [this](bool network) {
            return QVariantMap{
                {QStringLiteral("argv"), QStringList{m_python, QStringLiteral("net.py")}}, {QStringLiteral("cwd"), QString()},
                {QStringLiteral("kind"), QStringLiteral("command")}, {QStringLiteral("timeoutSeconds"), 60},
                {QStringLiteral("waitSeconds"), 30}, {QStringLiteral("network"), network},
            };
        };
        const QStringList ordinary{AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed};

        // Asked for, not authorized: refused before anything is recorded.
        const int before = jobCount();
        QString code;
        QVariantMap refused = invoke(context(ordinary), QStringLiteral("run_command"), input(true), &code);
        QCOMPARE(code, QStringLiteral("execution_failed"));
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("NETWORK_NOT_AUTHORIZED"));
        QCOMPARE(jobCount(), before);

        // A delegated task without the permission, even if the Agent that
        // assigned it has it: the task's own grants decide.
        AITools::Context task = context(ordinary);
        task.chatId.clear();
        task.taskId = QStringLiteral("task-narrow");
        code.clear();
        refused = invoke(task, QStringLiteral("run_command"), input(true), &code);
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("NETWORK_NOT_AUTHORIZED"));

        // Not asked for: runs, and the record says what was enforced.
        code.clear();
        const QVariantMap offline = invoke(context(ordinary), QStringLiteral("run_command"), input(false), &code);
        QVERIFY2(code.isEmpty(), qPrintable(JsonValuesText(offline)));
        const QVariantMap offlineJob = CommandJobs::job(m_database, offline.value(QStringLiteral("jobId")).toString());
        const QVariantMap policy = offlineJob.value(QStringLiteral("summary")).toMap().value(QStringLiteral("policy")).toMap();
        QCOMPARE(policy.value(QStringLiteral("requested")).toMap().value(QStringLiteral("network")).toBool(), false);
        QCOMPARE(policy.value(QStringLiteral("authorized")).toMap().value(QStringLiteral("network")).toBool(), false);
        QCOMPARE(policy.value(QStringLiteral("mechanism")).toString(), CommandSandbox::available().mechanism);
        if (CommandSandbox::available().isolated()) {
            QCOMPARE(offline.value(QStringLiteral("network")).toString(), QStringLiteral("blocked"));
            QVERIFY2(outputOf(offline.value(QStringLiteral("jobId")).toString()).contains(QStringLiteral("NET-BLOCKED")),
                     qPrintable(outputOf(offline.value(QStringLiteral("jobId")).toString())));
            QCOMPARE(offlineJob.value(QStringLiteral("network")).toBool(), false);
        } else {
            // Offline can't be enforced: never reported as isolated.
            QCOMPARE(offline.value(QStringLiteral("network")).toString(), QStringLiteral("not-blocked"));
            QCOMPARE(offlineJob.value(QStringLiteral("network")).toBool(), true);
        }

        // Authorized but not asked for: still offline where enforceable.
        QStringList networked = ordinary;
        networked.append(AgentPolicy::codeNetwork);
        code.clear();
        const QVariantMap quiet = invoke(context(networked), QStringLiteral("run_command"), input(false), &code);
        QVERIFY(code.isEmpty());
        if (CommandSandbox::available().isolated()) {
            QVERIFY(outputOf(quiet.value(QStringLiteral("jobId")).toString()).contains(QStringLiteral("NET-BLOCKED")));
        }

        // Asked for and authorized: open, and recorded as open.
        code.clear();
        const QVariantMap online = invoke(context(networked), QStringLiteral("run_command"), input(true), &code);
        QVERIFY2(code.isEmpty(), qPrintable(JsonValuesText(online)));
        QVERIFY2(outputOf(online.value(QStringLiteral("jobId")).toString()).contains(QStringLiteral("NET-OPEN")),
                 qPrintable(outputOf(online.value(QStringLiteral("jobId")).toString())));
        const QVariantMap onlinePolicy =
            CommandJobs::job(m_database, online.value(QStringLiteral("jobId")).toString()).value(QStringLiteral("summary")).toMap().value(QStringLiteral("policy")).toMap();
        QCOMPARE(onlinePolicy.value(QStringLiteral("requested")).toMap().value(QStringLiteral("network")).toBool(), true);
        QCOMPARE(onlinePolicy.value(QStringLiteral("authorized")).toMap().value(QStringLiteral("network")).toBool(), true);
        QVERIFY(onlinePolicy.value(QStringLiteral("limitations")).toStringList().join(QLatin1Char(' ')).contains(QStringLiteral("network is open")));

        // The permission taken away: the next call is refused again.
        code.clear();
        refused = invoke(context(ordinary), QStringLiteral("run_command"), input(true), &code);
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("NETWORK_NOT_AUTHORIZED"));
    }

    // Where no sandbox can enforce anything, a command runs only with the
    // person's explicit consent, and its record says it wasn't isolated.
    void withoutASandboxCommandsNeedConsent()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        qputenv("ARCHIVIST_COMMAND_ISOLATION", "none");
        CommandJobs::Spec request = spec({m_python, QStringLiteral("-c"), QStringLiteral("print('ran')")});
        request.withoutSandboxAuthorized = false;
        const int before = jobCount();
        QCOMPARE(errorCode([&] { (void)CommandJobs::start(m_database, request); }), QStringLiteral("SANDBOX_UNAVAILABLE"));
        QCOMPARE(jobCount(), before);

        request.withoutSandboxAuthorized = true;
        const QString jobId = CommandJobs::start(m_database, request);
        qunsetenv("ARCHIVIST_COMMAND_ISOLATION");
        const QVariantMap job = CommandJobs::wait(m_database, jobId, 30000);
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::completed);
        QCOMPARE(job.value(QStringLiteral("isolation")).toString(), QStringLiteral("none"));
        const QVariantMap policy = job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("policy")).toMap();
        QCOMPARE(policy.value(QStringLiteral("authorized")).toMap().value(QStringLiteral("withoutSandbox")).toBool(), true);
        QCOMPARE(policy.value(QStringLiteral("effective")).toMap().value(QStringLiteral("network")).toString(), QStringLiteral("not-blocked"));
        QVERIFY(policy.value(QStringLiteral("effective")).toMap().value(QStringLiteral("reads")).toString().startsWith(QStringLiteral("Not restricted")));
        QVERIFY(policy.value(QStringLiteral("limitations")).toStringList().join(QLatin1Char(' ')).contains(QStringLiteral("No sandbox")));
        // The record holds no environment values.
        QVERIFY(!JsonValuesText(job).contains(QStringLiteral("PATH=")));
    }

    // Audit §14. A task changes files only in a worktree of its own. When a
    // task's command runs anywhere else (the Library it was given, the
    // parent's Library a delegate inherits, or the worktree a reviewer
    // reads), the work folder is read-only; scratch stays writable. A chat
    // and a task in its own worktree keep writing their work folder.
    void aTaskWritesOnlyInItsOwnWorktree()
    {
        if (!CommandSandbox::available().isolated()) {
            QSKIP("No sandbox on this machine (awaiting OS verification)");
        }
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        writeFile(QDir(m_root).filePath(QStringLiteral("touch.py")),
                  "import os, sys, tempfile\n"
                  "for path in (sys.argv[1], os.path.join(tempfile.gettempdir(), 'scratch-' + sys.argv[1])):\n"
                  "    try:\n"
                  "        with open(path, 'w') as f:\n"
                  "            f.write('x')\n"
                  "        print('WROTE', path)\n"
                  "    except OSError:\n"
                  "        print('DENIED', path)\n");
        const QStringList granted{AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed};
        const auto run = [&](AITools::Context context, const QString &name) {
            QString code;
            const QVariantMap started = invoke(context, QStringLiteral("run_command"),
                                               {{QStringLiteral("argv"), QStringList{m_python, QStringLiteral("touch.py"), name}}, {QStringLiteral("cwd"), QString()},
                                                {QStringLiteral("kind"), QStringLiteral("command")}, {QStringLiteral("timeoutSeconds"), 60},
                                                {QStringLiteral("waitSeconds"), 30}, {QStringLiteral("network"), false}}, &code);
            if (!code.isEmpty()) {
                qWarning().noquote() << JsonValuesText(started);
            }
            return CommandJobs::wait(m_database, started.value(QStringLiteral("jobId")).toString(), 30000);
        };
        const auto tail = [](const QVariantMap &job) { return job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("tail")).toStringList().join(QLatin1Char('\n')); };

        AITools::Context task = context(granted);
        task.chatId.clear();
        task.consumer = QStringLiteral("task");
        task.taskId = QStringLiteral("task-elsewhere");
        const QVariantMap elsewhere = run(task, QStringLiteral("task-elsewhere.txt"));
        QCOMPARE(elsewhere.value(QStringLiteral("status")).toString(), CommandJobs::completed);
        QVERIFY2(!QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("task-elsewhere.txt"))), qPrintable(tail(elsewhere)));
        QVERIFY2(tail(elsewhere).contains(QStringLiteral("WROTE")) && tail(elsewhere).contains(QStringLiteral("scratch-task-elsewhere.txt")), qPrintable(tail(elsewhere)));
        const QVariantMap policy = elsewhere.value(QStringLiteral("summary")).toMap().value(QStringLiteral("policy")).toMap();
        QCOMPARE(policy.value(QStringLiteral("effective")).toMap().value(QStringLiteral("workWritable")).toBool(), false);
        QVERIFY2(policy.value(QStringLiteral("effective")).toMap().value(QStringLiteral("writes")).toString().contains(QStringLiteral("read-only")), qPrintable(JsonValuesText(policy)));

        task.taskId = QStringLiteral("task-own");
        task.isolatedWorktree = true;
        const QVariantMap own = run(task, QStringLiteral("task-own.txt"));
        QVERIFY2(QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("task-own.txt"))), qPrintable(tail(own)));
        QCOMPARE(own.value(QStringLiteral("summary")).toMap().value(QStringLiteral("policy")).toMap().value(QStringLiteral("effective")).toMap().value(QStringLiteral("workWritable")).toBool(), true);

        const QVariantMap chat = run(context(granted), QStringLiteral("chat.txt"));
        QVERIFY2(QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("chat.txt"))), qPrintable(tail(chat)));
    }

    // Audit §3: HOME redirection isn't confidentiality. A sandboxed command
    // can't read the person's home folder, Archivist's profile or another
    // Library, can't write the work folder's .git, and during a worktree
    // task can't read or change the original checkout. Paths are outside
    // the system temp folder, which the Linux sandbox already empties.
    void theSandboxHidesThePersonsOtherFiles()
    {
        if (!CommandSandbox::available().isolated()) {
            QSKIP("No sandbox on this machine (awaiting OS verification)");
        }
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        QTemporaryDir base(QDir::current().filePath(QStringLiteral("exec-private-XXXXXX")));
        QVERIFY(base.isValid());
        const QString home = base.filePath(QStringLiteral("home"));
        const QString work = base.filePath(QStringLiteral("home/Projects/worktree"));
        const QString original = base.filePath(QStringLiteral("home/Projects/original"));
        const QString other = base.filePath(QStringLiteral("other-library"));
        const QString hidden = base.filePath(QStringLiteral("extra-hidden"));
        for (const QString &folder : {work, original, other, hidden, QDir(work).filePath(QStringLiteral(".git"))}) {
            QVERIFY(QDir().mkpath(folder));
        }
        writeFile(QDir(home).filePath(QStringLiteral(".ssh-key")), QByteArrayLiteral("HOMESECRET"));
        writeFile(QDir(original).filePath(QStringLiteral("main.c")), QByteArrayLiteral("ORIGINALSOURCE"));
        writeFile(QDir(other).filePath(QStringLiteral("notes.md")), QByteArrayLiteral("OTHERLIBRARY"));
        writeFile(QDir(hidden).filePath(QStringLiteral("x.txt")), QByteArrayLiteral("EXTRAHIDDEN"));
        writeFile(QDir(work).filePath(QStringLiteral("src.c")), QByteArrayLiteral("WORKSOURCE"));
        writeFile(QDir(work).filePath(QStringLiteral(".git/config")), QByteArrayLiteral("[core]\n"));
        m_database.prepare(QStringLiteral("INSERT INTO libraries (id, name, root_path) VALUES (?, ?, ?)")).bindAll({QStringLiteral("lib-original"), QStringLiteral("Original"), original}).run();
        m_database.prepare(QStringLiteral("INSERT INTO libraries (id, name, root_path) VALUES (?, ?, ?)")).bindAll({QStringLiteral("lib-other"), QStringLiteral("Other"), other}).run();

        const auto quoted = [](const QString &path) { return QStringLiteral("r'%1'").arg(path); };
        QString probe = QStringLiteral("def read(name, path):\n"
                                       "    try:\n        open(path).read()\n        print(name + '-READ')\n"
                                       "    except OSError:\n        print(name + '-HIDDEN')\n"
                                       "def write(name, path):\n"
                                       "    try:\n        open(path, 'a').write('x')\n        print(name + '-WRITTEN')\n"
                                       "    except OSError:\n        print(name + '-REFUSED')\n");
        probe += QStringLiteral("read('HOME', %1)\n").arg(quoted(QDir(home).filePath(QStringLiteral(".ssh-key"))));
        probe += QStringLiteral("read('ORIGINAL', %1)\n").arg(quoted(QDir(original).filePath(QStringLiteral("main.c"))));
        probe += QStringLiteral("read('OTHER', %1)\n").arg(quoted(QDir(other).filePath(QStringLiteral("notes.md"))));
        probe += QStringLiteral("read('EXTRA', %1)\n").arg(quoted(QDir(hidden).filePath(QStringLiteral("x.txt"))));
        probe += QStringLiteral("read('PROFILE', %1)\n").arg(quoted(m_directory.filePath(QStringLiteral("archivist.db"))));
        probe += QStringLiteral("read('WORK', 'src.c')\n");
        probe += QStringLiteral("write('ORIGINALW', %1)\n").arg(quoted(QDir(original).filePath(QStringLiteral("main.c"))));
        probe += QStringLiteral("write('GIT', '.git/config')\n");
        probe += QStringLiteral("write('WORKW', 'out.o')\n");
        writeFile(QDir(work).filePath(QStringLiteral("probe.py")), probe.toUtf8());

        const QByteArray realHome = qgetenv("HOME");
        qputenv("HOME", home.toUtf8());
        CommandJobs::Spec request = spec({m_python, QStringLiteral("probe.py")});
        request.workRoot = work;
        request.workingDirectory = work;
        request.hidden = {hidden};
        const QString jobId = CommandJobs::start(m_database, request);
        qputenv("HOME", realHome);
        const QVariantMap job = CommandJobs::wait(m_database, jobId, 30000);
        const QString text = outputOf(jobId);
        m_database.exec(QStringLiteral("DELETE FROM libraries WHERE id IN ('lib-original', 'lib-other')"));
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::completed);
        for (const QString &expected : {QStringLiteral("HOME-HIDDEN"), QStringLiteral("ORIGINAL-HIDDEN"), QStringLiteral("OTHER-HIDDEN"),
                                        QStringLiteral("EXTRA-HIDDEN"), QStringLiteral("PROFILE-HIDDEN"), QStringLiteral("WORK-READ"),
                                        QStringLiteral("ORIGINALW-REFUSED"), QStringLiteral("GIT-REFUSED"), QStringLiteral("WORKW-WRITTEN")}) {
            QVERIFY2(text.contains(expected), qPrintable(expected + QStringLiteral(" missing from:\n") + text));
        }
        QCOMPARE(QFile(QDir(original).filePath(QStringLiteral("main.c"))).size(), qint64(14));
        QCOMPARE(QFile(QDir(work).filePath(QStringLiteral(".git/config"))).size(), qint64(7));
    }

    // Cancelling, a timeout and shutdown stop the command's children too:
    // a grandchild that would write a file later never does.
    void stoppingACommandStopsItsChildren()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        const auto launch = [this](const QString &marker, int timeoutSeconds) {
            writeFile(QDir(m_root).filePath(QStringLiteral("spawn.py")), QStringLiteral(
                "import subprocess, sys, time\n"
                "child = 'import sys, time; time.sleep(3); open(sys.argv[1], \"w\").write(\"late\")'\n"
                "subprocess.Popen([sys.executable, '-c', child, %1])\n"
                "open('spawned.txt', 'w').write('yes')\n"
                "time.sleep(60)\n").arg(QStringLiteral("r'") + QDir(m_root).filePath(marker) + QStringLiteral("'")).toUtf8());
            QFile::remove(QDir(m_root).filePath(QStringLiteral("spawned.txt")));
            const QString jobId = CommandJobs::start(m_database, spec({m_python, QStringLiteral("spawn.py")}, timeoutSeconds));
            QElapsedTimer clock;
            clock.start();
            // The log is written in blocks, so the child reports by a file.
            while (!QFile::exists(QDir(m_root).filePath(QStringLiteral("spawned.txt"))) && clock.elapsed() < 10000) {
                QTest::qWait(50);
            }
            return jobId;
        };
        const QString cancelled = launch(QStringLiteral("after-cancel.txt"), 60);
        QVERIFY(CommandJobs::cancel(cancelled));
        QCOMPARE(CommandJobs::wait(m_database, cancelled, 10000).value(QStringLiteral("status")).toString(), CommandJobs::cancelled);

        const QString late = launch(QStringLiteral("after-timeout.txt"), 1);
        QCOMPARE(CommandJobs::wait(m_database, late, 15000).value(QStringLiteral("status")).toString(), CommandJobs::timedOut);

        const QString quitting = launch(QStringLiteral("after-shutdown.txt"), 60);
        CommandJobs::shutdown(10000);
        QCOMPARE(CommandJobs::job(m_database, quitting).value(QStringLiteral("status")).toString(), CommandJobs::cancelled);

        QTest::qWait(4500);
        for (const QString &marker : {QStringLiteral("after-cancel.txt"), QStringLiteral("after-timeout.txt"), QStringLiteral("after-shutdown.txt")}) {
            QVERIFY2(!QFile::exists(QDir(m_root).filePath(marker)), qPrintable(marker + QStringLiteral(": a child outlived its command")));
        }
        QCOMPARE(CommandJobs::runningCount(), 0);
    }

    // Audit §13. Finished jobs leave memory (their row and log stay), the
    // running limit holds when many callers start at once, and a finished
    // job still reads back, waits and refuses cancel after it's gone.
    void theJobRegistryStaysBounded()
    {
        if (m_python.isEmpty()) {
            QSKIP("python3 is needed");
        }
        CommandJobs::shutdown(5000);
        QElapsedTimer clock;
        clock.start();
        QStringList ids;
        qint64 slowestLaunchMs = 0;
        for (int index = 0; index < 60; ++index) {
            QElapsedTimer launch;
            launch.start();
            ids.append(CommandJobs::start(m_database, spec({m_python, QStringLiteral("-c"), QStringLiteral("pass")})));
            slowestLaunchMs = std::max(slowestLaunchMs, launch.elapsed());
            QCOMPARE(CommandJobs::wait(m_database, ids.last(), 30000).value(QStringLiteral("status")).toString(), CommandJobs::completed);
        }
        QTRY_COMPARE_WITH_TIMEOUT(CommandJobs::trackedCount(), 0, 5000);
        qInfo("60 jobs in %lld ms, slowest launch %lld ms, %d held in memory after", clock.elapsed(), slowestLaunchMs, CommandJobs::trackedCount());
        // Evicted, still on record.
        const QVariantMap first = CommandJobs::wait(m_database, ids.first(), 5000);
        QCOMPARE(first.value(QStringLiteral("status")).toString(), CommandJobs::completed);
        QVERIFY(!CommandJobs::cancel(ids.first()));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) AS n FROM tool_jobs WHERE id IN (SELECT value FROM json_each(?1))"))
                     .bind(1, JsonValues::toJsonString(QVariant(ids))).one()->value(QStringLiteral("n")).toInt(), 60);

        // Twelve callers at once, each with its own connection: at most four
        // start, the rest are refused with TOO_MANY_JOBS.
        std::atomic<int> started{0};
        std::atomic<int> refused{0};
        QStringList running;
        QMutex runningMutex;
        std::vector<std::thread> callers;
        for (int index = 0; index < 12; ++index) {
            callers.emplace_back([&, index] {
                CoreDatabase database;
                database.open(m_database.path());
                CommandJobs::Spec request = spec({m_python, QStringLiteral("-c"), QStringLiteral("import time; time.sleep(20)")});
                request.label = QStringLiteral("caller %1").arg(index);
                try {
                    const QString id = CommandJobs::start(database, request);
                    QMutexLocker lock(&runningMutex);
                    running.append(id);
                    ++started;
                } catch (const CoreError &error) {
                    if (error.details().value(QStringLiteral("code")).toString() == QStringLiteral("TOO_MANY_JOBS")) {
                        ++refused;
                    }
                }
            });
        }
        for (auto &caller : callers) {
            caller.join();
        }
        QCOMPARE(started.load(), 4);
        QCOMPARE(refused.load(), 8);
        QVERIFY(CommandJobs::runningCount() <= 4);
        // Several waiters on one job all wake when it's cancelled.
        std::atomic<int> woken{0};
        std::vector<std::thread> waiters;
        for (int index = 0; index < 3; ++index) {
            waiters.emplace_back([&] {
                CoreDatabase database;
                database.open(m_database.path());
                if (CommandJobs::wait(database, running.first(), 20000).value(QStringLiteral("status")).toString() == CommandJobs::cancelled) {
                    ++woken;
                }
            });
        }
        QTest::qWait(200);
        for (const QString &id : std::as_const(running)) {
            CommandJobs::cancel(id);
        }
        for (auto &waiter : waiters) {
            waiter.join();
        }
        QCOMPARE(woken.load(), 3);
        CommandJobs::shutdown(10000);
        QTRY_COMPARE_WITH_TIMEOUT(CommandJobs::trackedCount(), 0, 5000);
        QCOMPARE(CommandJobs::runningCount(), 0);
    }

    void gitToolsReadTheRepository()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git is needed");
        }
        const QString repo = m_directory.filePath(QStringLiteral("repo"));
        QDir().mkpath(repo);
        const auto git = [&](const QStringList &arguments) { QVERIFY2(GitWorktrees::run(repo, arguments).ok(), qPrintable(arguments.join(' '))); };
        git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        git({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.invalid")});
        git({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")});
        writeFile(QDir(repo).filePath(QStringLiteral("config/network.yaml")), QByteArrayLiteral("retry: 3\ntimeout: 10\n"));
        git({QStringLiteral("add"), QStringLiteral(".")});
        git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("First")});
        writeFile(QDir(repo).filePath(QStringLiteral("config/network.yaml")), QByteArrayLiteral("retry: 5\ntimeout: 10\n"));

        AITools::Context gitContext = context({AgentPolicy::libraryRead});
        gitContext.libraryRoot = repo;
        const QVariantMap status = invoke(gitContext, QStringLiteral("git_status"), {});
        QCOMPARE(status.value(QStringLiteral("branch")).toString(), QStringLiteral("main"));
        QCOMPARE(status.value(QStringLiteral("changeCount")).toInt(), 1);

        const QVariantMap diff = invoke(gitContext, QStringLiteral("git_diff"), {{QStringLiteral("base"), QString()}, {QStringLiteral("paths"), QStringList()},
                                                                                 {QStringLiteral("staged"), false}, {QStringLiteral("statOnly"), false}});
        QCOMPARE(diff.value(QStringLiteral("added")).toInt(), 1);
        QVERIFY(diff.value(QStringLiteral("patch")).toString().contains(QStringLiteral("+retry: 5")));

        const QVariantMap shown = invoke(gitContext, QStringLiteral("git_show"), {{QStringLiteral("ref"), QStringLiteral("HEAD")}, {QStringLiteral("path"), QStringLiteral("config/network.yaml")},
                                                                                  {QStringLiteral("startLine"), 0}, {QStringLiteral("endLine"), 0}});
        QVERIFY(shown.value(QStringLiteral("text")).toString().contains(QStringLiteral("1: retry: 3")));
        const QVariantMap log = invoke(gitContext, QStringLiteral("git_log"), {{QStringLiteral("ref"), QString()}, {QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 5}});
        QCOMPARE(log.value(QStringLiteral("commits")).toList().size(), 1);

        // Options and ranges are not refs.
        QString code;
        invoke(gitContext, QStringLiteral("git_log"), {{QStringLiteral("ref"), QStringLiteral("--output=/tmp/x")}, {QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 5}}, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));
        code.clear();
        invoke(gitContext, QStringLiteral("git_diff"), {{QStringLiteral("base"), QString()}, {QStringLiteral("paths"), QStringList{QStringLiteral("../outside")}},
                                                        {QStringLiteral("staged"), false}, {QStringLiteral("statOnly"), true}}, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));
    }

    // A Library can be a subfolder of a repository. Git run from there
    // still reports the whole repository, so every Git tool must see only
    // the Library's folder: statuses, diffs (staged, unstaged, history),
    // logs, shown commits, renames across the edge, deletions, untracked
    // files, explicit paths, and a linked worktree of the same repository.
    void gitToolsSeeOnlyTheLibrarysFolder()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git is needed");
        }
        const QString repo = m_directory.filePath(QString::fromUtf8("scoped repo \xc3\xbcn\xc3\xaf" "code"));
        QDir().mkpath(repo);
        const auto git = [&](const QStringList &arguments) { QVERIFY2(GitWorktrees::run(repo, arguments).ok(), qPrintable(arguments.join(' '))); };
        const auto put = [&](const QString &path, const QByteArray &text) { writeFile(QDir(repo).filePath(path), text); };
        git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        git({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.invalid")});
        git({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")});
        put(QStringLiteral("authorized/src/app.c"), "AUTHSRC one\n");
        put(QStringLiteral("authorized/tests/test.c"), "AUTHTEST one\n");
        put(QStringLiteral("authorized/README.md"), "AUTHREADME one\n");
        put(QStringLiteral("authorized/moved-out.txt"), "AUTHMOVEDOUT\n");
        put(QStringLiteral("private/confidential.txt"), "PRIVMARK one\n");
        put(QStringLiteral("private/moved-in.txt"), "travels in\n");
        put(QStringLiteral("private/staged-move.txt"), "staged move\n");
        put(QStringLiteral("other-project/configuration.json"), "{\"OTHERMARK\": 1}\n");
        put(QStringLiteral("root-only.txt"), "ROOTMARK one\n");
        git({QStringLiteral("add"), QStringLiteral("-A")});
        git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Initial")});
        put(QStringLiteral("authorized/src/app.c"), "AUTHSRC two\n");
        put(QStringLiteral("private/confidential.txt"), "PRIVMARK two\n");
        git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-am"), QStringLiteral("Touch both")});
        put(QStringLiteral("private/confidential.txt"), "PRIVMARK three\n");
        git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-am"), QStringLiteral("PRIVSUBJECT only")});
        git({QStringLiteral("mv"), QStringLiteral("private/moved-in.txt"), QStringLiteral("authorized/moved-in.txt")});
        git({QStringLiteral("mv"), QStringLiteral("authorized/moved-out.txt"), QStringLiteral("other-project/moved-out.txt")});
        git({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Move across")});
        // Working tree: unstaged, staged, deleted, untracked, a staged move in.
        put(QStringLiteral("authorized/src/app.c"), "AUTHSRC unstaged\n");
        put(QStringLiteral("private/confidential.txt"), "PRIVMARK unstaged\n");
        put(QStringLiteral("authorized/README.md"), "AUTHREADME staged\n");
        put(QStringLiteral("other-project/configuration.json"), "{\"OTHERMARK\": 2}\n");
        git({QStringLiteral("add"), QStringLiteral("authorized/README.md"), QStringLiteral("other-project/configuration.json")});
        QVERIFY(QFile::remove(QDir(repo).filePath(QStringLiteral("authorized/tests/test.c"))));
        QVERIFY(QFile::remove(QDir(repo).filePath(QStringLiteral("root-only.txt"))));
        put(QStringLiteral("authorized/new.txt"), "AUTHNEW\n");
        put(QStringLiteral("private/untracked-secret.txt"), "PRIVMARK untracked\n");
        git({QStringLiteral("mv"), QStringLiteral("private/staged-move.txt"), QStringLiteral("authorized/staged-move.txt")});

        // Everything outside authorized/: markers and paths.
        const QStringList outside{QStringLiteral("PRIVMARK"), QStringLiteral("PRIVSUBJECT"), QStringLiteral("OTHERMARK"), QStringLiteral("ROOTMARK"),
                                  QStringLiteral("private"), QStringLiteral("other-project"), QStringLiteral("root-only"), QStringLiteral("confidential")};
        const QStringList outsideSrc = outside + QStringList{QStringLiteral("AUTHREADME"), QStringLiteral("AUTHTEST"), QStringLiteral("README"),
                                                             QStringLiteral("tests/"), QStringLiteral("AUTHNEW"), QStringLiteral("moved-in")};
        const QVariantMap noDiff{{QStringLiteral("base"), QString()}, {QStringLiteral("paths"), QStringList()}, {QStringLiteral("staged"), false}, {QStringLiteral("statOnly"), false}};
        const auto diffWith = [&](const QString &base, bool staged, const QStringList &paths = {}) {
            QVariantMap input = noDiff;
            input.insert(QStringLiteral("base"), base);
            input.insert(QStringLiteral("staged"), staged);
            input.insert(QStringLiteral("paths"), paths);
            return input;
        };
        const QVariantMap allLog{{QStringLiteral("ref"), QString()}, {QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 20}};
        const auto show = [](const QString &ref) {
            return QVariantMap{{QStringLiteral("ref"), ref}, {QStringLiteral("path"), QString()}, {QStringLiteral("startLine"), 0}, {QStringLiteral("endLine"), 0}};
        };
        // Every Git result for a Library root, as the JSON a model would get.
        const auto everything = [&](const QString &root) {
            AITools::Context gitContext = context({AgentPolicy::libraryRead});
            gitContext.libraryRoot = root;
            QStringList seen;
            seen.append(JsonValuesText(invoke(gitContext, QStringLiteral("git_status"), {})));
            for (const QVariantMap &input : {noDiff, diffWith(QString(), true), diffWith(QStringLiteral("HEAD~3"), false), diffWith(QStringLiteral("HEAD~1"), true)}) {
                seen.append(JsonValuesText(invoke(gitContext, QStringLiteral("git_diff"), input)));
            }
            seen.append(JsonValuesText(invoke(gitContext, QStringLiteral("git_log"), allLog)));
            for (const QString &ref : {QStringLiteral("HEAD"), QStringLiteral("HEAD~1"), QStringLiteral("HEAD~2"), QStringLiteral("HEAD~3")}) {
                QString code;
                seen.append(JsonValuesText(invoke(gitContext, QStringLiteral("git_show"), show(ref), &code)) + code);
            }
            return seen.join(QLatin1Char('\n'));
        };
        const auto assertNone = [](const QString &text, const QStringList &forbidden, const char *where) {
            for (const QString &marker : forbidden) {
                QVERIFY2(!text.contains(marker, Qt::CaseInsensitive), qPrintable(QStringLiteral("%1 leaked into %2:\n%3").arg(marker, QString::fromUtf8(where), text.left(3000))));
            }
        };

        // 1. The whole repository: everything is visible, as before.
        const QString whole = everything(repo);
        for (const QString &marker : {QStringLiteral("PRIVMARK unstaged"), QStringLiteral("OTHERMARK"), QStringLiteral("PRIVSUBJECT"), QStringLiteral("root-only.txt"),
                                      QStringLiteral("AUTHSRC unstaged")}) {
            QVERIFY2(whole.contains(marker), qPrintable(marker));
        }

        // 2. authorized/ only.
        const QString library = QDir(repo).filePath(QStringLiteral("authorized"));
        const QString scoped = everything(library);
        assertNone(scoped, outside, "authorized/");
        for (const QString &marker : {QStringLiteral("AUTHSRC unstaged"), QStringLiteral("AUTHREADME staged"), QStringLiteral("src/app.c"), QStringLiteral("new.txt"),
                                      QStringLiteral("tests/test.c"), QStringLiteral("moved-in.txt"), QStringLiteral("staged-move.txt"), QStringLiteral("Touch both")}) {
            QVERIFY2(scoped.contains(marker), qPrintable(marker + QStringLiteral(" missing from:\n") + scoped.left(3000)));
        }
        AITools::Context nested = context({AgentPolicy::libraryRead});
        nested.libraryRoot = library;
        const QVariantMap status = invoke(nested, QStringLiteral("git_status"), {});
        QStringList paths;
        for (const QVariant &change : status.value(QStringLiteral("changes")).toList()) {
            paths.append(change.toMap().value(QStringLiteral("path")).toString());
        }
        QVERIFY2(paths.contains(QStringLiteral("src/app.c")) && paths.contains(QStringLiteral("tests/test.c")) && paths.contains(QStringLiteral("new.txt")), qPrintable(paths.join(',')));
        QVERIFY(status.value(QStringLiteral("scope")).toString().contains(QStringLiteral("authorized")));
        // A commit that changes only other folders isn't shown.
        QString code;
        invoke(nested, QStringLiteral("git_show"), show(QStringLiteral("HEAD~1")), &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));
        // Logs list only commits that change the Library.
        QStringList subjects;
        for (const QVariant &commit : invoke(nested, QStringLiteral("git_log"), allLog).value(QStringLiteral("commits")).toList()) {
            subjects.append(commit.toMap().value(QStringLiteral("subject")).toString());
        }
        QCOMPARE(subjects, (QStringList{QStringLiteral("Move across"), QStringLiteral("Touch both"), QStringLiteral("Initial")}));
        // 10, 11. Explicit and empty path selections.
        const QString one = JsonValuesText(invoke(nested, QStringLiteral("git_diff"), diffWith(QString(), false, {QStringLiteral("src/app.c")})));
        QVERIFY(one.contains(QStringLiteral("AUTHSRC unstaged")));
        QVERIFY(!one.contains(QStringLiteral("tests/test.c")));
        // A historical file is read from the Library's folder only.
        const QVariantMap old = invoke(nested, QStringLiteral("git_show"), {{QStringLiteral("ref"), QStringLiteral("HEAD~3")}, {QStringLiteral("path"), QStringLiteral("src/app.c")},
                                                                         {QStringLiteral("startLine"), 0}, {QStringLiteral("endLine"), 0}});
        QVERIFY(old.value(QStringLiteral("text")).toString().contains(QStringLiteral("AUTHSRC one")));

        // 3. authorized/src/ only.
        assertNone(everything(QDir(repo).filePath(QStringLiteral("authorized/src"))), outsideSrc, "authorized/src/");

        // 13. A linked worktree of the repository, opened at the same folder.
        const QString worktree = m_directory.filePath(QStringLiteral("scoped worktree"));
        git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("agent/test"), worktree});
        writeFile(QDir(worktree).filePath(QStringLiteral("authorized/src/app.c")), "AUTHSRC worktree\n");
        writeFile(QDir(worktree).filePath(QStringLiteral("private/confidential.txt")), "PRIVMARK worktree\n");
        const QString inWorktree = everything(QDir(worktree).filePath(QStringLiteral("authorized")));
        assertNone(inWorktree, outside, "worktree authorized/");
        QVERIFY(inWorktree.contains(QStringLiteral("AUTHSRC worktree")));
    }

private:
    static QString JsonValuesText(const QVariantMap &map)
    {
        return QString::fromUtf8(QJsonDocument::fromVariant(map).toJson(QJsonDocument::Compact));
    }
};

QTEST_GUILESS_MAIN(CoreExecutionTest)
#include "core_execution_test.moc"
