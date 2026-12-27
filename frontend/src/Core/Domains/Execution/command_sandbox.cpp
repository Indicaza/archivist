#include "command_sandbox.h"

#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <optional>

namespace CommandSandbox
{
namespace
{
bool bwrapWorks(const QString &bwrap)
{
    QProcess probe;
    probe.start(bwrap, {QStringLiteral("--ro-bind"), QStringLiteral("/"), QStringLiteral("/"), QStringLiteral("--dev"), QStringLiteral("/dev"),
                        QStringLiteral("--unshare-net"), QStringLiteral("--die-with-parent"), QStringLiteral("true")});
    return probe.waitForFinished(5000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0;
}

Isolation probe()
{
    const QString forced = qEnvironmentVariable("ARCHIVIST_COMMAND_ISOLATION").trimmed().toLower();
    const Isolation none{
        QStringLiteral("none"),
        QStringLiteral("No sandbox on this computer: a command would run with your account's access to files and the network. It runs only for an Agent you allowed to run without a sandbox, and only build and test programs start."),
    };
    if (forced == QStringLiteral("none")) {
        return none;
    }
#if defined(Q_OS_LINUX)
    const QString bwrap = QStandardPaths::findExecutable(QStringLiteral("bwrap"));
    if (!bwrap.isEmpty() && bwrapWorks(bwrap)) {
        return {QStringLiteral("bwrap"), QStringLiteral("Sandboxed (bubblewrap): only the work folder is writable, your home folder and other Libraries are hidden, and there is no network unless you allowed it.")};
    }
#elif defined(Q_OS_MACOS)
    if (QFileInfo::exists(QStringLiteral("/usr/bin/sandbox-exec"))) {
        return {QStringLiteral("sandbox-exec"), QStringLiteral("Sandboxed (macOS Seatbelt): only the work folder is writable, your home folder and other Libraries are unreadable, and there is no network unless you allowed it.")};
    }
#endif
    return none;
}

// Scheme-quoted for a Seatbelt profile.
QString seatbeltString(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}
}

QVariantMap Isolation::toMap() const
{
    return {{QStringLiteral("mechanism"), mechanism}, {QStringLiteral("isolated"), isolated()}, {QStringLiteral("description"), description}};
}

Isolation available()
{
    static QMutex mutex;
    static std::optional<Isolation> cached;
    static QString cachedFor;
    const QString forced = qEnvironmentVariable("ARCHIVIST_COMMAND_ISOLATION");
    QMutexLocker lock(&mutex);
    if (!cached || cachedFor != forced) {
        cached = probe();
        cachedFor = forced;
    }
    return *cached;
}

bool looksSecret(const QString &name)
{
    static const QRegularExpression secret(
        QStringLiteral("(KEY|TOKEN|SECRET|PASSWORD|PASSWD|CREDENTIAL|COOKIE|SESSION|AUTH|PRIVATE|SIGNING)"), QRegularExpression::CaseInsensitiveOption
    );
    return secret.match(name).hasMatch();
}

QProcessEnvironment environment(const QProcessEnvironment &base, const QString &scratch)
{
    // Enough for compilers, package managers and test runners to find
    // themselves on all three platforms; nothing that identifies a session.
    static const QSet<QString> allowed{
        QStringLiteral("PATH"), QStringLiteral("LANG"), QStringLiteral("LANGUAGE"), QStringLiteral("TZ"), QStringLiteral("USER"),
        QStringLiteral("LOGNAME"), QStringLiteral("SHELL"),
        // Toolchains
        QStringLiteral("CC"), QStringLiteral("CXX"), QStringLiteral("CMAKE_PREFIX_PATH"), QStringLiteral("CMAKE_GENERATOR"),
        QStringLiteral("QTDIR"), QStringLiteral("Qt6_DIR"), QStringLiteral("JAVA_HOME"), QStringLiteral("GOPATH"), QStringLiteral("GOROOT"),
        QStringLiteral("CARGO_HOME"), QStringLiteral("RUSTUP_HOME"), QStringLiteral("PYTHONPATH"), QStringLiteral("VIRTUAL_ENV"),
        QStringLiteral("CONDA_PREFIX"), QStringLiteral("NVM_DIR"), QStringLiteral("NODE_PATH"), QStringLiteral("CCACHE_DIR"),
        QStringLiteral("SCCACHE_DIR"), QStringLiteral("ARCHIVIST_COMPILER_LAUNCHER"), QStringLiteral("DEVELOPER_DIR"),
        QStringLiteral("SDKROOT"), QStringLiteral("MACOSX_DEPLOYMENT_TARGET"),
        // Windows
        QStringLiteral("SystemRoot"), QStringLiteral("SYSTEMROOT"), QStringLiteral("SystemDrive"), QStringLiteral("WINDIR"),
        QStringLiteral("ComSpec"), QStringLiteral("COMSPEC"), QStringLiteral("PATHEXT"), QStringLiteral("ProgramFiles"),
        QStringLiteral("ProgramFiles(x86)"), QStringLiteral("ProgramW6432"), QStringLiteral("ProgramData"), QStringLiteral("CommonProgramFiles"),
        QStringLiteral("NUMBER_OF_PROCESSORS"), QStringLiteral("PROCESSOR_ARCHITECTURE"), QStringLiteral("OS"), QStringLiteral("VSINSTALLDIR"),
        QStringLiteral("VCToolsInstallDir"), QStringLiteral("INCLUDE"), QStringLiteral("LIB"), QStringLiteral("LIBPATH"),
        QStringLiteral("WindowsSdkDir"), QStringLiteral("APPDATA"), QStringLiteral("LOCALAPPDATA"),
    };
    QProcessEnvironment result;
    for (const QString &name : base.keys()) {
        if ((allowed.contains(name) || name.startsWith(QStringLiteral("LC_"))) && !looksSecret(name)) {
            result.insert(name, base.value(name));
        }
    }
    const QString home = QDir(scratch).filePath(QStringLiteral("home"));
    const QString temporary = QDir(scratch).filePath(QStringLiteral("tmp"));
    const QString profile = QDir(scratch).filePath(QStringLiteral("profile"));
    for (const QString &folder : {home, temporary, profile}) {
        QDir().mkpath(folder);
    }
    // Tools keep caches under HOME; the real one would let a command read
    // the person's dotfiles and credentials. Package caches still work when
    // a cache variable is allowlisted above.
    result.insert(QStringLiteral("HOME"), home);
    result.insert(QStringLiteral("USERPROFILE"), home);
    result.insert(QStringLiteral("TMPDIR"), temporary);
    result.insert(QStringLiteral("TEMP"), temporary);
    result.insert(QStringLiteral("TMP"), temporary);
    result.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), profile);
    result.insert(QStringLiteral("CI"), QStringLiteral("1"));
    result.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    result.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    result.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
    // Running the tests shouldn't leave files in the person's folder
    // (__pycache__ showed up as Git changes after a pytest run).
    result.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    result.insert(QStringLiteral("PYTEST_ADDOPTS"), QStringLiteral("-p no:cacheprovider"));
    return result;
}

