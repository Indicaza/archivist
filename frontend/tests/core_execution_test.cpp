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

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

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
        return spec;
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

        // Without isolation, only build and test programs run.
        qputenv("ARCHIVIST_COMMAND_ISOLATION", "none");
        QCOMPARE(CommandSandbox::available().mechanism, QStringLiteral("none"));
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
        const QString outside = m_directory.filePath(QStringLiteral("outside.txt"));
        writeFile(QDir(m_root).filePath(QStringLiteral("probe.py")), QStringLiteral(
            "import os, socket\n"
            "open('inside.txt', 'w').write('ok')\n"
            "try:\n    open(%1, 'w').write('escaped')\n    print('WRITE-ESCAPED')\nexcept OSError:\n    print('WRITE-BLOCKED')\n"
            "try:\n    socket.create_connection(('1.1.1.1', 80), timeout=3)\n    print('NET-OPEN')\nexcept OSError:\n    print('NET-BLOCKED')\n"
            "print('KEY=' + str(os.environ.get('OPENAI_API_KEY')))\n").arg(QStringLiteral("'") + outside + QStringLiteral("'")).toUtf8());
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
        const QVariantMap result = invoke(context({AgentPolicy::libraryRead, AgentPolicy::codeExecute}), QStringLiteral("run_command"), input, &code);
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

private:
    static QString JsonValuesText(const QVariantMap &map)
    {
        return QString::fromUtf8(QJsonDocument::fromVariant(map).toJson(QJsonDocument::Compact));
    }
};

QTEST_GUILESS_MAIN(CoreExecutionTest)
#include "core_execution_test.moc"
