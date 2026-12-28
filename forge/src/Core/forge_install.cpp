#include "forge_install.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSysInfo>

namespace Forge
{
QString executableRelativePath()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("app/archivist-qt.app/Contents/MacOS/archivist-qt");
#elif defined(Q_OS_WIN)
    return QStringLiteral("app/archivist-qt.exe");
#else
    return QStringLiteral("app/bin/archivist-qt");
#endif
}

QJsonObject identityFor(const Installation &installation)
{
    QJsonObject profile{{QStringLiteral("mode"), installation.profileMode}};
    if (installation.profileMode == QLatin1String("directory")) {
        profile.insert(QStringLiteral("path"), installation.profilePath);
    }
    return {{QStringLiteral("format"), QStringLiteral("archivist-installation/1")},
            {QStringLiteral("installationId"), installation.id},
            {QStringLiteral("channel"), installation.channel},
            {QStringLiteral("label"), installation.label},
            {QStringLiteral("profile"), profile},
            {QStringLiteral("allowEnvironmentCredentials"), false},
            {QStringLiteral("managedBy"), QStringLiteral("Archivist Forge")}};
}

static QString channelPrefix(const QString &channel)
{
    return channel == channelStable ? QStringLiteral("stable") : channel == channelPreview ? QStringLiteral("preview") : QStringLiteral("exp");
}

