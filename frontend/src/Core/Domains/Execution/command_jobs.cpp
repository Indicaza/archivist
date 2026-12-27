#include "command_jobs.h"

#include "command_diagnostics.h"
#include "command_sandbox.h"

#include "Core/Database/sqlite_statement.h"
#include "Core/Support/app_profile.h"
#include "Core/core_error.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QStandardPaths>
#include <QWaitCondition>

#include <atomic>
#include <system_error>
#include <memory>
#include <thread>

#if defined(Q_OS_UNIX)
#include <csignal>
#include <unistd.h>
#endif
#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace CommandJobs
{
namespace
{
constexpr int maximumRunningJobs = 4;
constexpr qint64 maximumLogBytes = 64LL * 1024 * 1024;

struct State
{
    QMutex mutex;
    QWaitCondition done;
    bool finished = false;
    std::atomic<bool> cancelRequested{false};
    std::atomic<qint64> processId{0};
};

struct Registry
{
    QMutex mutex;
    QHash<QString, std::shared_ptr<State>> jobs;
    QList<std::function<void(const QVariantMap &)>> listeners;
};

Registry &registry()
{
    static Registry *instance = new Registry; // outlives static destruction
    return *instance;
}

// Jobs created before this moment belong to an earlier process.
const QString &processStartedAt()
{
    static const QString started = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    return started;
}

QString now()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QString artifactsDirectory()
{
    return QDir(AppProfile::dataLocation()).filePath(QStringLiteral("artifacts/jobs"));
}

[[noreturn]] void refuse(const QString &code, const QString &message, QVariantMap details = {})
{
    details.insert(QStringLiteral("code"), code);
    throw CoreError(message, details);
}

bool inside(const QString &path, const QString &root)
{
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString cleanRoot = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
#if defined(Q_OS_WIN)
    const Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
    return cleanPath.compare(cleanRoot, sensitivity) == 0 || cleanPath.startsWith(cleanRoot + QLatin1Char('/'), sensitivity);
}

QVariantMap rowToJob(const QVariantMap &row)
{
    const QString id = row.value(QStringLiteral("id")).toString();
    QVariantMap job{
        {QStringLiteral("id"), id},
        {QStringLiteral("toolId"), row.value(QStringLiteral("tool_id"))},
        {QStringLiteral("runId"), CoreValues::nullable(row.value(QStringLiteral("run_id")))},
        {QStringLiteral("chatId"), CoreValues::nullable(row.value(QStringLiteral("chat_id")))},
        {QStringLiteral("taskId"), CoreValues::nullable(row.value(QStringLiteral("task_id")))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("label"), row.value(QStringLiteral("label"))},
        {QStringLiteral("argv"), JsonValues::parse(row.value(QStringLiteral("argv_json")).toString())},
        {QStringLiteral("workingDirectory"), row.value(QStringLiteral("working_directory"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("exitCode"), CoreValues::nullable(row.value(QStringLiteral("exit_code")))},
        {QStringLiteral("isolation"), row.value(QStringLiteral("isolation"))},
        {QStringLiteral("network"), row.value(QStringLiteral("network")).toInt() != 0},
        {QStringLiteral("summary"), JsonValues::parseObject(row.value(QStringLiteral("summary_json")).toString())},
        {QStringLiteral("log"), QVariantMap{
            {QStringLiteral("artifact"), QStringLiteral("job:") + id},
            {QStringLiteral("bytes"), row.value(QStringLiteral("log_bytes"))},
            {QStringLiteral("sha256"), row.value(QStringLiteral("log_sha256"))},
            {QStringLiteral("path"), row.value(QStringLiteral("log_path"))},
        }},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("startedAt"), CoreValues::nullable(row.value(QStringLiteral("started_at")))},
        {QStringLiteral("finishedAt"), CoreValues::nullable(row.value(QStringLiteral("finished_at")))},
    };
    const QDateTime started = QDateTime::fromString(row.value(QStringLiteral("started_at")).toString(), Qt::ISODateWithMs);
    const QDateTime finished = QDateTime::fromString(row.value(QStringLiteral("finished_at")).toString(), Qt::ISODateWithMs);
    if (started.isValid()) {
        job.insert(QStringLiteral("durationMs"), started.msecsTo(finished.isValid() ? finished : QDateTime::currentDateTimeUtc()));
    }
    return job;
}

void finish(const QString &databasePath, const QString &jobId, const QString &status, const QVariant &exitCode, const QVariantMap &summary,
            qint64 bytes, const QString &sha256)
{
    try {
        CoreDatabase database;
        database.open(databasePath);
        database.prepare(QStringLiteral("UPDATE tool_jobs SET status = ?1, exit_code = ?2, summary_json = ?3, log_bytes = ?4, log_sha256 = ?5, "
                                        "finished_at = ?6 WHERE id = ?7"))
            .bindAll({status, exitCode, JsonValues::toJsonString(summary), bytes, sha256, now(), jobId})
            .run();
        const QVariantMap finished = job(database, jobId);
        QList<std::function<void(const QVariantMap &)>> listeners;
        {
            QMutexLocker lock(&registry().mutex);
            listeners = registry().listeners;
        }
        for (const auto &listener : listeners) {
            listener(finished);
        }
    } catch (const std::exception &error) {
        qWarning("Archivist could not record the end of job %s: %s", qPrintable(jobId), error.what());
    }
}

// A finished job leaves memory: its row and log are the record. Waiters
// keep their own reference to the state.
void release(const QString &jobId)
{
    QMutexLocker lock(&registry().mutex);
    registry().jobs.remove(jobId);
}

#if defined(Q_OS_WIN)
// A job object holding the command and every process it starts, so cancel,
// timeout and quitting stop the whole tree (KILL_ON_JOB_CLOSE). A child
// started in the instant before the command joins it can escape.
struct ProcessTree
{
    HANDLE job = nullptr;
    explicit ProcessTree(qint64 processId)
    {
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job) {
            return;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(processId));
        if (process) {
            AssignProcessToJobObject(job, process);
            CloseHandle(process);
        }
    }
    ~ProcessTree()
    {
        if (job) {
            CloseHandle(job);
        }
    }
    void stop()
    {
        if (job) {
            TerminateJobObject(job, 1);
        }
    }
    ProcessTree(const ProcessTree &) = delete;
    ProcessTree &operator=(const ProcessTree &) = delete;
};
#endif

void runJob(std::shared_ptr<State> state, Spec spec, CommandSandbox::Launch launch, QProcessEnvironment environment, QString databasePath,
            QString jobId, QString logPath, QVariantMap policy)
{
    QFile log(logPath);
    if (!log.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning("Archivist could not open the log of job %s", qPrintable(jobId));
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    CommandDiagnostics::Collector collector;
    qint64 bytes = 0;
    bool logCut = false;
    QByteArray pending;

    const auto write = [&](const QByteArray &chunk) {
        if (chunk.isEmpty()) {
            return;
        }
        if (bytes + chunk.size() <= maximumLogBytes) {
            log.write(chunk);
            hash.addData(chunk);
        } else {
            logCut = true;
        }
        bytes += chunk.size();
        pending += chunk;
        qsizetype newline = 0;
        while ((newline = pending.indexOf('\n')) >= 0) {
            collector.addLine(QString::fromUtf8(pending.constData(), newline));
            pending.remove(0, newline + 1);
        }
    };

    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(spec.workingDirectory);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setInputChannelMode(QProcess::ManagedInputChannel);
#if defined(Q_OS_UNIX)
    // Its own process group, so cancelling stops the whole tree (npm and
    // the node it starts, ninja and its compilers).
    process.setChildProcessModifier([]() { ::setpgid(0, 0); });
#endif
    process.start(launch.program, launch.arguments);
    QString status;
    QVariant exitCode;
    if (!process.waitForStarted(10000)) {
        write(QStringLiteral("Archivist could not start %1: %2\n").arg(launch.program, process.errorString()).toUtf8());
        status = failed;
    } else {
        process.closeWriteChannel();
        state->processId = process.processId();
#if defined(Q_OS_WIN)
        ProcessTree tree(process.processId());
#endif
        try {
            CoreDatabase database;
            database.open(databasePath);
            database.prepare(QStringLiteral("UPDATE tool_jobs SET status = ?1, started_at = ?2 WHERE id = ?3")).bindAll({running, now(), jobId}).run();
        } catch (const std::exception &) {
        }
        QElapsedTimer clock;
        clock.start();
        const qint64 deadline = qint64(spec.timeoutSeconds) * 1000;
        bool stopped = false;
        while (process.state() != QProcess::NotRunning) {
            process.waitForReadyRead(200);
            write(process.readAll());
            const bool cancel = state->cancelRequested.load();
            const bool late = clock.elapsed() > deadline;
            if ((cancel || late) && !stopped) {
                stopped = true;
                status = cancel ? cancelled : timedOut;
#if defined(Q_OS_UNIX)
                if (process.processId() > 0) {
                    ::kill(-pid_t(process.processId()), SIGTERM);
                }
#endif
#if defined(Q_OS_WIN)
                tree.stop();
#endif
                process.terminate();
                if (!process.waitForFinished(3000)) {
#if defined(Q_OS_UNIX)
                    if (process.processId() > 0) {
                        ::kill(-pid_t(process.processId()), SIGKILL);
                    }
#endif
                    process.kill();
                    process.waitForFinished(3000);
                }
            }
        }
        write(process.readAll());
        if (status.isEmpty()) {
            if (process.exitStatus() == QProcess::NormalExit) {
                exitCode = process.exitCode();
                status = process.exitCode() == 0 ? completed : failed;
            } else {
                status = failed;
                write(QByteArrayLiteral("\n[Archivist: the process crashed]\n"));
            }
        }
    }
    if (!pending.isEmpty()) {
        collector.addLine(QString::fromUtf8(pending));
    }
    collector.finish();
    log.close();
    QVariantMap summary = collector.summary();
    if (logCut) {
        summary.insert(QStringLiteral("logCutAtBytes"), maximumLogBytes);
    }
    summary.insert(QStringLiteral("policy"), policy);
    finish(databasePath, jobId, status, exitCode, summary, bytes, QString::fromLatin1(hash.result().toHex()));

    {
        QMutexLocker lock(&state->mutex);
        state->finished = true;
        state->done.wakeAll();
    }
    release(jobId);
}

std::shared_ptr<State> stateOf(const QString &jobId)
{
    QMutexLocker lock(&registry().mutex);
    return registry().jobs.value(jobId);
}
}

int recoverInterrupted(CoreDatabase &database)
{
    if (!database.tableExists(QStringLiteral("tool_jobs"))) {
        return 0;
    }
    database
        .prepare(QStringLiteral("UPDATE tool_jobs SET status = 'interrupted', finished_at = ?1, summary_json = json_set(summary_json, '$.note', ?2) "
                                "WHERE status IN ('queued', 'running') AND created_at < ?3"))
        .bindAll({now(), QStringLiteral("Archivist stopped while this ran, so its outcome is unknown. It was not run again."), processStartedAt()})
        .run();
    return database.changes();
}

QStringList protectedFolders(CoreDatabase &database, const QStringList &extra)
{
    // The person's home folder is added by confinement().
    QStringList hidden = extra;
    hidden << AppProfile::dataLocation() << AppProfile::cacheLocation() << AppProfile::profilesRoot() << QFileInfo(database.path()).absolutePath();
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT root_path FROM libraries")).all()) {
        const QString root = row.value(QStringLiteral("root_path")).toString();
        if (!root.isEmpty()) {
            hidden.append(root);
        }
    }
    return hidden;
}

QString start(CoreDatabase &database, const Spec &input)
{
    (void)processStartedAt();
    recoverInterrupted(database);
    Spec spec = input;
    if (spec.argv.isEmpty() || spec.argv.first().trimmed().isEmpty()) {
        refuse(QStringLiteral("COMMAND_REFUSED"), QStringLiteral("No program to run."));
    }
    const QString program = spec.argv.first();
    const QString name = QFileInfo(program).completeBaseName().toLower();
    static const QStringList never{QStringLiteral("git"), QStringLiteral("gh"), QStringLiteral("sudo"), QStringLiteral("su"),
                                   QStringLiteral("doas"), QStringLiteral("runas"), QStringLiteral("ssh"), QStringLiteral("scp")};
    if (never.contains(name)) {
        refuse(QStringLiteral("COMMAND_REFUSED"),
               name == QStringLiteral("git") || name == QStringLiteral("gh")
                   ? QStringLiteral("Git runs through the git_* tools, which keep it read-only or inside an agent worktree.")
                   : QStringLiteral("%1 never runs from an agent.").arg(name));
    }
    if (spec.workRoot.isEmpty() || !QFileInfo(spec.workRoot).isDir()) {
        refuse(QStringLiteral("OUTSIDE_WORK_ROOT"), QStringLiteral("This conversation has no folder to run commands in."));
    }
    if (spec.workingDirectory.isEmpty()) {
        spec.workingDirectory = spec.workRoot;
    }
    if (!inside(spec.workingDirectory, spec.workRoot) || !QFileInfo(spec.workingDirectory).isDir()) {
        refuse(QStringLiteral("OUTSIDE_WORK_ROOT"), QStringLiteral("The working directory must be a folder inside the Library."));
    }

    const QString jobId = CoreValues::newId();
    const QString scratch = QDir(artifactsDirectory()).filePath(jobId + QStringLiteral(".scratch"));
    QDir().mkpath(scratch);
    const QProcessEnvironment environment = CommandSandbox::environment(QProcessEnvironment::systemEnvironment(), scratch);
    // A program given by path must be the project's own, checked before
    // anything else. Then policy before lookup: without a sandbox, a program
    // outside the build and test list is refused whether or not it is
    // installed.
    if (!QDir::isAbsolutePath(program) && (program.contains(QLatin1Char('/')) || program.contains(QLatin1Char('\\')))
        && !inside(QDir(spec.workingDirectory).absoluteFilePath(program), spec.workRoot)) {
        refuse(QStringLiteral("OUTSIDE_WORK_ROOT"), QStringLiteral("A program given by path must be inside the Library."));
    }
    // The application decides, not the model: the network opens only when
    // the person authorized it, and without a sandbox nothing runs unless
    // they allowed that. Never a silent fallback to weaker isolation.
    const CommandSandbox::Isolation isolation = CommandSandbox::available();
    const CommandSandbox::Decision decision =
        CommandSandbox::decide(isolation, spec.network, {spec.networkAuthorized, spec.withoutSandboxAuthorized, spec.workWritable});
    if (!decision.policy) {
        refuse(decision.code, decision.message, {{QStringLiteral("isolation"), isolation.toMap()}, {QStringLiteral("requested"), QVariantMap{
            {QStringLiteral("network"), spec.network}}}});
    }
    const CommandSandbox::Policy &policy = *decision.policy;
    if (!isolation.isolated() && !CommandSandbox::allowedWithoutIsolation(program)) {
        refuse(QStringLiteral("NOT_ALLOWED_WITHOUT_ISOLATION"),
               QStringLiteral("There's no sandbox on this computer, so only build and test programs may run (npm, cmake, ctest, ninja, make, "
                              "cargo, go, python, pytest, dotnet, ...). %1 isn't one.").arg(program),
               {{QStringLiteral("isolation"), isolation.toMap()}});
    }
    // Resolve the program the way the command will see it: a path inside the
    // work folder, or a name on the allowlisted PATH.
    QString resolved;
    if (QDir::isAbsolutePath(program)) {
        // An installed program named by its full path (/usr/bin/python3).
        resolved = QFileInfo(program).isExecutable() && QFileInfo(program).isFile() ? program : QString();
    } else if (program.contains(QLatin1Char('/')) || program.contains(QLatin1Char('\\'))) {
        // A project script (./scripts/check.sh), inside the work root (above).
        const QString candidate = QDir(spec.workingDirectory).absoluteFilePath(program);
        resolved = QFileInfo(candidate).isExecutable() ? candidate : QString();
    } else {
        resolved = QStandardPaths::findExecutable(program, environment.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts));
    }
    if (resolved.isEmpty()) {
        refuse(QStringLiteral("PROGRAM_NOT_FOUND"), QStringLiteral("%1 isn't installed or isn't on PATH.").arg(program));
    }

    QStringList argv = spec.argv;
    argv[0] = resolved;
    CommandSandbox::Confinement confinement = CommandSandbox::confinement(spec.workRoot, scratch, policy.networkOpen && isolation.isolated(),
                                                                          protectedFolders(database, spec.hidden), environment);
    confinement.workWritable = spec.workWritable;
    const CommandSandbox::Launch launch = CommandSandbox::wrap(isolation, argv, confinement);
    const QString logPath = QDir(artifactsDirectory()).filePath(jobId + QStringLiteral(".log"));
    // The limit check and the slot are one step under the registry lock, so
    // callers starting at once can't all pass the check.
    const auto state = std::make_shared<State>();
    {
        QMutexLocker lock(&registry().mutex);
        const int active = int(registry().jobs.size());
        if (active >= maximumRunningJobs) {
            refuse(QStringLiteral("TOO_MANY_JOBS"), QStringLiteral("%1 commands are already running. Wait for one with job_wait.").arg(active));
        }
        registry().jobs.insert(jobId, state);
    }
    try {
    database
        .prepare(QStringLiteral("INSERT INTO tool_jobs (id, run_id, chat_id, task_id, tool_id, kind, status, label, argv_json, working_directory, "
                                "isolation, network, log_path, created_at, summary_json) VALUES (?1, ?2, ?3, ?4, ?5, ?6, 'queued', ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14)"))
        .bindAll({jobId, CoreValues::nullableString(spec.runId), CoreValues::nullableString(spec.chatId), CoreValues::nullableString(spec.taskId),
                  spec.toolId, spec.kind, spec.label.left(200), JsonValues::toJsonString(QVariant(spec.argv)), spec.workingDirectory,
                  isolation.mechanism, policy.networkOpen ? 1 : 0, logPath, now(), JsonValues::toJsonString(QVariantMap{{QStringLiteral("policy"), policy.toMap()}})})
        .run();
    } catch (...) {
        release(jobId);
        throw;
    }

    try {
        std::thread(runJob, state, spec, launch, environment, database.path(), jobId, logPath, policy.toMap()).detach();
    } catch (const std::system_error &error) {
        release(jobId);
        finish(database.path(), jobId, failed, QVariant(), {{QStringLiteral("note"), QStringLiteral("Archivist could not start a thread for it.")},
                                                            {QStringLiteral("policy"), policy.toMap()}}, 0, QString());
        refuse(QStringLiteral("COMMAND_REFUSED"), QStringLiteral("Archivist could not start the command: %1").arg(QString::fromLocal8Bit(error.what())));
    }
    return jobId;
}

