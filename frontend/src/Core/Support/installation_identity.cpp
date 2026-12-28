#include "Core/Support/installation_identity.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <memory>
#include <QRegularExpression>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#endif

namespace InstallationIdentity
{
namespace
{
const QString identityFormat = QStringLiteral("archivist-installation/1");

Decision &state()
{
    static Decision decision;
    return decision;
}

// Variables that hand the app credentials (the same rule as
// scripts/smoke.mjs): provider prefixes, and any *_API_KEY-style name.
bool credentialVariable(const QString &name)
{
    static const QStringList prefixes = {
        QStringLiteral("OPENAI_"), QStringLiteral("ANTHROPIC_"), QStringLiteral("AZURE_OPENAI_"), QStringLiteral("GEMINI_"),
        QStringLiteral("GOOGLE_API_"), QStringLiteral("MISTRAL_"), QStringLiteral("GROQ_"), QStringLiteral("OPENROUTER_"),
        QStringLiteral("OLLAMA_"), QStringLiteral("HF_"), QStringLiteral("AWS_"), QStringLiteral("AUTH0_"),
    };
    // The same list as Forge's (forge/src/Core/forge_support.cpp), so a
    // candidate started by hand loses what Forge would have removed.
    static const QStringList suffixes = {
        QStringLiteral("_API_KEY"), QStringLiteral("_SECRET_KEY"), QStringLiteral("_SECRET"), QStringLiteral("_PASSWORD"), QStringLiteral("_TOKEN"),
    };
    const QString upper = name.toUpper();
    if (upper == QLatin1String("OPENAI_BASE_URL") || upper == QLatin1String("OLLAMA_HOST")) {
        return false; // configuration, not a credential
    }
    for (const QString &prefix : prefixes) {
        if (upper.startsWith(prefix)) {
            return true;
        }
    }
    for (const QString &suffix : suffixes) {
        if (upper.endsWith(suffix)) {
            return true;
        }
    }
    return false;
}

QString clean(const QString &path)
{
    return QDir::cleanPath(QDir(path).absolutePath());
}

bool inside(const QString &path, const QString &root)
{
    const Qt::CaseSensitivity cs =
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        Qt::CaseInsensitive;
#else
        Qt::CaseSensitive;
#endif
    const QString target = clean(path);
    const QString base = clean(root);
    return target.compare(base, cs) == 0 || target.startsWith(base + QLatin1Char('/'), cs);
}

// Qt's canonicalFilePath resolves symbolic links but leaves Windows
// junctions in place, so a path reached through a junction would look
// like it is inside the folder holding the junction. This replaces every
// junction on the way with its target. A no-op where there are none.
QString withoutJunctions(QString path)
{
    for (int hops = 0; hops < 32; ++hops) {
        bool replaced = false;
        int end = path.indexOf(QLatin1Char('/'), 1);
        while (true) {
            const QString prefix = end < 0 ? path : path.left(end);
            const QFileInfo info(prefix);
            if (info.isJunction()) {
                const QString target = QDir::cleanPath(info.junctionTarget());
                if (!target.isEmpty() && target != prefix) {
                    path = QDir::cleanPath(target + (end < 0 ? QString() : path.mid(end)));
                    replaced = true;
                    break;
                }
            }
            if (end < 0) {
                break;
            }
            end = path.indexOf(QLatin1Char('/'), end + 1);
        }
        if (!replaced) {
            break;
        }
    }
    return path;
}

QString resolvedPath(QString path)
{
    QStringList tail;
    path = clean(path);
    while (!QFileInfo::exists(path)) {
        const QFileInfo part(path);
        if (part.absolutePath() == path) break;
        tail.prepend(part.fileName());
        path = part.absolutePath();
    }
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return withoutJunctions(QDir::cleanPath(QDir(canonical.isEmpty() ? path : canonical).filePath(tail.join(QLatin1Char('/')))));
}

bool ownsProfile(const Decision &decision)
{
    const QDir installation = QFileInfo(decision.identityFile).absoluteDir();
    const QString home = QFileInfo(installation.filePath(QStringLiteral("../.."))).canonicalFilePath();
    QFile owner(QDir(decision.profileDirectory).filePath(QStringLiteral("forge-owner.json")));
    const QFileInfo file(owner);
    if (home.isEmpty() || file.isSymLink() || file.isJunction() || !owner.open(QIODevice::ReadOnly)) return false;
    const auto record = QJsonDocument::fromJson(owner.readAll()).object();
    return record.value(QStringLiteral("format")).toString() == QLatin1String("forge-owner/1")
        && record.value(QStringLiteral("home")).toString() == home;
}

bool isCurrentStable(const Decision &decision)
{
    const QDir root = QFileInfo(decision.identityFile).absoluteDir();
    if (root.dirName() != decision.installationId) return false;
    QFile channels(root.filePath(QStringLiteral("../../registry/channels.json")));
    if (!channels.open(QIODevice::ReadOnly)) return false;
    const auto record = QJsonDocument::fromJson(channels.readAll()).object();
    return record.value(QStringLiteral("format")).toString() == QLatin1String("forge-channels/1")
        && record.value(QStringLiteral("stable")).toString() == decision.installationId;
}

bool authorizedMigration(const Decision &decision, const Inputs &inputs)
{
    if (!inputs.upgradeDatabase || decision.channel != QLatin1String("stable")) return false;
    const QString id = inputs.environment.value(QString::fromLatin1(maintenanceVariable));
    if (id.isEmpty()) return false;
    QFile marker(QDir(decision.profileDirectory).filePath(QString::fromLatin1(maintenanceMarker)));
    if (!marker.open(QIODevice::ReadOnly)) return false;
    const auto record = QJsonDocument::fromJson(marker.readAll()).object();
    return record.value(QStringLiteral("forgeOperation")).toString() == id
        && record.value(QStringLiteral("migrationBuild")).toString() == decision.installationId;
}

Decision refuse(Decision decision, const QString &message)
{
    decision.outcome = Outcome::Refused;
    decision.message = message;
    decision.environment.clear();
    decision.removedVariables.clear();
    return decision;
}

// A live Forge maintenance marker in `directory` (it is upgrading or
// restoring that profile).
QString maintenanceMessage(const QString &directory, const Inputs &inputs)
{
    if (directory.isEmpty()) {
        return {};
    }
    QFile marker(QDir(directory).filePath(QString::fromLatin1(maintenanceMarker)));
    if (!marker.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonObject object = QJsonDocument::fromJson(marker.readAll()).object();
    const qint64 pid = object.value(QStringLiteral("pid")).toInteger();
    if (pid > 0 && inputs.processAlive && !inputs.processAlive(pid)) {
        return {}; // left by a Forge that has exited; Forge recovers it
    }
    // Forge's own migration of this profile runs under the marker.
    const QString forgeOperation = object.value(QStringLiteral("forgeOperation")).toString();
    if (!forgeOperation.isEmpty() && inputs.environment.value(QString::fromLatin1(maintenanceVariable)) == forgeOperation) {
        return {};
    }
    const QString operation = object.value(QStringLiteral("operation")).toString();
    if (pid <= 0) {
        // A journaled change (pid 0) stays marked until Forge finishes or
        // recovers it, so it may be running or waiting for recovery.
        return QStringLiteral("Archivist Forge is %1 this profile (%2), or that change was interrupted. Open Forge: it shows the progress, or offers Recover Stable.")
            .arg(operation.isEmpty() ? QStringLiteral("maintaining") : operation, clean(directory));
    }
    return QStringLiteral("Archivist Forge is %1 this profile (%2). Open Forge to see its progress; Archivist can start again when it finishes.")
        .arg(operation.isEmpty() ? QStringLiteral("maintaining") : operation, clean(directory));
}
} // namespace

QJsonObject Decision::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("outcome"), outcome == Outcome::Unmanaged ? QStringLiteral("unmanaged")
                                             : outcome == Outcome::Applied ? QStringLiteral("applied")
                                                                           : QStringLiteral("refused"));
    object.insert(QStringLiteral("identityFile"), identityFile);
    object.insert(QStringLiteral("installationId"), installationId);
    object.insert(QStringLiteral("channel"), channel);
    object.insert(QStringLiteral("profileMode"), profileMode);
    object.insert(QStringLiteral("profileDirectory"), profileDirectory);
    object.insert(QStringLiteral("guard"), guardCompiled());
    if (!message.isEmpty()) {
        object.insert(QStringLiteral("message"), message);
    }
    QJsonArray removed;
    for (const QString &name : removedVariables) {
        removed.append(name); // names only, never values
    }
    object.insert(QStringLiteral("removedVariables"), removed);
    return object;
}