Result<Installation> install(const Home &home, const InstallRequest &request, const Settings &settings)
{
    if (!validChannel(request.channel)) {
        return Result<Installation>::fail(Errors::invalidArgument, QStringLiteral("Unknown channel %1.").arg(request.channel));
    }
    const QString app = QDir(request.stagingDirectory).filePath(QStringLiteral("app"));
    if (!QFileInfo(QDir(request.stagingDirectory).filePath(executableRelativePath())).isExecutable()) {
        return Result<Installation>::fail(Errors::integrity, QStringLiteral("The package has no Archivist executable at %1.").arg(executableRelativePath()));
    }
    const Result<TreeHash> tree = hashTree(app);
    if (!tree.ok()) {
        return Result<Installation>::fail(tree.error);
    }

    Installation installation;
    const QString sha = request.manifest.value(QStringLiteral("source")).toObject().value(QStringLiteral("sha")).toString().left(7);
    installation.id = request.id.isEmpty()
        ? QStringLiteral("%1-%2-%3-%4").arg(channelPrefix(request.channel), QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyMMdd")),
                                            sha.isEmpty() ? QStringLiteral("local") : sha, randomToken(4))
        : request.id;
    if (!validId(installation.id)) {
        return Result<Installation>::fail(Errors::invalidArgument, QStringLiteral("Invalid installation id."));
    }
    installation.channel = request.channel;
    installation.label = request.label;
    installation.createdAt = nowIso();
    installation.buildOperation = request.buildOperation;
    installation.promotedFrom = request.promotedFrom;
    installation.executable = executableRelativePath();
    installation.artifactSha256 = tree.value->sha256;
    installation.artifactBytes = tree.value->bytes;
    installation.source = request.manifest.value(QStringLiteral("source")).toObject();
    installation.latestSchema = request.manifest.value(QStringLiteral("schema")).toObject().value(QStringLiteral("latest")).toInt();

    // Profiles: Stable uses the person's own (system) profile unless Forge
    // is set to a directory; Preview and Experimental always get their own.
    if (!request.profileMode.isEmpty()) {
        installation.profileMode = request.profileMode;
        installation.profilePath = request.profilePath;
    } else if (request.channel == channelStable) {
        installation.profileMode = settings.stableProfileMode;
        installation.profilePath = settings.stableProfileMode == QLatin1String("directory") ? settings.stableProfilePath : QString();
    } else {
        installation.profileMode = QStringLiteral("directory");
        installation.profilePath = QDir(home.profilesDir()).filePath(installation.id);
    }
    if (installation.channel != channelStable && installation.profileMode != QLatin1String("directory")) {
        return Result<Installation>::fail(Errors::unauthorized, QStringLiteral("Only Stable may use the system profile."));
    }
    if (installation.profileMode == QLatin1String("directory")) {
        if (!QDir::isAbsolutePath(installation.profilePath) || !QDir().mkpath(installation.profilePath)) {
            return Result<Installation>::fail(Errors::storage, QStringLiteral("Can't create the profile folder %1.").arg(installation.profilePath));
        }
        QFile::setPermissions(installation.profilePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    QJsonObject manifest = request.manifest;
    manifest.insert(QStringLiteral("format"), QStringLiteral("forge-manifest/1"));
    manifest.insert(QStringLiteral("installationId"), installation.id);
    manifest.insert(QStringLiteral("channel"), installation.channel);
    manifest.insert(QStringLiteral("artifact"), QJsonObject{{QStringLiteral("sha256"), tree.value->sha256},
                                                             {QStringLiteral("bytes"), tree.value->bytes},
                                                             {QStringLiteral("files"), tree.value->files},
                                                             {QStringLiteral("executable"), installation.executable}});
    QString error;
    if (!writeJson(QDir(request.stagingDirectory).filePath(manifestFileName), manifest, &error)
        || !writeJson(QDir(request.stagingDirectory).filePath(identityFileName), identityFor(installation), &error)) {
        return Result<Installation>::fail(Errors::storage, error);
    }
    const Result<QString> manifestHash = hashFile(QDir(request.stagingDirectory).filePath(manifestFileName));
    installation.manifestSha256 = manifestHash.ok() ? *manifestHash.value : QString();

    const QString destination = installation.root(home);
    if (QFileInfo::exists(destination)) {
        return Result<Installation>::fail(Errors::conflict, QStringLiteral("%1 already exists.").arg(destination));
    }
    if (!QDir().rename(request.stagingDirectory, destination)) {
        QString copyError;
        if (!copyTree(request.stagingDirectory, destination, &copyError)) {
            return Result<Installation>::fail(Errors::storage, QStringLiteral("Can't move the package into place: %1").arg(copyError));
        }
        removeManaged(home, home.installsDir(), request.stagingDirectory);
    }
    // The person's installed app keeps working if the system profile
    // resolves somewhere other than expected: ask the app itself.
    if (installation.profileMode == QLatin1String("system")) {
        const Result<QJsonObject> info = installationInfo(installation, home);
        if (info.ok()) {
            installation.profilePath = info.value->value(QStringLiteral("identity")).toObject().value(QStringLiteral("profileDirectory")).toString();
        }
    }
    if (!Registry(home).save(installation, &error)) {
        return Result<Installation>::fail(Errors::storage, error);
    }
    return Result<Installation>::ok(installation);
}

QString checkIntegrity(const Home &home, const Installation &installation)
{
    const QString root = installation.root(home);
    const Result<TreeHash> tree = hashTree(QDir(root).filePath(QStringLiteral("app")));
    if (!tree.ok()) {
        return tree.error.message;
    }
    if (tree.value->sha256 != installation.artifactSha256) {
        return QStringLiteral("The installed files changed since Forge installed them (artifact %1, recorded %2).")
            .arg(tree.value->sha256.left(12), installation.artifactSha256.left(12));
    }
    const Result<QString> manifestHash = hashFile(QDir(root).filePath(manifestFileName));
    if (!manifestHash.ok() || *manifestHash.value != installation.manifestSha256) {
        return QStringLiteral("The build manifest is missing or was changed.");
    }
    const Result<QJsonObject> manifest = readJson(QDir(root).filePath(manifestFileName));
    if (!manifest.ok() || manifest.value->value(QStringLiteral("artifact")).toObject().value(QStringLiteral("sha256")).toString() != installation.artifactSha256
        || manifest.value->value(QStringLiteral("installationId")).toString() != installation.id) {
        return QStringLiteral("The build manifest doesn't describe this installation.");
    }
    const Result<QJsonObject> identity = readJson(QDir(root).filePath(identityFileName));
    if (!identity.ok() || *identity.value != identityFor(installation)) {
        return QStringLiteral("The installation identity is missing or doesn't match Forge's record.");
    }
    return {};
}

QJsonObject RuntimeState::toJson() const
{
    QJsonArray list;
    for (qint64 pid : pids) {
        list.append(pid);
    }
    return {{QStringLiteral("running"), running()}, {QStringLiteral("pids"), list}, {QStringLiteral("launchedAt"), launchedAt}};
}

RuntimeState runtimeState(const Home &home, const Installation &installation)
{
    RuntimeState state;
    state.pids = Processes::runningExecutable(installation.executablePath(home));
    const Result<QJsonObject> record = readJson(QDir(home.runtimeDir()).filePath(installation.id + QStringLiteral(".json")));
    if (record.ok() && state.pids.contains(record.value->value(QStringLiteral("pid")).toInteger())) {
        state.launchedAt = record.value->value(QStringLiteral("launchedAt")).toString();
    }
    return state;
}

static QProcessEnvironment launchEnvironment(QStringList *removed)
{
    return Processes::scrubbed(QProcessEnvironment::systemEnvironment(), removed);
}

Result<QJsonObject> installationInfo(const Installation &installation, const Home &home, const QProcessEnvironment &extra)
{
    QProcess process;
    QProcessEnvironment env = launchEnvironment(nullptr);
    for (const QString &key : extra.keys()) {
        env.insert(key, extra.value(key));
    }
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(installation.root(home));
    process.start(installation.executablePath(home), {QStringLiteral("--installation-info")});
    if (!process.waitForStarted(15000) || !process.waitForFinished(30000)) {
        process.kill();
        return Result<QJsonObject>::fail(Errors::unavailable, QStringLiteral("The app didn't answer --installation-info."));
    }
    const QJsonDocument document = QJsonDocument::fromJson(process.readAllStandardOutput());
    if (!document.isObject()) {
        return Result<QJsonObject>::fail(Errors::integrity, QStringLiteral("The app's --installation-info answer isn't JSON."),
                                         QString::fromUtf8(process.readAllStandardError()).right(400));
    }
    return Result<QJsonObject>::ok(document.object());
}

Error checkProfileOwner(const Home &home, const QString &profile, bool claim)
{
    const QString root = QFileInfo(home.root()).canonicalFilePath();
    if (root.isEmpty() || !QDir::isAbsolutePath(profile) || QDir(profile).isRoot()) {
        return {Errors::integrity, QStringLiteral("Cannot resolve the Forge home or Stable profile.")};
    }
    const QString path = QDir(profile).filePath(QStringLiteral("forge-owner.json"));
    const QFileInfo file(path);
    if (file.isSymLink() || file.isJunction()) {
        return {Errors::integrity, QStringLiteral("The Stable ownership record cannot be a link.")};
    }
    if (!file.exists()) {
        if (!claim) {
            return {Errors::conflict, QStringLiteral("This profile has no Forge owner. Promote a verified build from its original Forge home.")};
        }
        QString error;
        if (!writeJson(path, {{QStringLiteral("format"), QStringLiteral("forge-owner/1")},
                              {QStringLiteral("home"), root}}, &error, true)) {
            return {Errors::storage, error};
        }
        return {};
    }
    const auto owner = readJson(path);
    if (!owner.ok() || owner.value->value(QStringLiteral("format")).toString() != QLatin1String("forge-owner/1")
        || owner.value->value(QStringLiteral("home")).toString() != root) {
        return {Errors::conflict, QStringLiteral("This Stable profile belongs to another Forge home or its ownership record is damaged."),
                QStringLiteral("Use the original Forge home or choose a separate Stable profile.")};
    }
    return {};
}

Result<LaunchResult> launch(const Home &home, Installation installation, const Registry &registry)
{
    if (installation.channel == channelStable) {
        const auto channels = registry.channels();
        if (!channels.ok()) return Result<LaunchResult>::fail(channels.error);
        if (channels.value->stable != installation.id) {
            return Result<LaunchResult>::fail(Errors::conflict, QStringLiteral("Only the active Stable can open this profile."),
                                              QStringLiteral("Use Roll back to this in Forge to switch versions."));
        }
    }
    if (installation.state != QLatin1String("ready")) {
        return Result<LaunchResult>::fail(Errors::conflict, QStringLiteral("%1 is marked broken: %2").arg(installation.label, installation.brokenReason));
    }
    const QString damaged = checkIntegrity(home, installation);
    if (!damaged.isEmpty()) {
        return Result<LaunchResult>::fail(Errors::integrity, damaged, QStringLiteral("Rebuild it, or remove it."));
    }
    const Result<QJsonObject> info = installationInfo(installation, home);
    if (!info.ok()) {
        return Result<LaunchResult>::fail(info.error);
    }
    const QJsonObject identity = info.value->value(QStringLiteral("identity")).toObject();
    if (identity.value(QStringLiteral("outcome")).toString() != QLatin1String("applied")
        || identity.value(QStringLiteral("installationId")).toString() != installation.id
        || identity.value(QStringLiteral("channel")).toString() != installation.channel) {
        return Result<LaunchResult>::fail(Errors::integrity,
                                          QStringLiteral("The app refused its installation identity: %1")
                                              .arg(identity.value(QStringLiteral("message")).toString(QStringLiteral("it reports another installation"))));
    }
    if (installation.channel == channelStable) {
        const Error owner = checkProfileOwner(home, identity.value(QStringLiteral("profileDirectory")).toString());
        if (owner.isError()) return Result<LaunchResult>::fail(owner);
    }
    // A candidate's profile must be exactly its own.
    if (installation.channel != channelStable
        && QDir::cleanPath(identity.value(QStringLiteral("profileDirectory")).toString()) != QDir::cleanPath(installation.profilePath)) {
        return Result<LaunchResult>::fail(Errors::integrity, QStringLiteral("The app would open a profile other than its own; not launching."));
    }

    LaunchResult result;
    result.installationInfo = *info.value;
    QProcess process;
    process.setProgram(installation.executablePath(home));
    process.setProcessEnvironment(launchEnvironment(&result.removedVariables));
    process.setWorkingDirectory(installation.root(home));
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    Processes::keepStandardHandlesPrivate();
    if (!process.startDetached(&result.pid)) {
        return Result<LaunchResult>::fail(Errors::unavailable, QStringLiteral("The app couldn't be started: %1").arg(process.errorString()));
    }
    installation.lastLaunchAt = nowIso();
    registry.save(installation);
    writeJson(QDir(home.runtimeDir()).filePath(installation.id + QStringLiteral(".json")),
              {{QStringLiteral("pid"), result.pid}, {QStringLiteral("launchedAt"), installation.lastLaunchAt},
               {QStringLiteral("executable"), installation.executablePath(home)}});
    return Result<LaunchResult>::ok(result);
}

Error stop(const Home &home, const Installation &installation, int graceMs)
{
    const RuntimeState state = runtimeState(home, installation);
    for (qint64 pid : state.pids) {
        if (!Processes::stop(pid, graceMs)) {
            return {Errors::unavailable, QStringLiteral("%1 (process %2) didn't stop.").arg(installation.label).arg(pid)};
        }
    }
    return {};
}

Error updateStableShortcut(const Home &home, const Installation *stable)
{
#if defined(Q_OS_MACOS)
    const QString link = QDir::home().filePath(QStringLiteral("Applications/Archivist.app"));
    const QFileInfo existing(link);
    if (existing.exists() && !existing.isSymLink()) {
        return {Errors::conflict, QStringLiteral("~/Applications/Archivist.app is a real app, not Forge's link; left alone.")};
    }
    QFile::remove(link);
    if (!stable) {
        return {};
    }
    QDir().mkpath(QFileInfo(link).absolutePath());
    if (!QFile::link(QDir(stable->root(home)).filePath(QStringLiteral("app/archivist-qt.app")), link)) {
        return {Errors::storage, QStringLiteral("Can't create ~/Applications/Archivist.app.")};
    }
    return {};
#elif defined(Q_OS_WIN)
    const QString programs = qEnvironmentVariable("APPDATA") + QStringLiteral("/Microsoft/Windows/Start Menu/Programs/Archivist.lnk");
    const QString desktop = QDir::home().filePath(QStringLiteral("Desktop/Archivist.lnk"));
    for (const QString &shortcut : {programs, desktop}) {
        QFile::remove(shortcut);
        if (!stable) {
            continue;
        }
        // WScript.Shell through PowerShell, hidden; the target is the exact
        // versioned executable, so an upgrade never overwrites a running one.
        const QString script = QStringLiteral("$s=(New-Object -ComObject WScript.Shell).CreateShortcut('%1');$s.TargetPath='%2';$s.WorkingDirectory='%3';$s.Description='Archivist (Stable)';$s.Save()")
                                   .arg(QDir::toNativeSeparators(shortcut), QDir::toNativeSeparators(stable->executablePath(home)),
                                        QDir::toNativeSeparators(QFileInfo(stable->executablePath(home)).absolutePath()));
        QProcess ps;
        ps.start(QStringLiteral("powershell.exe"), {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-WindowStyle"),
                                                    QStringLiteral("Hidden"), QStringLiteral("-Command"), script});
        ps.waitForFinished(20000);
    }
    return {};
#else
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    const QString applications = QDir(xdg.isEmpty() ? QDir::home().filePath(QStringLiteral(".local/share")) : xdg).filePath(QStringLiteral("applications"));
    const QString entry = QDir(applications).filePath(QStringLiteral("archivist-stable.desktop"));
    if (!stable) {
        QFile::remove(entry);
        return {};
    }
    QDir().mkpath(applications);
    const QString icon = QDir(stable->root(home)).filePath(QStringLiteral("app/share/archivist/icon.png"));
    const QByteArray text = QStringLiteral("[Desktop Entry]\nType=Application\nName=Archivist\nComment=Archivist (Stable, managed by Forge)\nExec=\"%1\"\nPath=%2\n%3Terminal=false\nCategories=Office;\n")
                                .arg(stable->executablePath(home), stable->root(home),
                                     QFileInfo::exists(icon) ? QStringLiteral("Icon=%1\n").arg(icon) : QString())
                                .toUtf8();
    QString error;
    if (!writeText(entry, text, &error)) {
        return {Errors::storage, error};
    }
    QFile::setPermissions(entry, QFile::permissions(entry) | QFileDevice::ExeOwner);
    return {};
#endif
}
} // namespace Forge