QVariantMap job(CoreDatabase &database, const QString &jobId)
{
    recoverInterrupted(database);
    const auto row = database.prepare(QStringLiteral("SELECT * FROM tool_jobs WHERE id = ?1")).bind(1, jobId).one();
    return row ? rowToJob(*row) : QVariantMap();
}

QVariantMap wait(CoreDatabase &database, const QString &jobId, int timeoutMs, const std::function<bool()> &cancelledCheck)
{
    const std::shared_ptr<State> state = stateOf(jobId);
    if (state && timeoutMs > 0) {
        QElapsedTimer clock;
        clock.start();
        QMutexLocker lock(&state->mutex);
        while (!state->finished && clock.elapsed() < timeoutMs) {
            if (cancelledCheck && cancelledCheck()) {
                break;
            }
            state->done.wait(&state->mutex, std::min<qint64>(250, timeoutMs - clock.elapsed()));
        }
    }
    return job(database, jobId);
}

bool cancel(const QString &jobId)
{
    const std::shared_ptr<State> state = stateOf(jobId);
    if (!state) {
        return false;
    }
    QMutexLocker lock(&state->mutex);
    if (state->finished) {
        return false;
    }
    state->cancelRequested = true;
    return true;
}

QVariantList jobs(CoreDatabase &database, const QString &chatId, const QString &taskId, int limit)
{
    recoverInterrupted(database);
    QVariantList result;
    auto statement = database.prepare(QStringLiteral(
        "SELECT * FROM tool_jobs WHERE (?1 <> '' AND chat_id = ?1) OR (?2 <> '' AND task_id = ?2) ORDER BY created_at DESC LIMIT ?3"));
    statement.bindAll({chatId, taskId, std::max(1, limit)});
    for (const QVariantMap &row : statement.all()) {
        result.append(rowToJob(row));
    }
    return result;
}

