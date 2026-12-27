#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

// Commands an agent runs (builds, tests, project scripts) as durable jobs.
// See EXECUTION.md.
//
// start() checks the request, writes a tool_jobs row and starts the process
// on its own thread; the caller gets a job id at once. wait() blocks until
// the job ends or a deadline passes, woken by the job's own completion, not
// by polling, so a model never spends rounds asking "is it done yet". The
// output goes to a log file under <profile data>/artifacts/jobs/ while a
// CommandDiagnostics::Collector reads it line by line; the row keeps the
// summary, the log's size and SHA-256, and the exit code. That record is
// the evidence: an agent saying tests passed proves nothing, the job's row
// says what the executor saw.
//
// A job that was running when Archivist stopped is marked "interrupted" the
// next time jobs are read and is never started again on its own: its
// outcome is unknown, and running it twice could repeat a write.
namespace CommandJobs
{
inline const QString queued = QStringLiteral("queued");
inline const QString running = QStringLiteral("running");
inline const QString completed = QStringLiteral("completed"); // exit code 0
inline const QString failed = QStringLiteral("failed");       // started, exited non-zero
inline const QString cancelled = QStringLiteral("cancelled");
inline const QString timedOut = QStringLiteral("timed_out");
inline const QString interrupted = QStringLiteral("interrupted");

struct Spec
{
    QString toolId;
    QString runId;
    QString chatId;
    QString taskId;
    QString kind = QStringLiteral("command"); // command | build | test | lint
    QString label;
    QStringList argv;
    // Absolute. Must be inside workRoot.
    QString workingDirectory;
    // The folder the command may write: the Library root or an agent
    // worktree. Everything else is read-only where isolation allows.
    QString workRoot;
    // What the model asked for. Only a request: the network opens only when
    // networkAuthorized is also set (CommandSandbox::decide).
    bool network = false;
    // What the person allowed this Agent, from the tool context's granted
    // permissions (code.network, code.unsandboxed). Never from model input.
    bool networkAuthorized = false;
    bool withoutSandboxAuthorized = false;
    // False for a delegated task outside its own worktree: the work folder
    // is read-only where a sandbox can enforce it.
    bool workWritable = true;
    // More folders the command must not read, beyond the person's home
    // folder, Archivist's profile and the other Libraries.
    QStringList hidden;
    int timeoutSeconds = 600;
};

// Throws CoreError with details.code: COMMAND_REFUSED (a program that
// never runs through here, like git or sudo), OUTSIDE_WORK_ROOT,
// NETWORK_NOT_AUTHORIZED, SANDBOX_UNAVAILABLE (no sandbox and the person
// didn't allow running without one), NOT_ALLOWED_WITHOUT_ISOLATION,
// PROGRAM_NOT_FOUND, TOO_MANY_JOBS. Returns the job id. The job's summary
// records the decision as "policy" (CommandSandbox::Policy::toMap):
// requested, authorized and effective network, reads, writes, processes
// and limitations.
// What a command must not read, besides the person's home folder (which
// CommandSandbox::confinement adds): `extra` (Spec::hidden), Archivist's
// profile, cache and profiles folders, the database's own folder (with its
// -wal and -shm files) and every registered Library, the work folder's own
// included (the work folder's rule overrides it).
[[nodiscard]] QStringList protectedFolders(CoreDatabase &database, const QStringList &extra);

QString start(CoreDatabase &database, const Spec &spec);

// The job as stored: {id, toolId, kind, label, argv, workingDirectory,
// status, exitCode, isolation, network, summary, log {artifact, bytes,
// sha256, path}, createdAt, startedAt, finishedAt, durationMs}. Empty
// when unknown.
[[nodiscard]] QVariantMap job(CoreDatabase &database, const QString &jobId);

// Waits up to timeoutMs for the job to finish (0: don't wait), checking
// `cancelled` a few times a second. Returns job().
QVariantMap wait(CoreDatabase &database, const QString &jobId, int timeoutMs, const std::function<bool()> &cancelled = {});

// Stops a running job (its whole process group where the OS allows).
// False when it isn't running in this process.
bool cancel(const QString &jobId);

// Jobs of a chat or a task, newest first.
[[nodiscard]] QVariantList jobs(CoreDatabase &database, const QString &chatId, const QString &taskId, int limit = 20);

// Part of a job's log: lines [startLine, startLine + lineCount) (1-based),
// or the lines matching `pattern` (plain text, any case) with `context`
// lines around each. Never more than maxChars; says when it stopped early.
// -> {jobId, lines [{n, text}], totalLines, truncated, nextLine}
[[nodiscard]] QVariantMap output(CoreDatabase &database, const QString &jobId, int startLine, int lineCount, const QString &pattern, int context, int maxChars = 12000);

// Marks jobs left queued or running by an earlier process as interrupted.
// Called by job(), jobs() and start(); returns how many changed.
int recoverInterrupted(CoreDatabase &database);

// Called on the job's thread when a job ends, with job().
void addFinishedListener(std::function<void(const QVariantMap &job)> listener);

// Cancels every running job and waits up to timeoutMs for them to stop.
void shutdown(int timeoutMs = 5000);

// Jobs running in this process.
[[nodiscard]] int runningCount();
// Jobs held in memory (running, or finishing). A finished job lives only in
// its row and log, so this stays at most the running limit. For tests and
// diagnostics.
[[nodiscard]] int trackedCount();
}
