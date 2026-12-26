#include "command_sandbox.h"

#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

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
        QStringLiteral("No sandbox on this computer: commands run with your account's access, and only build and test programs may run."),
    };
    if (forced == QStringLiteral("none")) {
        return none;
    }
#if defined(Q_OS_LINUX)
    const QString bwrap = QStandardPaths::findExecutable(QStringLiteral("bwrap"));
    if (!bwrap.isEmpty() && bwrapWorks(bwrap)) {
        return {QStringLiteral("bwrap"), QStringLiteral("Sandboxed (bubblewrap): only the work folder is writable, and there is no network unless the call asks for it.")};
    }
#elif defined(Q_OS_MACOS)
    if (QFileInfo::exists(QStringLiteral("/usr/bin/sandbox-exec"))) {
        return {QStringLiteral("sandbox-exec"), QStringLiteral("Sandboxed (macOS Seatbelt): only the work folder is writable, and there is no network unless the call asks for it.")};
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

Launch wrap(const Isolation &isolation, const QStringList &argv, const QString &workRoot, const QString &scratch, bool network)
{
    if (argv.isEmpty()) {
        return {};
    }
    if (isolation.mechanism == QStringLiteral("bwrap")) {
        QStringList arguments{
            QStringLiteral("--ro-bind"), QStringLiteral("/"), QStringLiteral("/"),
            QStringLiteral("--dev"), QStringLiteral("/dev"),
            QStringLiteral("--proc"), QStringLiteral("/proc"),
            QStringLiteral("--tmpfs"), QStringLiteral("/tmp"),
            QStringLiteral("--bind"), workRoot, workRoot,
            QStringLiteral("--bind"), scratch, scratch,
            QStringLiteral("--unshare-pid"), QStringLiteral("--unshare-ipc"), QStringLiteral("--unshare-uts"),
            QStringLiteral("--die-with-parent"), QStringLiteral("--new-session"),
        };
        if (!network) {
            arguments.append(QStringLiteral("--unshare-net"));
        }
        arguments.append(QStringLiteral("--"));
        arguments.append(argv);
        return {QStandardPaths::findExecutable(QStringLiteral("bwrap")), arguments};
    }
    if (isolation.mechanism == QStringLiteral("sandbox-exec")) {
        QString profile = QStringLiteral("(version 1)(allow default)(deny file-write*)"
                                         "(allow file-write* (subpath %1) (subpath %2) (subpath \"/dev\"))")
                              .arg(seatbeltString(QFileInfo(workRoot).canonicalFilePath()), seatbeltString(QFileInfo(scratch).canonicalFilePath()));
        if (!network) {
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