QVariantMap Policy::toMap() const
{
    return {
        {QStringLiteral("mechanism"), mechanism},
        {QStringLiteral("requested"), QVariantMap{{QStringLiteral("network"), networkRequested}}},
        {QStringLiteral("authorized"), QVariantMap{{QStringLiteral("network"), networkAuthorized}, {QStringLiteral("withoutSandbox"), withoutSandboxAuthorized}}},
        {QStringLiteral("effective"), QVariantMap{
            {QStringLiteral("network"), network},
            {QStringLiteral("reads"), reads},
            {QStringLiteral("writes"), writes},
            {QStringLiteral("workWritable"), workWritable},
            {QStringLiteral("processes"), processes},
        }},
        {QStringLiteral("limitations"), limitations},
    };
}

Decision decide(const Isolation &isolation, bool networkRequested, const Authorization &authorization)
{
    Decision decision;
    if (networkRequested && !authorization.network) {
        decision.code = QStringLiteral("NETWORK_NOT_AUTHORIZED");
        decision.message = QStringLiteral("This Agent may not use the network while a command runs. Run it offline (network: false), or ask the person to "
                                          "allow \"Network for commands\" in the agent editor.");
        return decision;
    }
    if (!isolation.isolated() && !authorization.withoutSandbox) {
        decision.code = QStringLiteral("SANDBOX_UNAVAILABLE");
        decision.message = QStringLiteral("There's no sandbox on this computer, so a command would run with the person's full access to files and the "
                                          "network. It runs only for an Agent they allowed to \"Run without a sandbox\" in the agent editor.");
        return decision;
    }
    Policy policy;
    policy.mechanism = isolation.mechanism;
    policy.networkRequested = networkRequested;
    policy.networkAuthorized = authorization.network;
    policy.withoutSandboxAuthorized = authorization.withoutSandbox;
    policy.workWritable = authorization.workWritable;
    const bool open = networkRequested || !isolation.isolated();
    policy.networkOpen = open;
    policy.network = !isolation.isolated() ? QStringLiteral("not-blocked") : networkRequested ? QStringLiteral("allowed") : QStringLiteral("blocked");
    if (isolation.mechanism == QStringLiteral("bwrap")) {
        policy.reads = QStringLiteral("Your home folder, Archivist's profile and other Libraries are hidden, except the toolchain folders the environment "
                                      "names; the rest of the system is read-only.");
        policy.writes = QStringLiteral("Only the work folder (not its .git) and the job's scratch folder.");
        policy.processes = QStringLiteral("Its own process namespace; the whole tree stops on cancel, timeout or when Archivist quits.");
    } else if (isolation.mechanism == QStringLiteral("sandbox-exec")) {
        policy.reads = QStringLiteral("File contents in your home folder, Archivist's profile and other Libraries can't be read, except the toolchain "
                                      "folders the environment names.");
        policy.writes = QStringLiteral("Only the work folder (not its .git) and the job's scratch folder.");
        policy.processes = QStringLiteral("Stopped by process group on cancel or timeout; a child that leaves the group can outlive it.");
        policy.limitations.append(QStringLiteral("Whether a file exists in a hidden folder can still be checked; only its contents are unreadable."));
    } else {
        policy.reads = QStringLiteral("Not restricted: everything your account can read.");
        policy.writes = QStringLiteral("Not restricted: everything your account can write.");
#if defined(Q_OS_WIN)
        policy.processes = QStringLiteral("A Windows job object stops the command and its children on cancel, timeout or when Archivist quits.");
#else
        policy.processes = QStringLiteral("Stopped by process group on cancel or timeout; a child that leaves the group can outlive it.");
#endif
        policy.limitations.append(QStringLiteral("No sandbox: the command runs with your account's access to files and the network."));
        policy.limitations.append(QStringLiteral("Only build and test programs start, but they run whatever code the project holds."));
        policy.limitations.append(QStringLiteral("Secrets are kept out of its environment; files on disk are not protected."));
    }
    if (!authorization.workWritable) {
        // A task outside its own worktree changes nothing in place.
        if (isolation.isolated()) {
            policy.writes = QStringLiteral("Only the job's scratch folder: the work folder is read-only, because it isn't this task's own worktree.");
        } else {
            policy.limitations.append(QStringLiteral("This task's work folder should stay unchanged (it isn't the task's own worktree), but without a sandbox nothing enforces that."));
        }
    }
    if (isolation.isolated()) {
        policy.limitations.append(authorization.workWritable ? QStringLiteral("The work folder can be read and changed, and its build scripts run as written.")
                                                             : QStringLiteral("The work folder can be read, and its build scripts run as written."));
    }
    if (open) {
        policy.limitations.append(QStringLiteral("The network is open: the command can send anything it can read."));
    }
    decision.policy = policy;
    return decision;
}

