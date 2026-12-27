#pragma once

// The work behind each long operation (FORGE.md#operations). Forge starts
// one worker process per operation (`archivist-forge-cli worker <id>`), so
// a build or a promotion keeps going when the window closes, and the window
// never waits on a compiler. Workers record every stage in the operation's
// folder; any Forge process reads it there.

#include "forge_records.h"

#include <QProcess>

#include <functional>

namespace Forge
{
class Worker
{
public:
    Worker(Home home, QString operationId);
    // Runs the operation to its end and returns the process exit code.
    int run();

    // Pieces the jobs share ------------------------------------------------
    [[nodiscard]] const Home &home() const { return m_home; }
    Operation &operation() { return m_operation; }
    const Settings &settings() const { return m_settings; }
    void startStage(const QString &id, const QString &detail = {});
    void finishStage(const QString &id, const QString &state = QStringLiteral("done"), const QString &detail = {});
    void progress(const QString &id, int done, int total);
    void log(const QString &line);
    void save();
    [[nodiscard]] bool cancelled() const;

    struct Step
    {
        int exitCode = -1;
        bool cancelled = false;
        bool timedOut = false;
        QByteArray tail;   // the last lines of output
        QByteArray output; // all of it, up to 32 MB (for tools that print a JSON report)
        [[nodiscard]] bool ok() const { return exitCode == 0 && !cancelled && !timedOut; }
    };
    // Runs a program in its own process group (killed with its children on
    // cancel), streaming its output to the operation log. `onLine` sees
    // each line (for real progress such as Ninja's [n/m]).
    Step runStep(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &env,
                 int timeoutMs, const std::function<void(const QString &)> &onLine = {});

    // The environment for build tools: scrubbed, plus the values the
    // settings pass through (Qt prefix, toolchain file).
    [[nodiscard]] QProcessEnvironment buildEnvironment() const;

    Error fail(const Error &error);

private:
    int runBuild();
    int runVerify();
    int runPromote();
    int runRollback();
    int runImport();
    int runCleanup();
    int finish();

    Home m_home;
    Operations m_operations;
    Operation m_operation;
    Settings m_settings;
};

// Starts `archivist-forge-cli worker <id>` detached. Workers are never
// started any other way.
bool startWorker(const QString &operationId, const Home &home, QString *error = nullptr);
// The worker program (beside the running Forge executable).
[[nodiscard]] QString workerProgram();

// Reads Ninja's "[n/m]" progress from a line; false when it has none.
bool ninjaProgress(const QString &line, int *done, int *total);
// The build slot a source builds in (so incremental builds of one line of
// work reuse their build folder and never mix with another's).
[[nodiscard]] QString slotFor(const QJsonObject &source);
} // namespace Forge
