#include "forge_jobs.h"

#include "forge_install.h"
#include "forge_service.h"
#include "forge_sources.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSysInfo>
#include <QThread>

#include <memory>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace Forge
{
namespace
{
// The last complete JSON object a tool printed (smoke.mjs and the Lab
// print one report, possibly after log lines).
QJsonObject lastJsonObject(const QByteArray &output)
{
    for (qsizetype at = output.lastIndexOf('{'); at >= 0; at = at > 0 ? output.lastIndexOf('{', at - 1) : -1) {
        if (at > 0 && output.at(at - 1) != '\n') {
            continue;
        }
        QJsonParseError error;
        QJsonDocument document = QJsonDocument::fromJson(output.mid(at), &error);
        if (error.error == QJsonParseError::GarbageAtEnd) {
            document = QJsonDocument::fromJson(output.mid(at, error.offset), &error);
        }
        if (error.error == QJsonParseError::NoError && document.isObject()) {
            return document.object();
        }
    }
    return {};
}
QString npmProgram()
{
#ifdef Q_OS_WIN
    return QStringLiteral("npm.cmd");
#else
    return QStringLiteral("npm");
#endif
}

QString fileSha(const QString &path)
{
    const Result<QString> hash = hashFile(path);
    return hash.ok() ? *hash.value : QString();
}

QJsonObject platformDescription()
{
    QString display = qEnvironmentVariable("QT_QPA_PLATFORM");
#if defined(Q_OS_LINUX)
    if (display.isEmpty()) {
        display = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") ? QStringLiteral("wayland")
                : !qEnvironmentVariableIsEmpty("DISPLAY")         ? QStringLiteral("xcb")
                                                                  : QStringLiteral("offscreen");
    }
#elif defined(Q_OS_MACOS)
    if (display.isEmpty()) {
        display = QStringLiteral("cocoa");
    }
#else
    if (display.isEmpty()) {
        display = QStringLiteral("windows");
    }
#endif
    return {{QStringLiteral("os"), QSysInfo::productType()},
            {QStringLiteral("osVersion"), QSysInfo::productVersion()},
            {QStringLiteral("kernel"), QSysInfo::kernelVersion()},
            {QStringLiteral("arch"), QSysInfo::currentCpuArchitecture()},
            {QStringLiteral("cores"), QThread::idealThreadCount()},
            {QStringLiteral("host"), QString::fromLatin1(QCryptographicHash::hash(QSysInfo::machineHostName().toUtf8(), QCryptographicHash::Sha256).toHex().left(12))},
            {QStringLiteral("display"), display}};
}

// CMake cache value from a build folder.
QString cacheValue(const QString &buildDirectory, const QString &name)
{
    QFile cache(QDir(buildDirectory).filePath(QStringLiteral("CMakeCache.txt")));
    if (!cache.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QRegularExpression pattern(QStringLiteral("^%1:[A-Z]+=(.*)$").arg(QRegularExpression::escape(name)));
    while (!cache.atEnd()) {
        const QString line = QString::fromUtf8(cache.readLine()).trimmed();
        const QRegularExpressionMatch match = pattern.match(line);
        if (match.hasMatch()) {
            return match.captured(1);
        }
    }
    return {};
}

QString versionFromConfig(const QString &configDirectory, const QString &file)
{
    QFile version(QDir(configDirectory).filePath(file));
    if (!version.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("PACKAGE_VERSION \"([^\"]+)\"")).match(QString::fromUtf8(version.readAll()));
    return m.hasMatch() ? m.captured(1) : QString();
}

QString firstLine(const QString &program, const QStringList &args)
{
    QProcess p;
    p.start(program, args);
    if (!p.waitForStarted(5000) || !p.waitForFinished(15000)) {
        p.kill();
        return {};
    }
    return QString::fromUtf8(p.readAllStandardOutput()).section(QLatin1Char('\n'), 0, 0).trimmed();
}

qint64 stageMs(const Stage &stage)
{
    const QDateTime a = parseIso(stage.startedAt);
    const QDateTime b = parseIso(stage.endedAt);
    return a.isValid() && b.isValid() ? a.msecsTo(b) : -1;
}
} // namespace

bool ninjaProgress(const QString &line, int *done, int *total)
{
    static const QRegularExpression pattern(QStringLiteral("^\\[(\\d+)/(\\d+)\\]"));
    const QRegularExpressionMatch match = pattern.match(line);
    if (!match.hasMatch()) {
        return false;
    }
    *done = match.captured(1).toInt();
    *total = match.captured(2).toInt();
    return *total > 0;
}

QString slotFor(const QJsonObject &source)
{
    const QString kind = source.value(QStringLiteral("kind")).toString();
    const QString ref = source.value(QStringLiteral("ref")).toString();
    if (kind == QLatin1String("main")) {
        return QStringLiteral("slot-main");
    }
    if (kind == QLatin1String("pr")) {
        return QStringLiteral("slot-pr-%1").arg(ref.toInt());
    }
    if (kind == QLatin1String("branch") || kind == QLatin1String("remote") || kind == QLatin1String("worktree")) {
        return QStringLiteral("slot-%1-%2").arg(kind.left(2), QString::fromLatin1(QCryptographicHash::hash(ref.toUtf8(), QCryptographicHash::Sha1).toHex().left(10)));
    }
    return QStringLiteral("slot-adhoc");
}

QString workerProgram()
{
    const QString dir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QString name = QStringLiteral("archivist-forge-cli.exe");
#else
    const QString name = QStringLiteral("archivist-forge-cli");
#endif
    // In the macOS bundle the CLI sits beside the GUI in Contents/MacOS.
    return QDir(dir).filePath(name);
}

bool startWorker(const QString &operationId, const Home &home, QString *error)
{
    QProcess process;
    process.setProgram(workerProgram());
    process.setArguments({QStringLiteral("worker"), operationId});
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("ARCHIVIST_FORGE_HOME"), home.root());
    process.setProcessEnvironment(env);
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(Operations(home).folder(operationId) + QStringLiteral("/worker-stderr.txt"));
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
    });
#else
    // Its own session, so closing Forge's window or terminal doesn't end it.
    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        if (error) {
            *error = QStringLiteral("Couldn't start Forge's worker (%1): %2").arg(workerProgram(), process.errorString());
        }
        return false;
    }
    return true;
}