namespace
{
QString clean(const QString &path)
{
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) {
        return {};
    }
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

bool within(const QString &path, const QString &root)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
    if (root == QStringLiteral("/")) {
        return true;
    }
    return path.compare(root, sensitivity) == 0 || path.startsWith(root + QLatin1Char('/'), sensitivity);
}

bool withinAny(const QString &path, const QStringList &roots)
{
    for (const QString &root : roots) {
        if (within(path, root)) {
            return true;
        }
    }
    return false;
}

// Credential files a toolchain folder can hold; hidden even when the folder
// stays readable.
QStringList credentialFiles(const QStringList &readable)
{
    static const QStringList names{QStringLiteral("credentials"), QStringLiteral("credentials.toml"), QStringLiteral(".npmrc"),
                                   QStringLiteral(".pypirc"), QStringLiteral(".netrc"), QStringLiteral(".git-credentials")};
    QStringList files;
    for (const QString &folder : readable) {
        for (const QString &name : names) {
            const QString file = QDir(folder).filePath(name);
            if (QFileInfo(file).isFile()) {
                files.append(file);
            }
        }
    }
    return files;
}

// Deepest last, nested ones dropped: hiding a folder hides what's in it.
QStringList outermost(QStringList roots)
{
    std::sort(roots.begin(), roots.end(), [](const QString &a, const QString &b) { return a.size() < b.size(); });
    QStringList kept;
    for (const QString &root : std::as_const(roots)) {
        if (!root.isEmpty() && root != QStringLiteral("/") && !withinAny(root, kept)) {
            kept.append(root);
        }
    }
    return kept;
}
}