QString identityPathFor(const QString &applicationDirectory)
{
    // The install prefix: X.app/Contents/MacOS -> the folder holding X.app;
    // bin/ -> its parent on Linux; the executable's own folder on Windows.
    QDir prefix(applicationDirectory);
#if defined(Q_OS_MACOS)
    prefix.cdUp();
    prefix.cdUp();
    prefix.cdUp();
#elif !defined(Q_OS_WIN)
    if (QFileInfo(applicationDirectory).fileName() == QLatin1String("bin")) {
        prefix.cdUp();
    }
#endif
    // The identity sits beside the prefix, outside the signed artifact.
    return QDir::cleanPath(prefix.absoluteFilePath(QStringLiteral("../archivist-installation.json")));
}

Decision decide(const Inputs &inputs)
{
    Decision decision;
    decision.identityFile = inputs.identityFile;
    const QProcessEnvironment &env = inputs.environment;
    const QString testProfile = env.value(QStringLiteral("ARCHIVIST_PROFILE_DIR")).trimmed();

    if (!inputs.identityExists) {
        if (!inputs.guardCompiled) {
            return decision; // an ordinary build: unchanged
        }
        if (!testProfile.isEmpty()) {
            decision.outcome = Outcome::Applied;
            decision.profileMode = QStringLiteral("test-profile");
            decision.profileDirectory = clean(testProfile);
            return decision;
        }
        return refuse(decision, QStringLiteral(
            "This Archivist build was made by Archivist Forge and has no installation identity (%1), so it can't tell which "
            "profile is its own. Launch it from Forge, or set ARCHIVIST_PROFILE_DIR to a disposable folder.")
                                    .arg(inputs.identityFile));
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(inputs.identityBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return refuse(decision, QStringLiteral("The installation identity %1 is not valid JSON, so Archivist won't guess which profile to open.")
                                    .arg(inputs.identityFile));
    }
    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("format")).toString() != identityFormat) {
        return refuse(decision, QStringLiteral("The installation identity %1 has an unknown format.").arg(inputs.identityFile));
    }
    decision.installationId = object.value(QStringLiteral("installationId")).toString();
    decision.channel = object.value(QStringLiteral("channel")).toString();
    static const QRegularExpression idPattern(QStringLiteral("^[a-z0-9][a-z0-9-]{2,63}$"));
    if (!idPattern.match(decision.installationId).hasMatch()) {
        return refuse(decision, QStringLiteral("The installation identity %1 has no valid installation id.").arg(inputs.identityFile));
    }
    const bool stable = decision.channel == QLatin1String("stable");
    if (!stable && decision.channel != QLatin1String("preview") && decision.channel != QLatin1String("experimental")) {
        return refuse(decision, QStringLiteral("The installation identity %1 names an unknown channel \"%2\".")
                                    .arg(inputs.identityFile, decision.channel));
    }
    const QJsonObject profile = object.value(QStringLiteral("profile")).toObject();
    const QString mode = profile.value(QStringLiteral("mode")).toString();
    const QString directory = profile.value(QStringLiteral("path")).toString();

    if (mode == QLatin1String("system")) {
        if (!stable) {
            return refuse(decision, QStringLiteral("A %1 installation can't use the system profile; only Stable can.").arg(decision.channel));
        }
        decision.profileMode = QStringLiteral("system");
        decision.profileDirectory = clean(inputs.systemDataDirectory);
    } else if (mode == QLatin1String("directory")) {
        if (directory.isEmpty() || !QDir::isAbsolutePath(directory)) {
            return refuse(decision, QStringLiteral("The installation identity %1 names no absolute profile folder.").arg(inputs.identityFile));
        }
        decision.profileMode = QStringLiteral("directory");
        decision.profileDirectory = clean(directory);
    } else {
        return refuse(decision, QStringLiteral("The installation identity %1 names no profile.").arg(inputs.identityFile));
    }

    bool isolated = !testProfile.isEmpty();
    if (stable && isolated) {
        const QString live = resolvedPath(decision.profileDirectory);
        const QString requested = resolvedPath(testProfile);
        if (inside(requested, live) || inside(live, requested)) {
            if (live != requested) {
                return refuse(decision, QStringLiteral("Choose a test profile separate from Stable."));
            }
            isolated = false;
        }
    }
    if (stable && !isolated && !inputs.inspectionOnly && !ownsProfile(decision)) {
        return refuse(decision, QStringLiteral("This profile has no matching Forge owner. Open its original Forge home and check Stable."));
    }
    if ((isolated || !stable) && QFileInfo::exists(QDir(isolated ? testProfile : decision.profileDirectory).filePath(QStringLiteral("forge-owner.json")))) {
        return refuse(decision, QStringLiteral("A managed Stable profile cannot be used as a disposable profile."));
    }
    if (stable && !isolated && !inputs.inspectionOnly && !authorizedMigration(decision, inputs) && !isCurrentStable(decision)) {
        return refuse(decision, QStringLiteral("This build is not the active Stable. Open Forge to launch Stable or roll back."));
    }
    if (isolated) {
        decision.profileMode = QStringLiteral("test-profile");
        decision.profileDirectory = clean(testProfile);
    } else if (decision.profileMode == QLatin1String("directory")) {
        decision.environment.append({QStringLiteral("ARCHIVIST_PROFILE_DIR"), decision.profileDirectory});
    }

    const QString busy = maintenanceMessage(decision.profileDirectory, inputs);
    if (!busy.isEmpty()) {
        return refuse(decision, busy);
    }

    if (!stable || isolated) {
        const QString profileRoot = decision.profileDirectory;
        // Paths that would point a candidate outside its own profile.
        for (const QString &name : {QStringLiteral("ARCHIVIST_DB_PATH"), QStringLiteral("ARCHIVIST_RUNTIME_DIR"),
                                    QStringLiteral("ARCHIVIST_MCP_CONFIG"), QStringLiteral("ARCHIVIST_OBSERVATORY_DIR"),
                                    QStringLiteral("ARCHIVIST_LAB_DIR")}) {
            const QString value = env.value(name).trimmed();
            if (!value.isEmpty() && !inside(value, profileRoot)) {
                if (name == QLatin1String("ARCHIVIST_DB_PATH")) {
                    return refuse(decision, QStringLiteral("ARCHIVIST_DB_PATH points outside this %1 installation's profile; it would open another installation's data.")
                                                .arg(decision.channel));
                }
                decision.environment.append({name, QString()});
                decision.removedVariables.append(name);
            }
        }
        // The Observatory's records default to a per-user folder shared by
        // every build; a candidate keeps its own.
        if (env.value(QStringLiteral("ARCHIVIST_OBSERVATORY_DIR")).trimmed().isEmpty()
            || decision.removedVariables.contains(QStringLiteral("ARCHIVIST_OBSERVATORY_DIR"))) {
            decision.environment.append({QStringLiteral("ARCHIVIST_OBSERVATORY_DIR"), QDir(profileRoot).filePath(QStringLiteral("observatory"))});
        }
        if (!object.value(QStringLiteral("allowEnvironmentCredentials")).toBool(false)) {
            const QStringList names = env.keys();
            for (const QString &name : names) {
                if (credentialVariable(name)) {
                    decision.environment.append({name, QString()});
                    decision.removedVariables.append(name);
                }
            }
        }
    }
    decision.outcome = Outcome::Applied;
    return decision;
}