Worker::Worker(Home home, QString operationId) : m_home(home), m_operations(home)
{
    const Result<Operation> op = m_operations.load(operationId);
    if (op.ok()) {
        m_operation = *op.value;
    }
    const Result<Settings> settings = loadSettings(home);
    if (settings.ok()) {
        m_settings = *settings.value;
    }
}

void Worker::save()
{
    m_operations.save(m_operation);
}

void Worker::log(const QString &line)
{
    appendLine(m_operations.logFile(m_operation.id), line.toUtf8());
}

bool Worker::cancelled() const
{
    return m_operations.cancelRequested(m_operation.id);
}

void Worker::startStage(const QString &id, const QString &detail)
{
    if (Stage *s = m_operation.stage(id)) {
        s->state = QStringLiteral("running");
        s->startedAt = nowIso();
        s->detail = detail;
    }
    log(QStringLiteral("==> %1%2").arg(id, detail.isEmpty() ? QString() : QStringLiteral(" · ") + detail));
    save();
}

void Worker::finishStage(const QString &id, const QString &state, const QString &detail)
{
    if (Stage *s = m_operation.stage(id)) {
        s->state = state;
        s->endedAt = nowIso();
        if (!detail.isEmpty()) {
            s->detail = detail;
        }
    }
    save();
}

void Worker::progress(const QString &id, int done, int total)
{
    if (Stage *s = m_operation.stage(id)) {
        s->done = done;
        s->total = total;
    }
}

Error Worker::fail(const Error &error)
{
    m_operation.error = error;
    for (Stage &s : m_operation.stages) {
        if (s.state == QLatin1String("running")) {
            s.state = error.category == Errors::cancelled ? QStringLiteral("cancelled") : QStringLiteral("failed");
            s.endedAt = nowIso();
        }
    }
    m_operation.state = error.category == Errors::cancelled ? opCancelled : opFailed;
    log(QStringLiteral("!! %1: %2%3").arg(error.category, error.message, error.hint.isEmpty() ? QString() : QStringLiteral(" (") + error.hint + QLatin1Char(')')));
    return error;
}

QProcessEnvironment Worker::buildEnvironment() const
{
    QProcessEnvironment env = Processes::scrubbed(QProcessEnvironment::systemEnvironment());
    for (auto it = m_settings.buildEnvironment.begin(); it != m_settings.buildEnvironment.end(); ++it) {
        // Only build configuration passes through, never credentials.
        if (!Processes::credentialVariable(it.key())) {
            env.insert(it.key(), it.value().toString());
        }
    }
    env.insert(QStringLiteral("CMAKE_BUILD_PARALLEL_LEVEL"), QString::number(m_settings.effectiveParallelism()));
    env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    env.insert(QStringLiteral("npm_config_fund"), QStringLiteral("false"));
    env.insert(QStringLiteral("npm_config_audit"), QStringLiteral("false"));
    return env;
}

Worker::Step Worker::runStep(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &env,
                             int timeoutMs, const std::function<void(const QString &)> &onLine)
{
    Step step;
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    process.setWorkingDirectory(workingDirectory);
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) { args->flags |= CREATE_NO_WINDOW; });
#else
    // Its own process group, so a cancel ends the compilers it started too.
    process.setChildProcessModifier([]() { ::setpgid(0, 0); });
#endif
    log(QStringLiteral("$ %1 %2").arg(QFileInfo(program).fileName(), arguments.join(QLatin1Char(' '))));
    process.start();
    if (!process.waitForStarted(20000)) {
        log(QStringLiteral("could not start %1: %2").arg(program, process.errorString()));
        step.tail = process.errorString().toUtf8();
        return step;
    }
    QElapsedTimer timer;
    timer.start();
    QByteArray pending;
    QByteArray recent;
    qint64 lastSave = 0;
    auto consume = [&](const QByteArray &chunk) {
        appendLine(m_operations.logFile(m_operation.id), chunk.endsWith('\n') ? chunk.chopped(1) : chunk);
        recent.append(chunk);
        if (step.output.size() < 32 * 1024 * 1024) {
            step.output.append(chunk);
        }
        if (recent.size() > 16384) {
            recent = recent.right(12000);
        }
        if (onLine) {
            pending.append(chunk);
            int newline;
            while ((newline = pending.indexOf('\n')) >= 0) {
                onLine(QString::fromUtf8(pending.left(newline)).trimmed());
                pending.remove(0, newline + 1);
            }
        }
    };
    while (!process.waitForFinished(300)) {
        const QByteArray chunk = process.readAll();
        if (!chunk.isEmpty()) {
            consume(chunk);
        }
        if (timer.elapsed() - lastSave > 1000) {
            lastSave = timer.elapsed();
            save();
        }
        if (cancelled() || timer.elapsed() > timeoutMs) {
            step.cancelled = cancelled();
            step.timedOut = !step.cancelled;
            log(step.cancelled ? QStringLiteral("cancel requested: stopping %1 and its children").arg(QFileInfo(program).fileName())
                               : QStringLiteral("timed out after %1 s").arg(timeoutMs / 1000));
            Processes::killTree(process.processId());
            process.kill();
            process.waitForFinished(5000);
            break;
        }
    }
    const QByteArray rest = process.readAll();
    if (!rest.isEmpty()) {
        consume(rest);
    }
    step.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    step.tail = recent.right(4000);
    return step;
}

int Worker::run()
{
    if (m_operation.id.isEmpty()) {
        return 2;
    }
    if (m_operation.state != opQueued) {
        return 3; // already taken by another worker
    }
    Processes::lowerPriority();
    m_operation.state = opRunning;
    m_operation.startedAt = nowIso();
    m_operation.workerPid = QCoreApplication::applicationPid();
    save();
    const QString kind = m_operation.kind;
    if (kind == QLatin1String("build")) {
        return runBuild();
    }
    if (kind == QLatin1String("verify")) {
        return runVerify();
    }
    if (kind == QLatin1String("promote")) {
        return runPromote();
    }
    if (kind == QLatin1String("rollback") || kind == QLatin1String("recover")) {
        return runRollback();
    }
    if (kind == QLatin1String("import")) {
        return runImport();
    }
    if (kind == QLatin1String("cleanup")) {
        return runCleanup();
    }
    fail({Errors::invalidArgument, QStringLiteral("Unknown operation kind %1.").arg(kind)});
    return finish();
}