Confinement confinement(const QString &workRoot, const QString &scratch, bool network, const QStringList &hidden, const QProcessEnvironment &environment)
{
    Confinement result;
    result.workRoot = workRoot;
    result.scratch = scratch;
    result.network = network;
    QStringList roots{clean(QDir::homePath())};
    for (const QString &root : hidden) {
        roots.append(clean(root));
    }
    result.hidden = outermost(roots);

    // The toolchain the environment names: PATH entries (and the prefix
    // above a bin folder, where an interpreter keeps its libraries) and the
    // toolchain variables. Only folders inside a hidden one need listing.
    QStringList candidates;
    for (const QString &entry : environment.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
        const QString folder = clean(entry);
        candidates.append(folder);
        if (QFileInfo(folder).fileName() == QStringLiteral("bin")) {
            candidates.append(clean(QFileInfo(folder).path()));
        }
    }
    for (const QString &name : {QStringLiteral("CMAKE_PREFIX_PATH"), QStringLiteral("PYTHONPATH"), QStringLiteral("NODE_PATH")}) {
        for (const QString &entry : environment.value(name).split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
            candidates.append(clean(entry));
        }
    }
    for (const QString &name : {QStringLiteral("QTDIR"), QStringLiteral("Qt6_DIR"), QStringLiteral("JAVA_HOME"), QStringLiteral("GOROOT"),
                                QStringLiteral("GOPATH"), QStringLiteral("CARGO_HOME"), QStringLiteral("RUSTUP_HOME"), QStringLiteral("CONDA_PREFIX"),
                                QStringLiteral("VIRTUAL_ENV"), QStringLiteral("NVM_DIR"), QStringLiteral("DEVELOPER_DIR"), QStringLiteral("SDKROOT")}) {
        candidates.append(clean(environment.value(name)));
    }
    for (const QString &folder : std::as_const(candidates)) {
        // Never a hidden root itself (~/bin's parent is the home folder).
        if (folder.isEmpty() || !QFileInfo(folder).isDir() || result.hidden.contains(folder) || !withinAny(folder, result.hidden)
            || result.readable.contains(folder)) {
            continue;
        }
        result.readable.append(folder);
    }
    return result;
}