bool guardCompiled()
{
#ifdef ARCHIVIST_INSTALLATION_GUARD
    return true;
#else
    return false;
#endif
}

static bool processAlive(qint64 pid)
{
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
#else
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

Decision applyAtStartup()
{
    Inputs inputs;
    inputs.guardCompiled = guardCompiled();
    inputs.identityFile = identityPathFor(QCoreApplication::applicationDirPath());
    QFile file(inputs.identityFile);
    inputs.identityExists = file.exists();
    if (inputs.identityExists && file.open(QIODevice::ReadOnly)) {
        inputs.identityBytes = file.readAll();
    }
    inputs.environment = QProcessEnvironment::systemEnvironment();
    inputs.systemDataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    inputs.processAlive = processAlive;

    const auto args = QCoreApplication::arguments();
    inputs.inspectionOnly = args.contains(QStringLiteral("--installation-info"));
    inputs.upgradeDatabase = !inputs.inspectionOnly && args.contains(QStringLiteral("--upgrade-database"));
    Decision decision = decide(inputs);
    if (decision.outcome == Outcome::Applied && decision.channel == QLatin1String("stable")
        && decision.profileMode != QLatin1String("test-profile") && !inputs.inspectionOnly) {
        const QDir dir(decision.profileDirectory);
        QLockFile gate(dir.filePath(QStringLiteral("forge-profile.lock")));
        gate.setStaleLockTime(0);
        const bool migrating = authorizedMigration(decision, inputs);
        if (!dir.mkpath(QStringLiteral(".")) || (!migrating && !gate.tryLock())) {
            decision = refuse(decision, QStringLiteral("Cannot open the Stable profile while it is locked. Check Forge and retry."));
        } else {
            decision = decide(inputs);
            if (decision.outcome == Outcome::Applied) {
                static std::unique_ptr<QLockFile> writer;
                writer = std::make_unique<QLockFile>(dir.filePath(QStringLiteral("forge-writer-%1.lock").arg(QCoreApplication::applicationPid())));
                writer->setStaleLockTime(0);
                if (!writer->tryLock()) {
                    decision = refuse(decision, QStringLiteral("Could not register this process with the Stable profile."));
                }
            }
        }
    }
    for (const auto &[name, value] : decision.environment) {
        if (value.isEmpty()) {
            qunsetenv(name.toLocal8Bit().constData());
        } else {
            qputenv(name.toLocal8Bit().constData(), QFile::encodeName(value));
        }
    }
    state() = decision;
    return decision;
}

const Decision &current()
{
    return state();
}
} // namespace InstallationIdentity