int Worker::finish()
{
    if (m_operation.state == opRunning) {
        m_operation.state = opSucceeded;
    }
    m_operation.endedAt = nowIso();
    save();
    return m_operation.state == opSucceeded ? 0 : 1;
}

// ---- Build ------------------------------------------------------------------

int Worker::runBuild()
{
    const Source source = Source::fromJson(m_operation.request.value(QStringLiteral("source")).toObject());
    const QString channel = m_operation.request.value(QStringLiteral("channel")).toString();
    const QString sha = source.buildSha();
    const Git git(m_settings.repository, m_settings.remote);
    const QProcessEnvironment env = buildEnvironment();
    QJsonObject durations;

    // Build capacity: a few builds at once at most, so the Stable app the
    // person is using stays responsive.
    std::unique_ptr<QLockFile> capacity;
    {
        bool waiting = false;
        while (!capacity) {
            for (int k = 0; k < m_settings.concurrentBuilds && !capacity; ++k) {
                auto lock = std::make_unique<QLockFile>(QDir(m_home.locksDir()).filePath(QStringLiteral("build-%1.lock").arg(k)));
                lock->setStaleLockTime(0);
                if (lock->tryLock(0)) {
                    capacity = std::move(lock);
                }
            }
            if (capacity) {
                break;
            }
            if (!waiting) {
                waiting = true;
                m_operation.summary = QStringLiteral("Waiting for another build to finish");
                save();
            }
            if (cancelled()) {
                fail({Errors::cancelled, QStringLiteral("Cancelled while waiting.")});
                return finish();
            }
            QThread::msleep(1000);
        }
    }

    // Prepare the source: a Forge-owned worktree per line of work, detached
    // at the exact commit. Never the person's own checkout or worktrees.
    startStage(QStringLiteral("prepare"), source.label);
    const Result<QString> repository = git.checkRepository();
    if (!repository.ok()) {
        fail(repository.error);
        return finish();
    }
    const QString slot = slotFor(source.toJson());
    const QString slotDir = QDir(m_home.workDir()).filePath(slot);
    QLockFile slotLock(slotDir + QStringLiteral(".lock"));
    slotLock.setStaleLockTime(0);
    if (!slotLock.tryLock(0)) {
        fail({Errors::conflict, QStringLiteral("Another build is using the %1 build folder.").arg(slot), QStringLiteral("Wait for it, or cancel it.")});
        return finish();
    }
    if (!QFileInfo::exists(QDir(slotDir).filePath(QStringLiteral(".git")))) {
        if (QFileInfo::exists(slotDir)) {
            removeManaged(m_home, m_home.workDir(), slotDir);
        }
        git.run({QStringLiteral("worktree"), QStringLiteral("prune")}, 30000);
        const Git::Run added = git.run({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("--detach"), QStringLiteral("--force"), slotDir, sha}, 600000);
        if (!added.ok()) {
            fail(Git::classify(added, QStringLiteral("Creating the build worktree")));
            return finish();
        }
    } else {
        const Git::Run checkout = git.run({QStringLiteral("checkout"), QStringLiteral("--detach"), QStringLiteral("--force"), sha}, 300000, slotDir);
        if (!checkout.ok()) {
            fail(Git::classify(checkout, QStringLiteral("Checking out %1").arg(sha.left(10))));
            return finish();
        }
        // Untracked leftovers from another revision (ignored build output and
        // node_modules stay, for incremental builds).
        git.run({QStringLiteral("clean"), QStringLiteral("-ffd")}, 120000, slotDir);
    }
    const Git::Run head = git.run({QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, 10000, slotDir);
    if (QString::fromUtf8(head.out).trimmed() != sha) {
        fail({Errors::sourceError, QStringLiteral("The build worktree isn't at %1 after checkout.").arg(sha.left(10))});
        return finish();
    }
    const QString configScript = QDir(slotDir).filePath(QStringLiteral("scripts/native-config.mjs"));
    QFile config(configScript);
    QFile cmakeLists(QDir(slotDir).filePath(QStringLiteral("frontend/CMakeLists.txt")));
    if (!config.open(QIODevice::ReadOnly) || !config.readAll().contains("package:") || !cmakeLists.open(QIODevice::ReadOnly)
        || !cmakeLists.readAll().contains("ARCHIVIST_INSTALLATION_GUARD")) {
        fail({Errors::sourceError, QStringLiteral("%1 predates Forge packaging: it has no installation guard, so its builds can't be isolated.").arg(sha.left(10)),
              QStringLiteral("Build a revision that includes Forge (the forge/ folder and the package configuration).")});
        return finish();
    }
    finishStage(QStringLiteral("prepare"), QStringLiteral("done"), QStringLiteral("%1 at %2").arg(slot, sha.left(10)));
    if (cancelled()) {
        fail({Errors::cancelled, QStringLiteral("Cancelled.")});
        return finish();
    }

    // Dependencies: npm ci only when package-lock.json changed.
    startStage(QStringLiteral("dependencies"));
    const QString lockHash = fileSha(QDir(slotDir).filePath(QStringLiteral("package-lock.json")));
    const QString marker = QDir(slotDir).filePath(QStringLiteral("node_modules/.forge-lock-sha256"));
    QFile markerFile(marker);
    const bool current = markerFile.open(QIODevice::ReadOnly) && QString::fromLatin1(markerFile.readAll()).trimmed() == lockHash;
    if (current) {
        finishStage(QStringLiteral("dependencies"), QStringLiteral("skipped"), QStringLiteral("unchanged since the last build here"));
    } else {
        const Step npm = runStep(npmProgram(), {QStringLiteral("ci"), QStringLiteral("--no-audit"), QStringLiteral("--no-fund")}, slotDir, env, 30 * 60000);
        if (!npm.ok()) {
            fail(npm.cancelled ? Error{Errors::cancelled, QStringLiteral("Cancelled.")}
                               : npm.output.contains("EBADENGINE")
                                   ? Error{Errors::unavailable, QStringLiteral("Forge's build environment has the wrong Node version for this source."),
                                           QStringLiteral("Run `archivist-forge-cli init` again from a shell where `node --version` matches package.json's engines, or set buildEnvironment.PATH in Settings.")}
                                   : Error{Errors::unavailable, QStringLiteral("Installing JavaScript dependencies failed."),
                                           QStringLiteral("npm needs the network the first time; see the log.")});
            return finish();
        }
        writeText(marker, lockHash.toLatin1());
        finishStage(QStringLiteral("dependencies"));
    }

    const QString node = QStringLiteral("node");
    startStage(QStringLiteral("editor"));
    const Step ide = runStep(node, {QStringLiteral("scripts/build-ide.mjs")}, slotDir, env, 30 * 60000);
    if (!ide.ok()) {
        fail(ide.cancelled ? Error{Errors::cancelled, QStringLiteral("Cancelled.")}
                           : Error{Errors::buildFailed, QStringLiteral("Building the editor assets failed."), QString::fromUtf8(ide.tail.right(300))});
        return finish();
    }
    finishStage(QStringLiteral("editor"), QStringLiteral("done"),
                QString::fromUtf8(ide.tail).contains(QStringLiteral("reus")) ? QStringLiteral("reused the cached bundle") : QString());

    startStage(QStringLiteral("configure"));
    const Step configure = runStep(node, {configScript, QStringLiteral("configure"), QStringLiteral("package"), QStringLiteral("--if-needed")}, slotDir, env,
                                   20 * 60000);
    if (!configure.ok()) {
        fail(configure.cancelled ? Error{Errors::cancelled, QStringLiteral("Cancelled.")}
                                 : Error{Errors::unavailable, QStringLiteral("CMake couldn't configure the build."),
                                         QStringLiteral("Usually a missing toolchain or Qt kit: set the Qt prefix in Settings, or run npm run doctor in the checkout.")});
        return finish();
    }
    finishStage(QStringLiteral("configure"), QStringLiteral("done"),
                QString::fromUtf8(configure.tail).contains(QStringLiteral("compatible")) ? QStringLiteral("kept the existing configuration") : QString());

    startStage(QStringLiteral("compile"));
    int compiled = 0;
    QStringList errors;
    const Step compile = runStep(node, {configScript, QStringLiteral("build"), QStringLiteral("package"), QStringLiteral("archivist-qt")}, slotDir, env,
                                 3 * 3600000, [&](const QString &line) {
                                     int done = 0;
                                     int total = 0;
                                     if (ninjaProgress(line, &done, &total)) {
                                         progress(QStringLiteral("compile"), done, total);
                                         if (line.contains(QStringLiteral("Building"))) {
                                             compiled += 1;
                                         }
                                     } else if (line.contains(QStringLiteral("error:")) && errors.size() < 5) {
                                         errors.append(line.left(240));
                                     }
                                 });
    if (!compile.ok()) {
        fail(compile.cancelled ? Error{Errors::cancelled, QStringLiteral("Cancelled during compilation.")}
                               : Error{Errors::buildFailed, errors.isEmpty() ? QStringLiteral("Compilation failed.") : QStringLiteral("Compilation failed: %1").arg(errors.first()),
                                       QStringLiteral("The log has the full compiler output.")});
        m_operation.result.insert(QStringLiteral("errors"), QJsonArray::fromStringList(errors));
        return finish();
    }
    finishStage(QStringLiteral("compile"), QStringLiteral("done"),
                compiled == 0 ? QStringLiteral("nothing to compile") : QStringLiteral("%1 files compiled").arg(compiled));

    // Package: the install rules copy the app, its helpers and the Qt
    // runtime into a self-contained folder outside every build folder.
    startStage(QStringLiteral("package"));
    const QString buildDirectory = QDir(slotDir).filePath(QStringLiteral("build/frontend-package"));
    const QString staging = QDir(m_home.installsDir()).filePath(QStringLiteral(".staging-") + m_operation.id);
    removeManaged(m_home, m_home.installsDir(), staging);
    const qint64 needed = 2LL * 1024 * 1024 * 1024;
    if (freeBytes(m_home.installsDir()) < needed) {
        fail({Errors::storage, QStringLiteral("Less than 2 GB free for the package."), QStringLiteral("Clean up old builds in Storage.")});
        return finish();
    }
    const Step installStep = runStep(QStringLiteral("cmake"), {QStringLiteral("--install"), buildDirectory, QStringLiteral("--prefix"), QDir(staging).filePath(QStringLiteral("app"))},
                                     slotDir, env, 30 * 60000);
    if (!installStep.ok()) {
        removeManaged(m_home, m_home.installsDir(), staging);
        fail(installStep.cancelled ? Error{Errors::cancelled, QStringLiteral("Cancelled.")}
                                   : Error{Errors::buildFailed, QStringLiteral("Packaging failed."), QString::fromUtf8(installStep.tail.right(300))});
        return finish();
    }
#ifdef Q_OS_MACOS
    {
        // Ad-hoc signing for a local build: no Developer ID needed. WebEngine's
        // helper keeps its JIT entitlements; the app is signed last.
        const QString bundle = QDir(staging).filePath(QStringLiteral("app/archivist-qt.app"));
        const QString entitlements = QDir(slotDir).filePath(QStringLiteral("packaging/macos/Archivist.entitlements"));
        const Step sign = runStep(QStringLiteral("/bin/sh"),
                                  {QStringLiteral("-c"),
                                   QStringLiteral("set -e; find \"$1/Contents/Frameworks\" -name 'QtWebEngineProcess.app' -type d -prune -exec codesign --force --sign - --entitlements \"$2\" {} \\; ; "
                                                  "codesign --force --sign - --entitlements \"$2\" \"$1/Contents/MacOS/archivist-lab\" \"$1/Contents/MacOS/archivist-mcp\"; "
                                                  "codesign --force --sign - --entitlements \"$2\" \"$1\"; codesign --verify --deep --strict \"$1\""),
                                   QStringLiteral("sign"), bundle, entitlements},
                                  slotDir, env, 10 * 60000);
        if (!sign.ok()) {
            removeManaged(m_home, m_home.installsDir(), staging);
            fail({Errors::buildFailed, QStringLiteral("Signing the app (ad hoc) failed."), QString::fromUtf8(sign.tail.right(300))});
            return finish();
        }
    }
#endif
    // The verification kit: this revision's own smoke check and Lab fixtures,
    // so a later verification tests the build with the harness it was made
    // with, even when the checkout is gone.
    QString copyError;
    if (!copyTree(QDir(slotDir).filePath(QStringLiteral("scripts")), QDir(staging).filePath(QStringLiteral("kit/scripts")), &copyError)
        || !copyTree(QDir(slotDir).filePath(QStringLiteral("lab")), QDir(staging).filePath(QStringLiteral("kit/lab")), &copyError)) {
        removeManaged(m_home, m_home.installsDir(), staging);
        fail({Errors::storage, QStringLiteral("Copying the verification kit failed: %1").arg(copyError)});
        return finish();
    }
    QFile::copy(QDir(slotDir).filePath(QStringLiteral("package.json")), QDir(staging).filePath(QStringLiteral("kit/package.json")));
    finishStage(QStringLiteral("package"));

    // Manifest: what exactly was built, and with what.
    startStage(QStringLiteral("install"));
    QJsonObject sourceJson = source.toJson();
    sourceJson.insert(QStringLiteral("builtSha"), sha);
    sourceJson.insert(QStringLiteral("repository"), QJsonObject{{QStringLiteral("path"), *repository.value},
                                                                {QStringLiteral("remote"), m_settings.remote},
                                                                {QStringLiteral("remoteUrl"), QString::fromUtf8(git.run({QStringLiteral("remote"), QStringLiteral("get-url"), m_settings.remote}).out).trimmed()}});
    QFile migrations(QDir(slotDir).filePath(QStringLiteral("frontend/src/Core/Database/Migrations/migrations.json")));
    const int latestSchema = migrations.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(migrations.readAll()).object().value(QStringLiteral("latestVersion")).toInt() : 0;
    const QString qtDir = cacheValue(buildDirectory, QStringLiteral("Qt6_DIR"));
    for (const Stage &s : m_operation.stages) {
        if (stageMs(s) >= 0) {
            durations.insert(s.id, stageMs(s));
        }
    }
    QJsonObject manifest{
        {QStringLiteral("buildOperation"), m_operation.id},
        {QStringLiteral("createdAt"), nowIso()},
        {QStringLiteral("source"), sourceJson},
        {QStringLiteral("platform"), platformDescription()},
        {QStringLiteral("build"), QJsonObject{
             {QStringLiteral("configuration"), QStringLiteral("package")},
             {QStringLiteral("buildType"), cacheValue(buildDirectory, QStringLiteral("CMAKE_BUILD_TYPE"))},
             {QStringLiteral("compiler"), cacheValue(buildDirectory, QStringLiteral("CMAKE_CXX_COMPILER"))},
             {QStringLiteral("compilerLauncher"), cacheValue(buildDirectory, QStringLiteral("CMAKE_CXX_COMPILER_LAUNCHER"))},
             {QStringLiteral("qtVersion"), versionFromConfig(qtDir, QStringLiteral("Qt6ConfigVersionImpl.cmake")).isEmpty()
                                                ? versionFromConfig(qtDir, QStringLiteral("Qt6ConfigVersion.cmake"))
                                                : versionFromConfig(qtDir, QStringLiteral("Qt6ConfigVersionImpl.cmake"))},
             {QStringLiteral("qtDir"), qtDir},
             {QStringLiteral("cmake"), firstLine(QStringLiteral("cmake"), {QStringLiteral("--version")})},
             {QStringLiteral("node"), firstLine(QStringLiteral("node"), {QStringLiteral("--version")})},
             {QStringLiteral("options"), QJsonObject{{QStringLiteral("ARCHIVIST_USE_REPOSITORY_PATHS"), cacheValue(buildDirectory, QStringLiteral("ARCHIVIST_USE_REPOSITORY_PATHS"))},
                                                     {QStringLiteral("ARCHIVIST_INSTALLATION_GUARD"), cacheValue(buildDirectory, QStringLiteral("ARCHIVIST_INSTALLATION_GUARD"))},
                                                     {QStringLiteral("ARCHIVIST_DEPLOY_RUNTIME"), cacheValue(buildDirectory, QStringLiteral("ARCHIVIST_DEPLOY_RUNTIME"))},
                                                     {QStringLiteral("ARCHIVIST_DEV_TOOLS"), cacheValue(buildDirectory, QStringLiteral("ARCHIVIST_DEV_TOOLS"))}}},
             {QStringLiteral("parallelism"), m_settings.effectiveParallelism()},
             {QStringLiteral("slot"), slot},
             {QStringLiteral("filesCompiled"), compiled},
         }},
        {QStringLiteral("schema"), QJsonObject{{QStringLiteral("latest"), latestSchema}}},
        {QStringLiteral("durationsMs"), durations},
        {QStringLiteral("kit"), QJsonObject{{QStringLiteral("scripts"), QStringLiteral("kit/scripts")}, {QStringLiteral("lab"), QStringLiteral("kit/lab")}}},
    };
    InstallRequest request;
    request.stagingDirectory = staging;
    request.channel = channel;
    request.label = m_operation.request.value(QStringLiteral("label")).toString(source.label);
    request.buildOperation = m_operation.id;
    request.manifest = manifest;
    const Result<Installation> installed = install(m_home, request, m_settings);
    if (!installed.ok()) {
        removeManaged(m_home, m_home.installsDir(), staging);
        fail(installed.error);
        return finish();
    }
    m_operation.installation = installed.value->id;
    m_operation.result = QJsonObject{{QStringLiteral("installation"), installed.value->id},
                                     {QStringLiteral("artifactSha256"), installed.value->artifactSha256},
                                     {QStringLiteral("artifactBytes"), installed.value->artifactBytes},
                                     {QStringLiteral("durationsMs"), durations},
                                     {QStringLiteral("filesCompiled"), compiled}};
    m_operation.summary = QStringLiteral("Built %1 (%2)").arg(request.label, sha.left(7));
    finishStage(QStringLiteral("install"), QStringLiteral("done"), installed.value->id);
    m_operation.state = opSucceeded;
    finish();

    // Verification follows automatically when asked, as its own operation.
    if (m_operation.request.value(QStringLiteral("verify")).toBool(true)) {
        Operations operations(m_home);
        const QList<Stage> stages = {{QStringLiteral("integrity"), QStringLiteral("Checking the artifact")},
                                     {QStringLiteral("identity"), QStringLiteral("Checking its profile isolation")},
                                     {QStringLiteral("smoke"), QStringLiteral("Desktop smoke check")},
                                     {QStringLiteral("lab"), QStringLiteral("Intelligence fixture")},
                                     {QStringLiteral("record"), QStringLiteral("Recording evidence")}};
        const Result<Operation> verify = operations.create(QStringLiteral("verify"), m_operation.actor,
                                                           {{QStringLiteral("installation"), installed.value->id}}, stages);
        if (verify.ok()) {
            Operation op = *verify.value;
            op.installation = installed.value->id;
            op.summary = QStringLiteral("Verify %1").arg(request.label);
            operations.save(op);
            Worker next(m_home, op.id);
            capacity.reset();
            next.run();
        }
    }
    return 0;
}

// ---- Verify -----------------------------------------------------------------

int Worker::runVerify()
{
    Registry registry(m_home);
    const QString id = m_operation.request.value(QStringLiteral("installation")).toString();
    Result<Installation> found = registry.installation(id);
    if (!found.ok()) {
        fail(found.error);
        return finish();
    }
    Installation installation = *found.value;
    m_operation.installation = installation.id;
    installation.verificationStatus = QStringLiteral("running");
    installation.latestVerification = m_operation.id;
    registry.save(installation);
    const QString evidence = QDir(m_home.verificationDir()).filePath(m_operation.id);
    QDir().mkpath(evidence);
    QJsonObject result{{QStringLiteral("installation"), installation.id}, {QStringLiteral("artifactSha256"), installation.artifactSha256},
                       {QStringLiteral("platform"), platformDescription()}, {QStringLiteral("evidence"), evidence}};
    auto record = [&](bool passed, const QString &summary) {
        result.insert(QStringLiteral("passed"), passed);
        result.insert(QStringLiteral("completedAt"), nowIso());
        writeJson(QDir(evidence).filePath(QStringLiteral("result.json")), result);
        Result<Installation> latest = registry.installation(installation.id);
        if (latest.ok()) {
            latest.value->verificationStatus = passed ? QStringLiteral("passed") : QStringLiteral("failed");
            latest.value->latestVerification = m_operation.id;
            latest.value->verifiedArtifactSha256 = passed ? installation.artifactSha256 : QString();
            registry.save(*latest.value);
        }
        m_operation.result = result;
        m_operation.summary = summary;
    };

    startStage(QStringLiteral("integrity"));
    const QString damaged = checkIntegrity(m_home, installation);
    if (!damaged.isEmpty()) {
        fail({Errors::integrity, damaged});
        record(false, QStringLiteral("Artifact changed: not verified"));
        return finish();
    }
    const QString exe = installation.executablePath(m_home);
    const QString exeSha = fileSha(exe);
    result.insert(QStringLiteral("executable"), exe);
    result.insert(QStringLiteral("executableSha256"), exeSha);
    finishStage(QStringLiteral("integrity"), QStringLiteral("done"), installation.artifactSha256.left(12));

    // The app's own account of its profile, without and with a test profile.
    startStage(QStringLiteral("identity"));
    const QString scratch = QDir(evidence).filePath(QStringLiteral("profile"));
    QProcessEnvironment testProfile;
    testProfile.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), scratch);
    const Result<QJsonObject> own = installationInfo(installation, m_home);
    const Result<QJsonObject> isolated = installationInfo(installation, m_home, testProfile);
    if (!own.ok() || !isolated.ok()) {
        fail(own.ok() ? isolated.error : own.error);
        record(false, QStringLiteral("The app didn't describe its identity"));
        return finish();
    }
    const QJsonObject ownIdentity = own.value->value(QStringLiteral("identity")).toObject();
    result.insert(QStringLiteral("identity"), ownIdentity);
    writeJson(QDir(evidence).filePath(QStringLiteral("installation-info.json")), *own.value);
    const bool identityOk = ownIdentity.value(QStringLiteral("outcome")).toString() == QLatin1String("applied")
        && ownIdentity.value(QStringLiteral("installationId")).toString() == installation.id
        && (installation.channel == channelStable
            || QDir::cleanPath(ownIdentity.value(QStringLiteral("profileDirectory")).toString()) == QDir::cleanPath(installation.profilePath))
        && isolated.value->value(QStringLiteral("identity")).toObject().value(QStringLiteral("profileMode")).toString() == QLatin1String("test-profile");
    if (!identityOk) {
        fail({Errors::verificationFailed, QStringLiteral("The app resolves a profile other than its own.")});
        record(false, QStringLiteral("Profile isolation failed"));
        return finish();
    }
    result.insert(QStringLiteral("latestSchema"), own.value->value(QStringLiteral("latestSchema")).toInt());
    finishStage(QStringLiteral("identity"), QStringLiteral("done"), ownIdentity.value(QStringLiteral("profileMode")).toString());

    // The repository's desktop smoke check, from this build's own kit,
    // against this exact executable.
    startStage(QStringLiteral("smoke"));
    const QString kit = QDir(installation.root(m_home)).filePath(QStringLiteral("kit"));
    QProcessEnvironment env = Processes::scrubbed(QProcessEnvironment::systemEnvironment());