Launch wrap(const Isolation &isolation, const QStringList &argv, const Confinement &confinement)
{
    if (argv.isEmpty()) {
        return {};
    }
    const QString work = clean(confinement.workRoot);
    const QString scratch = clean(confinement.scratch);
    QStringList before;
    QStringList insideWork;
    for (const QString &root : confinement.hidden) {
        if (root == work) {
            continue;
        }
        (within(root, work) ? insideWork : before).append(root);
    }
    const QStringList masked = credentialFiles(confinement.readable);
    // The work folder's own Git metadata: a command may build, not commit.
    const QString gitMetadata = QDir(work).filePath(QStringLiteral(".git"));
    const bool hasGit = QFileInfo::exists(gitMetadata);

    if (isolation.mechanism == QStringLiteral("bwrap")) {
        QStringList arguments{
            QStringLiteral("--ro-bind"), QStringLiteral("/"), QStringLiteral("/"),
            QStringLiteral("--dev"), QStringLiteral("/dev"),
            QStringLiteral("--proc"), QStringLiteral("/proc"),
            QStringLiteral("--tmpfs"), QStringLiteral("/tmp"),
        };
        for (const QString &root : std::as_const(before)) {
            // /tmp is already an empty tmpfs.
            if (QFileInfo(root).isDir() && !within(root, QStringLiteral("/tmp"))) {
                arguments << QStringLiteral("--tmpfs") << root;
            }
        }
        for (const QString &folder : confinement.readable) {
            arguments << QStringLiteral("--ro-bind") << folder << folder;
        }
        for (const QString &file : masked) {
            arguments << QStringLiteral("--ro-bind") << QStringLiteral("/dev/null") << file;
        }
        arguments << (confinement.workWritable ? QStringLiteral("--bind") : QStringLiteral("--ro-bind")) << work << work << QStringLiteral("--bind") << scratch << scratch;
        if (hasGit) {
            arguments << QStringLiteral("--ro-bind") << gitMetadata << gitMetadata;
        }
        for (const QString &root : std::as_const(insideWork)) {
            if (QFileInfo(root).isDir()) {
                arguments << QStringLiteral("--tmpfs") << root;
            }
        }
        arguments << QStringLiteral("--unshare-pid") << QStringLiteral("--unshare-ipc") << QStringLiteral("--unshare-uts")
                  << QStringLiteral("--die-with-parent") << QStringLiteral("--new-session");
        if (!confinement.network) {
            arguments.append(QStringLiteral("--unshare-net"));
        }
        arguments.append(QStringLiteral("--"));
        arguments.append(argv);
        return {QStandardPaths::findExecutable(QStringLiteral("bwrap")), arguments};
    }
    if (isolation.mechanism == QStringLiteral("sandbox-exec")) {
        const auto subpaths = [](const QStringList &paths) {
            QString text;
            for (const QString &path : paths) {
                text += QStringLiteral(" (subpath %1)").arg(seatbeltString(path));
                // The same folder through the data volume's firmlink.
                if (path.startsWith(QStringLiteral("/Users/"))) {
                    text += QStringLiteral(" (subpath %1)").arg(seatbeltString(QStringLiteral("/System/Volumes/Data") + path));
                }
            }
            return text;
        };
        QString profile = QStringLiteral("(version 1)(allow default)");
        if (!confinement.hidden.isEmpty()) {
            profile += QStringLiteral("(deny file-read-data%1)").arg(subpaths(confinement.hidden));
            profile += QStringLiteral("(allow file-read-data%1)").arg(subpaths(QStringList{work, scratch} + confinement.readable));
        }
        for (const QString &file : masked) {
            profile += QStringLiteral("(deny file-read-data (literal %1))").arg(seatbeltString(file));
        }
        profile += confinement.workWritable
            ? QStringLiteral("(deny file-write*)(allow file-write* (subpath %1) (subpath %2) (subpath \"/dev\"))").arg(seatbeltString(work), seatbeltString(scratch))
            : QStringLiteral("(deny file-write*)(allow file-write* (subpath %1) (subpath \"/dev\"))").arg(seatbeltString(scratch));
        if (hasGit) {
            profile += QStringLiteral("(deny file-write* (subpath %1))").arg(seatbeltString(gitMetadata));
        }
        if (!insideWork.isEmpty()) {
            profile += QStringLiteral("(deny file-read-data%1)(deny file-write*%1)").arg(subpaths(insideWork));
        }
        if (!confinement.network) {
            profile += QStringLiteral("(deny network*)(allow network* (local unix))");
        }
        return {QStringLiteral("/usr/bin/sandbox-exec"), QStringList{QStringLiteral("-p"), profile} + argv};
    }
    return {argv.first(), argv.mid(1)};
}

bool allowedWithoutIsolation(const QString &program)
{
    static const QSet<QString> known{
        QStringLiteral("npm"), QStringLiteral("node"), QStringLiteral("cmake"), QStringLiteral("ctest"), QStringLiteral("ninja"),
        QStringLiteral("make"), QStringLiteral("gmake"), QStringLiteral("nmake"), QStringLiteral("msbuild"), QStringLiteral("cargo"),
        QStringLiteral("go"), QStringLiteral("python"), QStringLiteral("python3"), QStringLiteral("py"), QStringLiteral("pytest"),
        QStringLiteral("dotnet"), QStringLiteral("gradle"), QStringLiteral("gradlew"), QStringLiteral("mvn"), QStringLiteral("swift"),
        QStringLiteral("xcodebuild"), QStringLiteral("clang-format"), QStringLiteral("eslint"), QStringLiteral("tsc"),
        QStringLiteral("qmllint"), QStringLiteral("qmlformat"),
    };
    return known.contains(QFileInfo(program).completeBaseName().toLower());
}
}