QVariantMap output(CoreDatabase &database, const QString &jobId, int startLine, int lineCount, const QString &pattern, int context, int maxChars)
{
    const QVariantMap found = job(database, jobId);
    const QString path = found.value(QStringLiteral("log")).toMap().value(QStringLiteral("path")).toString();
    QFile file(path);
    QVariantList lines;
    qint64 total = 0;
    qint64 chars = 0;
    bool truncated = false;
    qint64 nextLine = 0;
    if (!found.isEmpty() && file.open(QIODevice::ReadOnly)) {
        const qint64 first = std::max(1, startLine);
        const qint64 last = lineCount > 0 ? first + lineCount - 1 : first + 199;
        QList<QPair<qint64, QString>> window; // context before a match
        qint64 printUntil = 0;
        while (!file.atEnd()) {
            QString text = QString::fromUtf8(file.readLine());
            while (text.endsWith(QLatin1Char('\n')) || text.endsWith(QLatin1Char('\r'))) {
                text.chop(1);
            }
            ++total;
            bool take = false;
            if (pattern.isEmpty()) {
                take = total >= first && total <= last;
            } else if (text.contains(pattern, Qt::CaseInsensitive)) {
                for (const auto &before : std::as_const(window)) {
                    if (!truncated) {
                        lines.append(QVariantMap{{QStringLiteral("n"), before.first}, {QStringLiteral("text"), before.second.left(500)}});
                        chars += before.second.size();
                    }
                }
                window.clear();
                take = true;
                printUntil = total + context;
            } else if (total <= printUntil) {
                take = true;
            } else {
                window.append({total, text});
                while (window.size() > context) {
                    window.removeFirst();
                }
            }
            if (take && !truncated) {
                if (chars + text.size() > maxChars) {
                    truncated = true;
                    nextLine = total;
                } else {
                    lines.append(QVariantMap{{QStringLiteral("n"), total}, {QStringLiteral("text"), text.left(500)}});
                    chars += std::min<qsizetype>(text.size(), 500);
                }
            }
        }
        if (pattern.isEmpty() && !truncated && last < total) {
            nextLine = last + 1;
        }
    }
    QVariantMap result{
        {QStringLiteral("jobId"), jobId},
        {QStringLiteral("lines"), lines},
        {QStringLiteral("totalLines"), total},
        {QStringLiteral("truncated"), truncated},
    };
    if (nextLine > 0) {
        result.insert(QStringLiteral("nextLine"), nextLine);
    }
    return result;
}

void addFinishedListener(std::function<void(const QVariantMap &job)> listener)
{
    QMutexLocker lock(&registry().mutex);
    registry().listeners.append(std::move(listener));
}

int runningCount()
{
    QMutexLocker lock(&registry().mutex);
    int active = 0;
    for (const auto &state : std::as_const(registry().jobs)) {
        QMutexLocker inner(&state->mutex);
        active += state->finished ? 0 : 1;
    }
    return active;
}

int trackedCount()
{
    QMutexLocker lock(&registry().mutex);
    return int(registry().jobs.size());
}

void shutdown(int timeoutMs)
{
    QList<std::shared_ptr<State>> states;
    {
        QMutexLocker lock(&registry().mutex);
        states = registry().jobs.values();
    }
    for (const auto &state : states) {
        state->cancelRequested = true;
    }
    QElapsedTimer clock;
    clock.start();
    for (const auto &state : states) {
        QMutexLocker lock(&state->mutex);
        while (!state->finished && clock.elapsed() < timeoutMs) {
            state->done.wait(&state->mutex, 100);
        }
    }
}
}