#if defined(Q_OS_LINUX)
    if (qEnvironmentVariableIsEmpty("DISPLAY") && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    }
#endif
    QElapsedTimer smokeTimer;
    smokeTimer.start();
    const Step smoke = runStep(QStringLiteral("node"), {QDir(kit).filePath(QStringLiteral("scripts/smoke.mjs")), QStringLiteral("--app"), exe,
                                                        QStringLiteral("--root"), kit, QStringLiteral("--json")},
                               kit, env, 10 * 60000);
    const qint64 smokeMs = smokeTimer.elapsed();
    // --json prints one document at the end of the output.
    const QJsonObject smokeJson = lastJsonObject(smoke.output);
    writeJson(QDir(evidence).filePath(QStringLiteral("smoke.json")), smokeJson);
    QJsonObject smokeSummary{{QStringLiteral("ok"), smoke.ok() && smokeJson.value(QStringLiteral("ok")).toBool()}, {QStringLiteral("durationMs"), smokeMs}};
    const QJsonArray runs = smokeJson.value(QStringLiteral("results")).toArray();
    if (!runs.isEmpty()) {
        QJsonArray checks;
        for (const QJsonValue &c : runs.first().toObject().value(QStringLiteral("checks")).toArray()) {
            const QJsonObject check = c.toObject();
            checks.append(QJsonObject{{QStringLiteral("name"), check.value(QStringLiteral("name"))}, {QStringLiteral("ok"), check.value(QStringLiteral("ok"))},
                                      {QStringLiteral("detail"), check.value(QStringLiteral("detail"))}});
            const QRegularExpressionMatch ready = QRegularExpression(QStringLiteral("after (\\d+) ms")).match(check.value(QStringLiteral("detail")).toString());
            if (check.value(QStringLiteral("name")).toString() == QLatin1String("Window ready") && ready.hasMatch()) {
                smokeSummary.insert(QStringLiteral("windowReadyMs"), ready.captured(1).toInt());
            }
        }
        smokeSummary.insert(QStringLiteral("checks"), checks);
    }
    // Attribution: the smoke check must have run this installation's
    // executable, and the artifact must be unchanged afterwards.
    const bool attributed = QDir::cleanPath(smokeJson.value(QStringLiteral("app")).toString()) == QDir::cleanPath(exe) && fileSha(exe) == exeSha;
    smokeSummary.insert(QStringLiteral("attributed"), attributed);
    result.insert(QStringLiteral("smoke"), smokeSummary);
    if (smoke.cancelled) {
        fail({Errors::cancelled, QStringLiteral("Cancelled during the smoke check.")});
        record(false, QStringLiteral("Verification cancelled"));
        return finish();
    }
    if (!smokeSummary.value(QStringLiteral("ok")).toBool() || !attributed) {
        finishStage(QStringLiteral("smoke"), QStringLiteral("failed"), attributed ? QStringLiteral("a check failed") : QStringLiteral("ran a different executable"));
        fail({Errors::verificationFailed, attributed ? QStringLiteral("The desktop smoke check failed.") : QStringLiteral("The smoke check didn't run this build's executable."),
              QStringLiteral("Open the evidence for the failing check.")});
        record(false, QStringLiteral("Smoke check failed"));
        return finish();
    }
    finishStage(QStringLiteral("smoke"), QStringLiteral("done"),
                smokeSummary.contains(QStringLiteral("windowReadyMs")) ? QStringLiteral("window ready in %1 ms").arg(smokeSummary.value(QStringLiteral("windowReadyMs")).toInt())
                                                                      : QString());

    // A deterministic Intelligence Lab experiment (scripted models, no key)
    // run by this build's own Lab runner.
    startStage(QStringLiteral("lab"));
    const QString labRunner = QDir(QFileInfo(exe).absolutePath()).filePath(
#ifdef Q_OS_WIN
        QStringLiteral("archivist-lab.exe")
#else
        QStringLiteral("archivist-lab")
#endif
    );
    const QString experiment = QDir(kit).filePath(QStringLiteral("lab/experiments/evidence-retrieval.yaml"));
    if (!m_operation.request.value(QStringLiteral("lab")).toBool(true) || !QFileInfo(labRunner).isExecutable() || !QFileInfo::exists(experiment)) {
        finishStage(QStringLiteral("lab"), QStringLiteral("skipped"),
                    QFileInfo(labRunner).isExecutable() ? QStringLiteral("not requested") : QStringLiteral("this build has no Lab runner"));
        result.insert(QStringLiteral("lab"), QJsonObject{{QStringLiteral("skipped"), true}});
    } else {
        const QString labProfile = QDir(evidence).filePath(QStringLiteral("lab-profile"));
        QProcessEnvironment labEnv = env;
        labEnv.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), labProfile);
        labEnv.insert(QStringLiteral("ARCHIVIST_LAB_DIR"), QDir(labProfile).filePath(QStringLiteral("lab")));
        labEnv.insert(QStringLiteral("ARCHIVIST_LAB_DATASETS"), QDir(kit).filePath(QStringLiteral("lab/datasets")));
        QElapsedTimer labTimer;
        labTimer.start();
        const Step lab = runStep(labRunner, {QStringLiteral("run"), experiment, QStringLiteral("--json"), QStringLiteral("--started-by"), QStringLiteral("forge")},
                                 kit, labEnv, 15 * 60000);
        const QJsonObject labJson = lastJsonObject(lab.output);
        writeJson(QDir(evidence).filePath(QStringLiteral("lab.json")), labJson);
        // archivist-lab run --json: {ok, result: {run, results: {runId,
        // status, mockOnly, variants[{id, role, metrics}], comparisons[{candidateId, verdict}]}}}
        const QJsonObject labRun = labJson.value(QStringLiteral("result")).toObject().value(QStringLiteral("run")).toObject();
        const QJsonObject labResults = labJson.value(QStringLiteral("result")).toObject().value(QStringLiteral("results")).toObject();
        QJsonObject verdicts;
        for (const QJsonValue &c : labResults.value(QStringLiteral("comparisons")).toArray()) {
            verdicts.insert(c.toObject().value(QStringLiteral("candidateId")).toString(), c.toObject().value(QStringLiteral("verdict")));
        }
        QJsonObject baselineMetrics;
        for (const QJsonValue &v : labResults.value(QStringLiteral("variants")).toArray()) {
            const QJsonObject variant = v.toObject();
            if (variant.value(QStringLiteral("id")).toString() == labResults.value(QStringLiteral("baselineId")).toString()) {
                const QJsonObject metrics = variant.value(QStringLiteral("metrics")).toObject();
                for (auto it = metrics.begin(); it != metrics.end(); ++it) {
                    baselineMetrics.insert(it.key(), it.value().toObject().value(QStringLiteral("mean")));
                }
            }
        }
        // Deterministic means scripted models only, no spending.
        const bool deterministic = labResults.value(QStringLiteral("mockOnly")).toBool()
            && !labRun.value(QStringLiteral("authorization")).toObject().value(QStringLiteral("paid")).toBool(true);
        const bool completed = labResults.value(QStringLiteral("status")).toString() == QLatin1String("completed");
        QJsonObject labSummary{{QStringLiteral("ok"), lab.ok() && labJson.value(QStringLiteral("ok")).toBool() && completed && deterministic},
                               {QStringLiteral("durationMs"), labTimer.elapsed()},
                               {QStringLiteral("experiment"), QStringLiteral("evidence-retrieval")},
                               {QStringLiteral("runId"), labResults.value(QStringLiteral("runId")).toString()},
                               {QStringLiteral("status"), labResults.value(QStringLiteral("status")).toString()},
                               {QStringLiteral("deterministic"), deterministic},
                               {QStringLiteral("trials"), labResults.value(QStringLiteral("trialsCompleted"))},
                               {QStringLiteral("primaryMetric"), labResults.value(QStringLiteral("primaryMetric"))},
                               {QStringLiteral("verdicts"), verdicts},
                               {QStringLiteral("metrics"), baselineMetrics}};
        result.insert(QStringLiteral("lab"), labSummary);
        if (lab.cancelled) {
            fail({Errors::cancelled, QStringLiteral("Cancelled during the Lab fixture.")});
            record(false, QStringLiteral("Verification cancelled"));
            return finish();
        }
        if (!labSummary.value(QStringLiteral("ok")).toBool()) {
            finishStage(QStringLiteral("lab"), QStringLiteral("failed"));
            fail({Errors::verificationFailed, QStringLiteral("The Intelligence Lab fixture failed."), QStringLiteral("See lab.json in the evidence.")});
            record(false, QStringLiteral("Lab fixture failed"));
            return finish();
        }
        finishStage(QStringLiteral("lab"), QStringLiteral("done"),
                    QStringLiteral("%1 trials, scripted models, no spending").arg(labSummary.value(QStringLiteral("trials")).toInt()));
    }

    startStage(QStringLiteral("record"));
    // The artifact must be the one hashed at the start.
    const Result<TreeHash> after = hashTree(QDir(installation.root(m_home)).filePath(QStringLiteral("app")));
    if (!after.ok() || after.value->sha256 != installation.artifactSha256) {
        fail({Errors::integrity, QStringLiteral("The artifact changed while it was being verified.")});
        record(false, QStringLiteral("Artifact changed during verification"));
        return finish();
    }
    record(true, QStringLiteral("Verified %1").arg(installation.label));
    finishStage(QStringLiteral("record"));
    return finish();
}

int Worker::runCleanup()
{
    // Removal of planned items runs in the worker so it can't be cut short
    // by closing the window; the plan itself is computed and validated by
    // Service::cleanupPlan (forge_service.cpp).
    QLockFile lock(QDir(m_home.locksDir()).filePath(QStringLiteral("stable.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(2000)) {
        fail({Errors::conflict, QStringLiteral("Stable is busy. Retry cleanup later.")});
        return finish();
    }
    Service service(m_home, m_operation.actor);
    const auto paths = service.stableProfilePaths();
    if (!paths.ok()) {
        fail(paths.error);
        return finish();
    }
    QStringList removed;
    QStringList refused;
    qint64 reclaimed = 0;
    startStage(QStringLiteral("remove"));
    for (const QJsonValue &v : m_operation.request.value(QStringLiteral("items")).toArray()) {
        const QJsonObject item = v.toObject();
        const QString area = m_home.path(item.value(QStringLiteral("area")).toString());
        const QString path = item.value(QStringLiteral("path")).toString();
        const qint64 bytes = item.value(QStringLiteral("bytes")).toInteger();
        QString error;
        // Re-checked here, at removal time: Stable, its rollback history,
        // pinned and running installations are never removed.
        const QString owner = item.value(QStringLiteral("installation")).toString();
        if (Service::touchesStable(item, *paths.value) || (owner.isEmpty() && m_operation.actor.agent())) {
            refused.append(QStringLiteral("Protected or unowned item: %1").arg(path));
            continue;
        }
        if (!owner.isEmpty()) {
            // The same rule as the plan, checked again now: Stable, the
            // installations kept for rolling back, pinned, running or busy
            // ones are never removed.
            const Result<Installation> found = Registry(m_home).installation(owner);
            const QString profile = item.value(QStringLiteral("profile")).toString();
            if (found.ok() && (path != found.value->root(m_home)
                               || (!profile.isEmpty() && (found.value->channel == channelStable || profile != found.value->profilePath)))) {
                refused.append(QStringLiteral("Installation paths changed since planning."));
                continue;
            }
            if (found.ok() && m_operation.actor.agent() && found.value->channel != channelExperimental) {
                refused.append(QStringLiteral("Only Experimental builds may be removed by agents."));
                continue;
            }
            const QString reason = found.ok() ? service.protectedReason(*found.value, m_operation.id) : QStringLiteral("it is no longer registered");
            if (!reason.isEmpty()) {
                refused.append(QStringLiteral("%1 was kept: %2.").arg(owner, reason));
                continue;
            }
        }
        if (item.value(QStringLiteral("kind")).toString() == QLatin1String("worktree")) {
            Git(m_settings.repository, m_settings.remote).run({QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--force"), path}, 120000);
        }
        if (removeManaged(m_home, area, path, &error)) {
            removed.append(path);
            reclaimed += bytes;
            const QString installation = item.value(QStringLiteral("installation")).toString();
            if (!installation.isEmpty()) {
                Registry(m_home).forget(installation);
            }
            const QString profile = item.value(QStringLiteral("profile")).toString();
            if (!profile.isEmpty() && QFileInfo::exists(profile)) {
                if (!removeManaged(m_home, m_home.profilesDir(), profile, &error)) {
                    refused.append(error);
                    log(error);
                }
            }
        } else {
            refused.append(error);
            log(error);
        }
    }
    if (!m_settings.repository.isEmpty()) {
        Git(m_settings.repository, m_settings.remote).run({QStringLiteral("worktree"), QStringLiteral("prune")}, 30000);
    }
    m_operation.result = {{QStringLiteral("removed"), QJsonArray::fromStringList(removed)},
                          {QStringLiteral("refused"), QJsonArray::fromStringList(refused)},
                          {QStringLiteral("reclaimedBytes"), reclaimed}};
    m_operation.summary = QStringLiteral("Reclaimed %1 MB").arg(reclaimed / 1048576);
    finishStage(QStringLiteral("remove"), refused.isEmpty() ? QStringLiteral("done") : QStringLiteral("failed"),
                QStringLiteral("%1 removed, %2 refused").arg(removed.size()).arg(refused.size()));
    if (!refused.isEmpty()) {
        fail({Errors::storage, QStringLiteral("Some items were not removed."), refused.first()});
    }
    return finish();
}
} // namespace Forge
