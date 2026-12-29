// Promotion, rollback, recovery and data import (FORGE.md#promotion).
//
// Every step is recorded in the operation before it runs, so an interrupted
// promotion (Forge or the computer stopped) is found on the next start and
// finished or undone by a recovery operation. Stable's profile is only ever
// changed while Stable is stopped, Forge holds the Stable lock, and a
// maintenance marker in the profile keeps guarded builds from opening it.

#include "forge_backup.h"
#include "forge_install.h"
#include "forge_jobs.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QThread>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QDirIterator>

#include <memory>

namespace Forge
{
namespace
{
struct StableLock
{
    std::unique_ptr<QLockFile> lock;
    bool acquire(const Home &home)
    {
        lock = std::make_unique<QLockFile>(QDir(home.locksDir()).filePath(QStringLiteral("stable.lock")));
        lock->setStaleLockTime(0);
        return lock->tryLock(2000);
    }
};

struct ProfileLock
{
    std::unique_ptr<QLockFile> gate;
    bool createdOwner = false;

    Error acquire(const Home &home, const QString &profile, bool recovering = false)
    {
        if (!QDir::isAbsolutePath(profile) || !QDir().mkpath(profile)) {
            return {Errors::storage, QStringLiteral("Cannot prepare the Stable profile.")};
        }
        const QDir dir(profile);
        gate = std::make_unique<QLockFile>(dir.filePath(QStringLiteral("forge-profile.lock")));
        gate->setStaleLockTime(0);
        if (!gate->tryLock()) {
            return {Errors::conflict, QStringLiteral("Another process is opening or changing this profile.")};
        }
        if (!recovering && QFileInfo::exists(dir.filePath(QStringLiteral("forge-maintenance.json")))) {
            const auto marker = readJson(dir.filePath(QStringLiteral("forge-maintenance.json")));
            const qint64 pid = marker.ok() ? marker.value->value(QStringLiteral("pid")).toInteger() : 0;
            if (pid <= 0 || Processes::alive(pid)) {
                return {Errors::conflict, QStringLiteral("This profile is under maintenance. Check Forge for pending recovery.")};
            }
        }
        const auto writers = dir.entryList({QStringLiteral("forge-writer-*.lock")}, QDir::Files);
        for (const QString &name : writers) {
            QLockFile writer(dir.filePath(name));
            writer.setStaleLockTime(0);
            if (!writer.tryLock()) {
                return {Errors::conflict, QStringLiteral("Quit all Archivist instances using this profile before continuing.")};
            }
        }
        QStringList damaged;
        const auto builds = Registry(home).installations(&damaged);
        if (!damaged.isEmpty()) {
            return {Errors::integrity, QStringLiteral("Repair the installation registry before changing Stable.")};
        }
        for (const Installation &build : builds) {
            if ((build.profilePath.isEmpty() || Home::pathsOverlap(profile, build.profilePath))
                && runtimeState(home, build).running()) {
                return {Errors::conflict, QStringLiteral("%1 is still using this profile. Quit it and retry.").arg(build.label)};
            }
        }
        QDirIterator entries(profile, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                             QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const QFileInfo entry = entries.nextFileInfo();
            if (!entry.isSymLink() && !entry.isJunction()) continue;
            const QString relative = dir.relativeFilePath(entry.filePath());
            if (excludedFromBackup(relative) && entry.fileName() != QLatin1String("archivist.db")) continue;
            return {Errors::conflict, QStringLiteral("Cannot safely back up the linked profile entry %1.").arg(relative),
                    QStringLiteral("Use regular files and directories for Stable data before retrying.")};
        }
        createdOwner = !dir.exists(QStringLiteral("forge-owner.json"));
        return checkProfileOwner(home, profile, true);
    }
};

// Where an installation keeps its data, from the app itself.
Result<ProfileLocation> profileOf(const Home &home, const Installation &installation)
{
    const Result<QJsonObject> info = installationInfo(installation, home);
    if (!info.ok()) {
        return Result<ProfileLocation>::fail(info.error);
    }
    const QJsonObject identity = info.value->value(QStringLiteral("identity")).toObject();
    if (identity.value(QStringLiteral("outcome")).toString() != QLatin1String("applied")) {
        return Result<ProfileLocation>::fail(Errors::conflict, identity.value(QStringLiteral("message")).toString());
    }
    ProfileLocation location;
    location.dataDirectory = info.value->value(QStringLiteral("profilesRoot")).toString();
    if (location.dataDirectory.isEmpty()) {
        location.dataDirectory = identity.value(QStringLiteral("profileDirectory")).toString();
    }
    const QString settings = info.value->value(QStringLiteral("settingsFile")).toString();
    // Settings inside the profile folder are in the folder backup already.
    if (!settings.isEmpty() && !QDir::cleanPath(settings).startsWith(QDir::cleanPath(location.dataDirectory) + QLatin1Char('/'))) {
        location.settingsFile = settings;
    }
    if (!QDir::isAbsolutePath(location.dataDirectory) || QDir(location.dataDirectory).isRoot()) {
        return Result<ProfileLocation>::fail(Errors::integrity, QStringLiteral("The app didn't say where its profile is."));
    }
    return Result<ProfileLocation>::ok(location);
}

bool writeMarker(const QString &profile, const QString &operation, const QString &what, bool persistent = false, const QString &migrationBuild = {})
{
    QDir().mkpath(profile);
    return writeJson(QDir(profile).filePath(QStringLiteral("forge-maintenance.json")),
                     {{QStringLiteral("pid"), persistent ? qint64(0) : QCoreApplication::applicationPid()}, {QStringLiteral("operation"), what},
                      {QStringLiteral("forgeOperation"), operation}, {QStringLiteral("migrationBuild"), migrationBuild}, {QStringLiteral("startedAt"), nowIso()}});
}

void removeMarker(const QString &profile)
{
    QFile::remove(QDir(profile).filePath(QStringLiteral("forge-maintenance.json")));
}

// `--upgrade-database` with the installation's own identity, or a test
// profile (a trial copy) when `profile` is set.
Result<QJsonObject> upgradeDatabases(const Home &home, const Installation &installation, const QString &profile, QByteArray *output,
                                     const QString &operation)
{
    QProcess process;
    QProcessEnvironment env = Processes::scrubbed(QProcessEnvironment::systemEnvironment());
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    // The profile carries Forge's maintenance marker while it migrates it;
    // this tells the app that this run is Forge's own.
    env.insert(QStringLiteral("ARCHIVIST_FORGE_MAINTENANCE"), operation);
    if (!profile.isEmpty()) {
        env.insert(QStringLiteral("ARCHIVIST_PROFILE_DIR"), profile);
    }
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(installation.root(home));
    process.start(installation.executablePath(home), {QStringLiteral("--upgrade-database")});
    if (!process.waitForStarted(15000) || !process.waitForFinished(30 * 60000)) {
        process.kill();
        return Result<QJsonObject>::fail(Errors::unavailable, QStringLiteral("The migration didn't finish."));
    }
    const QByteArray out = process.readAllStandardOutput();
    if (output) {
        *output = out + process.readAllStandardError();
    }
    const QJsonObject result = QJsonDocument::fromJson(out).object();
    if (result.isEmpty() || (result.value(QStringLiteral("ok")).toBool() && (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0))) {
        return Result<QJsonObject>::fail(Errors::integrity, QStringLiteral("The app gave no migration report (exit %1).").arg(process.exitCode()));
    }
    return Result<QJsonObject>::ok(result);
}

QString migrationProblem(const QJsonObject &report, int expected)
{
    if (!report.value(QStringLiteral("ok")).toBool()) {
        for (const QJsonValue &v : report.value(QStringLiteral("databases")).toArray()) {
            const QJsonObject db = v.toObject();
            if (!db.value(QStringLiteral("ok")).toBool()) {
                return QStringLiteral("%1: %2").arg(QFileInfo(db.value(QStringLiteral("path")).toString()).fileName(), db.value(QStringLiteral("error")).toString());
            }
        }
        return QStringLiteral("the migration failed");
    }
    if (report.value(QStringLiteral("databases")).toArray().isEmpty()) {
        return QStringLiteral("No databases were reported.");
    }
    for (const QJsonValue &v : report.value(QStringLiteral("databases")).toArray()) {
        const QJsonObject db = v.toObject();
        if (!db.value(QStringLiteral("ok")).toBool() || db.value(QStringLiteral("to")).toInt() != expected) {
            return QStringLiteral("%1 ended at schema %2, not %3").arg(db.value(QStringLiteral("path")).toString()).arg(db.value(QStringLiteral("to")).toInt()).arg(expected);
        }
        const QString health = Sqlite::check(db.value(QStringLiteral("path")).toString());
        if (!health.isEmpty()) {
            return QStringLiteral("%1 failed its integrity check: %2").arg(db.value(QStringLiteral("path")).toString(), health);
        }
    }
    return {};
}

// An approval a person gave for exactly this request, used once.
Error consumeApproval(const Home &home, const QString &approvalId, const QString &kind, const QString &key, const QString &value, const QString &operation)
{
    Approvals approvals(home);
    Result<Approval> approval = approvals.load(approvalId);
    if (!approval.ok()) {
        return {Errors::approvalRequired, QStringLiteral("This needs a person's approval, and none was found."), QStringLiteral("Approve it in Forge.")};
    }
    if (approval.value->state != QLatin1String("approved") || approval.value->kind != kind
        || approval.value->request.value(key).toString() != value || approval.value->decidedBy.isEmpty()) {
        return {Errors::approvalRequired, QStringLiteral("The approval doesn't cover this request (it was %1).").arg(approval.value->state)};
    }
    approval.value->state = QStringLiteral("used");
    approval.value->operation = operation;
    QString error;
    if (!approvals.save(*approval.value, &error)) {
        return {Errors::storage, error};
    }
    return {};
}

// Confirms an installation comes up: its identity resolves to its own
// profile and, when asked, the app stays running for a few seconds.
Error confirmStarts(const Home &home, const Installation &installation, bool launchIt, const Registry &registry)
{
    const Result<QJsonObject> info = installationInfo(installation, home);
    if (!info.ok()) {
        return info.error;
    }
    if (info.value->value(QStringLiteral("identity")).toObject().value(QStringLiteral("outcome")).toString() != QLatin1String("applied")) {
        return {Errors::integrity, QStringLiteral("The new Stable refused its identity.")};
    }
    if (!launchIt) {
        return {};
    }
    const Result<LaunchResult> launched = launch(home, installation, registry);
    if (!launched.ok()) {
        return launched.error;
    }
    for (int waited = 0; waited < 8000; waited += 250) {
        QThread::msleep(250);
        if (!Processes::alive(launched.value->pid)) {
            return {Errors::verificationFailed, QStringLiteral("The new Stable exited %1 s after starting.").arg(waited / 1000.0, 0, 'f', 1),
                    QStringLiteral("Forge rolls back to the previous Stable.")};
        }
    }
    return {};
}
} // namespace

// ---- Promote ----------------------------------------------------------------

int Worker::runPromote()
{
    Registry registry(m_home);
    Backups backups(m_home);
    const QString candidateId = m_operation.request.value(QStringLiteral("candidate")).toString();

    startStage(QStringLiteral("validate"));
    Result<Installation> candidate = registry.installation(candidateId);
    if (!candidate.ok()) {
        fail(candidate.error);
        return finish();
    }
    if (candidate.value->channel == channelStable) {
        fail({Errors::invalidArgument, QStringLiteral("%1 is already a Stable installation.").arg(candidateId)});
        return finish();
    }
    const QString damaged = checkIntegrity(m_home, *candidate.value);
    if (!damaged.isEmpty()) {
        fail({Errors::integrity, damaged, QStringLiteral("Only the exact artifact that was verified can be promoted.")});
        return finish();
    }
    const QString expected = m_operation.request.value(QStringLiteral("artifactSha256")).toString();
    if (candidate.value->verificationStatus != QLatin1String("passed") || candidate.value->verifiedArtifactSha256 != candidate.value->artifactSha256
        || (!expected.isEmpty() && expected != candidate.value->artifactSha256)) {
        fail({Errors::verificationFailed, QStringLiteral("%1 hasn't passed verification of this exact artifact.").arg(candidate.value->label),
              QStringLiteral("Verify it, then promote.")});
        return finish();
    }
    const Error approval = consumeApproval(m_home, m_operation.request.value(QStringLiteral("approval")).toString(), QStringLiteral("promote"),
                                           QStringLiteral("candidate"), candidateId, m_operation.id);
    if (approval.isError()) {
        fail(approval);
        return finish();
    }
    StableLock stableLock;
    if (!stableLock.acquire(m_home)) {
        fail({Errors::conflict, QStringLiteral("Another promotion or rollback is running.")});
        return finish();
    }
    const Result<Registry::Channels> channels = registry.channels();
    if (!channels.ok()) {
        fail(channels.error);
        return finish();
    }
    Registry::Channels state = *channels.value;
    std::optional<Installation> previous;
    if (!state.stable.isEmpty()) {
        Result<Installation> current = registry.installation(state.stable);
        if (!current.ok()) {
            fail(current.error);
            return finish();
        }
        previous = *current.value;
    }
    m_operation.result.insert(QStringLiteral("previousStable"), previous ? previous->id : QString());
    finishStage(QStringLiteral("validate"), QStringLiteral("done"), candidate.value->artifactSha256.left(12));

    // Install: the verified artifact, copied byte for byte and re-hashed.
    startStage(QStringLiteral("install"));
    const QString staging = QDir(m_home.installsDir()).filePath(QStringLiteral(".staging-") + m_operation.id);
    removeManaged(m_home, m_home.installsDir(), staging);
    QString copyError;
    if (!copyTree(QDir(candidate.value->root(m_home)).filePath(QStringLiteral("app")), QDir(staging).filePath(QStringLiteral("app")), &copyError)
        || !copyTree(QDir(candidate.value->root(m_home)).filePath(QStringLiteral("kit")), QDir(staging).filePath(QStringLiteral("kit")), &copyError)) {
        removeManaged(m_home, m_home.installsDir(), staging);
        fail({Errors::storage, QStringLiteral("Copying the artifact failed: %1").arg(copyError), QStringLiteral("Free some space and retry.")});
        return finish();
    }
    const Result<QJsonObject> candidateManifest = readJson(QDir(candidate.value->root(m_home)).filePath(manifestFileName));
    QJsonObject manifest = candidateManifest.ok() ? *candidateManifest.value : QJsonObject();
    manifest.insert(QStringLiteral("promotedFrom"), QJsonObject{{QStringLiteral("installation"), candidate.value->id},
                                                                {QStringLiteral("verification"), candidate.value->latestVerification},
                                                                {QStringLiteral("operation"), m_operation.id}});
    InstallRequest request;
    request.stagingDirectory = staging;
    request.channel = channelStable;
    request.label = candidate.value->label;
    request.buildOperation = candidate.value->buildOperation;
    request.promotedFrom = candidate.value->id;
    request.manifest = manifest;
    if (previous) {
        request.profileMode = previous->profileMode;
        request.profilePath = previous->profileMode == QLatin1String("directory") ? previous->profilePath : QString();
    }
    Result<Installation> promoted = install(m_home, request, m_settings);
    if (!promoted.ok() || promoted.value->artifactSha256 != candidate.value->artifactSha256) {
        if (promoted.ok()) {
            removeManaged(m_home, m_home.installsDir(), promoted.value->root(m_home));
            registry.forget(promoted.value->id);
        }
        removeManaged(m_home, m_home.installsDir(), staging);
        fail(promoted.ok() ? Error{Errors::integrity, QStringLiteral("The copied artifact doesn't match the verified one; not promoting.")} : promoted.error);
        return finish();
    }
    // The verification belongs to the artifact, which is unchanged.
    promoted.value->verificationStatus = QStringLiteral("passed");
    promoted.value->latestVerification = candidate.value->latestVerification;
    promoted.value->verifiedArtifactSha256 = candidate.value->artifactSha256;
    auto discard = qScopeGuard([&] {
        if (registry.forget(promoted.value->id)) {
            removeManaged(m_home, m_home.installsDir(), promoted.value->root(m_home));
        }
    });
    QString saveError;
    if (!registry.save(*promoted.value, &saveError)) {
        fail({Errors::storage, saveError});
        return finish();
    }
    m_operation.installation = promoted.value->id;
    m_operation.result.insert(QStringLiteral("newStable"), promoted.value->id);
    save();
    finishStage(QStringLiteral("install"), QStringLiteral("done"), promoted.value->id);

    // Quiesce: Stable stopped, its profile marked as being upgraded.
    startStage(QStringLiteral("quiesce"));
    ProfileLocation profile;
    if (previous) {
        if (runtimeState(m_home, *previous).running()) {
            if (!m_operation.request.value(QStringLiteral("stopStable")).toBool()) {
                fail({Errors::conflict, QStringLiteral("Stable is running."), QStringLiteral("Quit it, or let Forge stop it.")});
                return finish();
            }
            const Error stopped = stop(m_home, *previous);
            if (stopped.isError()) {
                fail(stopped);
                return finish();
            }
        }
    }
    // Resolve the proposed Stable identity even on first adoption. Preview
    // runs with a different profile and cannot tell us the system path.
    const auto location = profileOf(m_home, *promoted.value);
    if (!location.ok()) {
        fail(location.error);
        return finish();
    }
    profile = *location.value;
    if (previous) {
        const auto old = profileOf(m_home, *previous);
        if (!old.ok() || old.value->dataDirectory != profile.dataDirectory) {
            fail({Errors::conflict, QStringLiteral("Stable's profile could not be matched to the new installation.")});
            return finish();
        }
    }
    m_operation.result.insert(QStringLiteral("profile"), profile.dataDirectory);
    if (!m_operations.save(m_operation)) {
        fail({Errors::storage, QStringLiteral("Cannot journal the profile before promotion.")});
        return finish();
    }
    ProfileLock access;
    const QString ownerPath = QDir(profile.dataDirectory).filePath(QStringLiteral("forge-owner.json"));
    if (const Error busy = access.acquire(m_home, profile.dataDirectory); busy.isError()) {
        fail(busy);
        return finish();
    }
    const bool firstClaim = !previous && access.createdOwner;
    auto releaseUnactivated = qScopeGuard([&] {
        if (firstClaim && !QFileInfo::exists(QDir(profile.dataDirectory).filePath(QStringLiteral("forge-maintenance.json")))) {
            QFile::remove(ownerPath);
        }
    });
    if (!writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("upgrading"), true, promoted.value->id)) {
        fail({Errors::storage, QStringLiteral("Cannot lock the Stable profile for maintenance.")});
        return finish();
    }
    finishStage(QStringLiteral("quiesce"));

    auto releaseMarker = [&]() {
        if (!profile.dataDirectory.isEmpty()) {
            removeMarker(profile.dataDirectory);
        }
    };

    // Backup: a recoverable, consistent copy of everything in the profile.
    startStage(QStringLiteral("backup"));
    std::optional<BackupManifest> backup;
    QDirIterator databases(profile.dataDirectory, {QStringLiteral("archivist.db")}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    const bool hasData = databases.hasNext();
    if (hasData) {
        const Result<BackupManifest> made = backups.create(profile, QStringLiteral("Before promoting %1").arg(candidate.value->label), previous ? previous->id : QString());
        if (!made.ok()) {
            releaseMarker();
            fail(made.error);
            return finish();
        }
        backup = *made.value;
        m_operation.result.insert(QStringLiteral("backup"), backup->id);
        save();
        finishStage(QStringLiteral("backup"), QStringLiteral("done"),
                    QStringLiteral("%1 files, schema %2, %3 MB").arg(backup->files.size()).arg(backup->schema).arg(backup->bytes() / 1048576.0, 0, 'f', 1));
    } else {
        finishStage(QStringLiteral("backup"), QStringLiteral("skipped"), QStringLiteral("no Stable data yet"));
    }

    // Trial: migrate a private copy with the candidate before touching the
    // real profile.
    startStage(QStringLiteral("trial"));
    if (backup) {
        const QString trial = backups.folder(backup->id) + QStringLiteral("-trial");
        const Error copied = backups.materialize(*backup, trial);
        QByteArray output;
        const Result<QJsonObject> report = copied.isError() ? Result<QJsonObject>::fail(copied) : upgradeDatabases(m_home, *candidate.value, trial, &output, m_operation.id);
        log(QString::fromUtf8(output));
        const QString problem = report.ok() ? migrationProblem(*report.value, candidate.value->latestSchema) : report.error.message;
        removeManaged(m_home, m_home.backupsDir(), trial);
        if (!problem.isEmpty()) {
            releaseMarker();
            fail({Errors::verificationFailed, QStringLiteral("The candidate couldn't migrate a copy of Stable's data: %1").arg(problem),
                  QStringLiteral("Nothing changed. Stable still runs the previous build with its data as it was.")});
            return finish();
        }
        finishStage(QStringLiteral("trial"), QStringLiteral("done"),
                    QStringLiteral("schema %1 → %2 on a copy").arg(backup->schema).arg(candidate.value->latestSchema));
    } else {
        finishStage(QStringLiteral("trial"), QStringLiteral("skipped"), QStringLiteral("nothing to migrate"));
    }

    auto recoveryRequired = [&](const Error &error) {
        discard.dismiss();
        fail({error.category, QStringLiteral("Stable recovery incomplete: %1").arg(error.message),
              QStringLiteral("Keep Stable closed. Resolve the error and retry recovery in Forge.")});
        m_operation.state = opInterrupted;
        m_operation.result.insert(QStringLiteral("rolledBack"), false);
        return finish();
    };
    auto restorePrevious = [&]() -> Error {
        if (backup) {
            log(QStringLiteral("Restoring Stable's data from %1").arg(backup->id));
            const auto partial = backups.create(profile, QStringLiteral("State left by a failed promotion"), promoted.value->id);
            if (!partial.ok()) {
                return partial.error;
            }
            return backups.restore(*backup, profile);
        }
        return {};
    };

    // Migrate the real profile while nothing else can open it.
    startStage(QStringLiteral("migrate"));
    if (hasData) {
        if (!m_operations.save(m_operation)) {
            releaseMarker();
            fail({Errors::storage, QStringLiteral("Cannot journal the backup before migration.")});
            return finish();
        }
        QByteArray output;
        const Result<QJsonObject> report = upgradeDatabases(m_home, *promoted.value, {}, &output, m_operation.id);
        log(QString::fromUtf8(output));
        const QString problem = report.ok() ? migrationProblem(*report.value, promoted.value->latestSchema) : report.error.message;
        if (!problem.isEmpty()) {
            const Error restored = restorePrevious();
            if (restored.isError()) {
                return recoveryRequired(restored);
            }
            releaseMarker();
            fail({Errors::verificationFailed, QStringLiteral("Migrating Stable's data failed: %1").arg(problem),
                  QStringLiteral("Stable's data was restored from the backup; the previous build is still Stable.")});
            return finish();
        }
        finishStage(QStringLiteral("migrate"), QStringLiteral("done"), QStringLiteral("schema %1").arg(promoted.value->latestSchema));
    } else {
        finishStage(QStringLiteral("migrate"), QStringLiteral("skipped"), QStringLiteral("no data yet"));
    }

    // Activate: one atomic write of the channel record.
    startStage(QStringLiteral("activate"));
    const auto original = state;
    state.history.prepend({promoted.value->id, nowIso(), m_operation.id, backup ? backup->id : QString()});
    if (previous) {
        state.lastKnownGood = previous->id;
    }
    state.stable = promoted.value->id;
    QString error;
    if (!registry.saveChannels(state, &error)) {
        const Error restored = restorePrevious();
        if (restored.isError()) {
            return recoveryRequired(restored);
        }
        releaseMarker();
        fail({Errors::storage, error});
        return finish();
    }
    if (m_settings.desktopShortcut) {
        const Error shortcut = updateStableShortcut(m_home, &*promoted.value);
        if (shortcut.isError()) {
            log(shortcut.message);
        }
    }
    releaseUnactivated.dismiss();
    releaseMarker();
    access.gate.reset();
    finishStage(QStringLiteral("activate"));

    // Confirm: the new Stable resolves its identity, and starts when asked.
    startStage(QStringLiteral("confirm"));
    const Error started = confirmStarts(m_home, *promoted.value, m_operation.request.value(QStringLiteral("launch")).toBool(false), registry);
    if (started.isError()) {
        // Roll back automatically: the previous Stable with its data.
        m_operation.result.insert(QStringLiteral("undoActivation"), true);
        save();
        const Error stopped = stop(m_home, *promoted.value, 3000);
        if (stopped.isError()) {
            return recoveryRequired(stopped);
        }
        if (const Error busy = access.acquire(m_home, profile.dataDirectory); busy.isError()) {
            return recoveryRequired(busy);
        }
        if (!writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("rolling back"), true)) {
            return recoveryRequired({Errors::storage, QStringLiteral("Cannot lock the profile for rollback.")});
        }
        if (!registry.saveChannels(original, &error)) {
            return recoveryRequired({Errors::storage, error});
        }
        const Error restored = restorePrevious();
        if (restored.isError()) {
            return recoveryRequired(restored);
        }
        if (m_settings.desktopShortcut) {
            const Error shortcut = updateStableShortcut(m_home, previous ? &*previous : nullptr);
            if (shortcut.isError()) log(shortcut.message);
        }
        releaseMarker();
        if (firstClaim) QFile::remove(ownerPath);
        fail({started.category, started.message, previous ? QStringLiteral("Forge restored the previous Stable and its data.")
                                                          : QStringLiteral("Forge undid the first activation.")});
        m_operation.result.insert(QStringLiteral("rolledBack"), true);
        return finish();
    }
    discard.dismiss();
    finishStage(QStringLiteral("confirm"));
    m_operation.summary = QStringLiteral("Promoted %1 to Stable").arg(candidate.value->label);
    return finish();
}

// ---- Rollback and recovery ------------------------------------------------

int Worker::runRollback()
{
    Registry registry(m_home);
    Backups backups(m_home);
    const bool recovery = m_operation.kind == QLatin1String("recover");

    startStage(QStringLiteral("validate"));
    StableLock stableLock;
    if (!stableLock.acquire(m_home)) {
        fail({Errors::conflict, QStringLiteral("Another promotion or rollback is running.")});
        return finish();
    }
    Result<Registry::Channels> channels = registry.channels();
    if (!channels.ok()) {
        fail(channels.error);
        return finish();
    }
    Registry::Channels state = *channels.value;

    if (recovery) {
        const Error approval = consumeApproval(m_home, m_operation.request.value(QStringLiteral("approval")).toString(),
                                               QStringLiteral("recover"), QStringLiteral("operation"),
                                               m_operation.request.value(QStringLiteral("operation")).toString(), m_operation.id);
        if (approval.isError()) {
            fail(approval);
            return finish();
        }
        Operations operations(m_home);
        Result<Operation> interrupted = operations.load(m_operation.request.value(QStringLiteral("operation")).toString());
        if (!interrupted.ok() || (interrupted.value->kind != QLatin1String("promote")
                                  && !interrupted.value->result.value(QStringLiteral("recoveryArmed")).toBool())) {
            fail({Errors::notFound, QStringLiteral("There is no interrupted change to recover.")});
            return finish();
        }
        operations.settleIfStale(*interrupted.value);
        if (interrupted.value->state != opInterrupted || interrupted.value->result.contains(QStringLiteral("recoveredBy"))) {
            fail({Errors::conflict, QStringLiteral("This operation does not need recovery.")});
            return finish();
        }
        const QString profile = interrupted.value->result.value(QStringLiteral("profile")).toString();
        const QString backupId = interrupted.value->result.value(QStringLiteral("backup")).toString();
        const QString newStable = interrupted.value->result.value(QStringLiteral("newStable")).toString();
        const QString oldId = interrupted.value->result.value(QStringLiteral("previousStable")).toString();
        const bool undo = interrupted.value->result.value(QStringLiteral("undoActivation")).toBool();
        if (!profile.isEmpty() && state.stable != oldId && state.stable != newStable) {
            fail({Errors::conflict, QStringLiteral("Stable has changed since the interruption.")});
            return finish();
        }
        for (const QString &id : {oldId, newStable}) {
            if (id.isEmpty()) continue;
            const auto build = registry.installation(id);
            if (build.ok() && runtimeState(m_home, *build.value).running()) {
                fail({Errors::conflict, QStringLiteral("Quit Stable before recovery.")});
                return finish();
            }
        }
        const Stage *migrate = interrupted.value->stage(QStringLiteral("migrate"));
        const bool activated = !undo && !newStable.isEmpty() && state.stable == newStable;
        const bool migrationStarted = interrupted.value->result.value(QStringLiteral("recoveryArmed")).toBool()
                                      || (migrate && migrate->state != QLatin1String("pending"));
        finishStage(QStringLiteral("validate"), QStringLiteral("done"),
                    activated ? QStringLiteral("it had activated the new Stable") : QStringLiteral("it stopped before activation"));
        startStage(QStringLiteral("restore"));
        QString outcome;
        ProfileLock access;
        if (!profile.isEmpty()) {
            if (const Error busy = access.acquire(m_home, profile, true); busy.isError()) {
                fail(busy);
                return finish();
            }
            const QString path = QDir(profile).filePath(QStringLiteral("forge-maintenance.json"));
            if (QFileInfo::exists(path)) {
                const auto marker = readJson(path);
                if (!marker.ok() || marker.value->value(QStringLiteral("forgeOperation")).toString() != interrupted.value->id) {
                    fail({Errors::conflict, QStringLiteral("Another operation owns this profile.")});
                    return finish();
                }
            }
            if (!writeMarker(profile, interrupted.value->id, QStringLiteral("recovering"), true)) {
                fail({Errors::storage, QStringLiteral("Cannot lock the profile for recovery.")});
                return finish();
            }
        }
        if (undo && state.stable == newStable) {
            state.stable = oldId;
            state.lastKnownGood = oldId;
            QString error;
            if (!registry.saveChannels(state, &error)) {
                fail({Errors::storage, error});
                return finish();
            }
        }
        if (activated) {
            outcome = QStringLiteral("The new Stable was already active; the profile was released.");
        } else if (migrationStarted && !backupId.isEmpty()) {
            const Result<BackupManifest> backup = backups.load(backupId);
            if (!backup.ok()) {
                fail({Errors::integrity, QStringLiteral("Cannot load backup %1. Keep Stable closed.").arg(backupId)});
                return finish();
            }
            ProfileLocation location{profile, backup.value->settingsKind == QLatin1String("file") ? backup.value->settingsFile : QString()};
            const auto kept = backups.create(location, QStringLiteral("State left by an interrupted change"), newStable);
            if (!kept.ok()) {
                fail(kept.error);
                return finish();
            }
            const Error restored = backups.restore(*backup.value, location);
            if (restored.isError()) {
                fail(restored);
                return finish();
            }
            outcome = QStringLiteral("Stable's data was restored from %1, taken before this change.").arg(backupId);
        } else {
            outcome = QStringLiteral("The operation stopped before it changed Stable's data.");
        }
        if (interrupted.value->kind == QLatin1String("promote") && !newStable.isEmpty() && state.stable != newStable) {
            // The half-installed copy is not Stable; keep it out of the way.
            Result<Installation> orphan = registry.installation(newStable);
            if (orphan.ok()) {
                orphan.value->state = QStringLiteral("broken");
                orphan.value->brokenReason = QStringLiteral("Left by an interrupted promotion.");
                registry.save(*orphan.value);
            }
        }
        if (undo && m_settings.desktopShortcut) {
            const auto old = registry.installation(oldId);
            updateStableShortcut(m_home, old.ok() ? &*old.value : nullptr);
        }
        interrupted.value->result.insert(QStringLiteral("recoveredBy"), m_operation.id);
        if (!operations.save(*interrupted.value)) {
            fail({Errors::storage, QStringLiteral("Could not record recovery.")});
            return finish();
        }
        if (!profile.isEmpty()) {
            removeMarker(profile);
        }
        m_operation.summary = outcome;
        m_operation.result.insert(QStringLiteral("outcome"), outcome);
        finishStage(QStringLiteral("restore"), QStringLiteral("done"), outcome);
        return finish();
    }

    const QString targetId = m_operation.request.value(QStringLiteral("target")).toString();
    Result<Installation> target = registry.installation(targetId);
    if (!target.ok()) {
        fail(target.error);
        return finish();
    }
    if (target.value->channel != channelStable) {
        fail({Errors::invalidArgument, QStringLiteral("Roll back to a previous Stable installation; %1 is %2.").arg(target.value->label, target.value->channel)});
        return finish();
    }
    const QString damaged = checkIntegrity(m_home, *target.value);
    if (!damaged.isEmpty()) {
        fail({Errors::integrity, damaged});
        return finish();
    }
    const Error approval = consumeApproval(m_home, m_operation.request.value(QStringLiteral("approval")).toString(), QStringLiteral("rollback"),
                                           QStringLiteral("target"), targetId, m_operation.id);
    if (approval.isError()) {
        fail(approval);
        return finish();
    }
    std::optional<Installation> current;
    if (!state.stable.isEmpty()) {
        Result<Installation> found = registry.installation(state.stable);
        if (!found.ok()) {
            fail(found.error);
            return finish();
        }
        current = *found.value;
    }
    finishStage(QStringLiteral("validate"));

    startStage(QStringLiteral("quiesce"));
    if (current && runtimeState(m_home, *current).running()) {
        if (!m_operation.request.value(QStringLiteral("stopStable")).toBool()) {
            fail({Errors::conflict, QStringLiteral("Stable is running."), QStringLiteral("Quit it, or let Forge stop it.")});
            return finish();
        }
        const Error stopped = stop(m_home, *current);
        if (stopped.isError()) {
            fail(stopped);
            return finish();
        }
    }
    const Result<ProfileLocation> location = profileOf(m_home, *target.value);
    if (!location.ok()) {
        fail(location.error);
        return finish();
    }
    const ProfileLocation profile = *location.value;
    ProfileLock access;
    if (const Error busy = access.acquire(m_home, profile.dataDirectory); busy.isError()) {
        fail(busy);
        return finish();
    }
    if (!writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("rolling back"))) {
        fail({Errors::storage, QStringLiteral("Cannot lock the profile for rollback.")});
        return finish();
    }
    finishStage(QStringLiteral("quiesce"));

    startStage(QStringLiteral("preserve"));
    std::optional<BackupManifest> newer;
    QDirIterator databases(profile.dataDirectory, {QStringLiteral("archivist.db")}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    if (databases.hasNext()) {
        const Result<BackupManifest> kept = backups.create(profile, QStringLiteral("Data kept before rolling back to %1").arg(target.value->label),
                                                           current ? current->id : QString());
        if (!kept.ok()) {
            removeMarker(profile.dataDirectory);
            fail(kept.error);
            return finish();
        }
        newer = *kept.value;
        m_operation.result.insert(QStringLiteral("preservedBackup"), newer->id);
        finishStage(QStringLiteral("preserve"), QStringLiteral("done"), newer->id);
    } else {
        finishStage(QStringLiteral("preserve"), QStringLiteral("skipped"), QStringLiteral("no data"));
    }

    const int schemaNow = newer ? newer->highestProfileSchema() : 0;
    if (schemaNow < 0) {
        removeMarker(profile.dataDirectory);
        fail({Errors::integrity, QStringLiteral("Could not determine the schema of every profile database. Stable was left unchanged.")});
        return finish();
    }
    const bool compatible = schemaNow <= target.value->latestSchema;
    startStage(QStringLiteral("restore"));
    if (compatible) {
        finishStage(QStringLiteral("restore"), QStringLiteral("skipped"),
                    QStringLiteral("today's data (schema %1) works with this build (up to %2)").arg(schemaNow).arg(target.value->latestSchema));
        m_operation.result.insert(QStringLiteral("dataRestored"), false);
    } else {
        // Matching recovery data: the newest backup of this installation's
        // era that its schema can open.
        QString wanted = m_operation.request.value(QStringLiteral("backup")).toString();
        std::optional<BackupManifest> match;
        for (const BackupManifest &candidate : backups.list()) {
            if (candidate.installation != targetId || (!wanted.isEmpty() && candidate.id != wanted)) continue;
            const int highest = candidate.highestProfileSchema();
            if (highest >= 0 && highest <= target.value->latestSchema) {
                match = candidate;
                break;
            }
        }
        if (!newer || !match) {
            removeMarker(profile.dataDirectory);
            fail({Errors::conflict,
                  QStringLiteral("Today's data is schema %1, newer than %2 can open (%3), and there is no backup from its time.")
                      .arg(schemaNow).arg(target.value->label).arg(target.value->latestSchema),
                  QStringLiteral("Nothing was changed. Keep the current Stable, or promote a build that can open this data.")});
            return finish();
        }
        m_operation.result.insert(QStringLiteral("previousStable"), state.stable);
        m_operation.result.insert(QStringLiteral("newStable"), targetId);
        m_operation.result.insert(QStringLiteral("backup"), newer->id);
        m_operation.result.insert(QStringLiteral("profile"), profile.dataDirectory);
        m_operation.result.insert(QStringLiteral("recoveryArmed"), true);
        if (!m_operations.save(m_operation) || !writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("rolling back"), true)) {
            removeMarker(profile.dataDirectory);
            fail({Errors::storage, QStringLiteral("Cannot journal rollback.")});
            return finish();
        }
        const Error restored = backups.restore(*match, profile);
        if (restored.isError()) {
            fail(restored);
            m_operation.state = opInterrupted;
            return finish();
        }
        m_operation.result.insert(QStringLiteral("dataRestored"), true);
        m_operation.result.insert(QStringLiteral("restoredBackup"), match->id);
        finishStage(QStringLiteral("restore"), QStringLiteral("done"),
                    QStringLiteral("restored %1 (schema %2); newer data kept in %3").arg(match->id).arg(match->highestProfileSchema()).arg(newer ? newer->id : QStringLiteral("-")));
    }

    startStage(QStringLiteral("activate"));
    state.history.prepend({target.value->id, nowIso(), m_operation.id, newer ? newer->id : QString()});
    state.stable = target.value->id;
    state.lastKnownGood = target.value->id;
    QString error;
    if (!registry.saveChannels(state, &error)) {
        fail({Errors::storage, error});
        if (compatible) {
            removeMarker(profile.dataDirectory);
        } else {
            m_operation.state = opInterrupted;
        }
        return finish();
    }
    if (m_settings.desktopShortcut) {
        updateStableShortcut(m_home, &*target.value);
    }
    removeMarker(profile.dataDirectory);
    access.gate.reset();
    finishStage(QStringLiteral("activate"));

    startStage(QStringLiteral("confirm"));
    const Error started = confirmStarts(m_home, *target.value, m_operation.request.value(QStringLiteral("launch")).toBool(false), registry);
    if (started.isError()) {
        fail(started);
        return finish();
    }
    finishStage(QStringLiteral("confirm"));
    m_operation.summary = QStringLiteral("Rolled back to %1").arg(target.value->label);
    return finish();
}

// ---- Import ------------------------------------------------------------------

// Copies the development checkout's database (and its vault key) into
// Stable's empty profile, once, with SQLite's backup API.
int Worker::runImport()
{
    Registry registry(m_home);
    startStage(QStringLiteral("validate"));
    const QString source = QDir::cleanPath(m_operation.request.value(QStringLiteral("database")).toString());
    const Error approval = consumeApproval(m_home, m_operation.request.value(QStringLiteral("approval")).toString(), QStringLiteral("import"),
                                           QStringLiteral("database"), source, m_operation.id);
    if (approval.isError()) {
        fail(approval);
        return finish();
    }
    StableLock stableLock;
    if (!stableLock.acquire(m_home)) {
        fail({Errors::conflict, QStringLiteral("Stable is busy.")});
        return finish();
    }
    const Result<Registry::Channels> channels = registry.channels();
    if (!channels.ok() || channels.value->stable.isEmpty()) {
        fail({Errors::conflict, QStringLiteral("Install Stable first (and make sure no promotion is running).")});
        return finish();
    }
    Result<Installation> stable = registry.installation(channels.value->stable);
    if (!stable.ok() || !Sqlite::isDatabase(source)) {
        fail({Errors::invalidArgument, QStringLiteral("%1 is not an Archivist database.").arg(source)});
        return finish();
    }
    if (runtimeState(m_home, *stable.value).running()) {
        fail({Errors::conflict, QStringLiteral("Quit Stable first.")});
        return finish();
    }
    const int sourceSchema = Sqlite::userVersion(source);
    if (sourceSchema > stable.value->latestSchema) {
        fail({Errors::conflict, QStringLiteral("That database is schema %1, newer than Stable understands (%2).").arg(sourceSchema).arg(stable.value->latestSchema),
              QStringLiteral("Promote a newer build first.")});
        return finish();
    }
    const Result<ProfileLocation> location = profileOf(m_home, *stable.value);
    if (!location.ok()) {
        fail(location.error);
        return finish();
    }
    const QString target = QDir(location.value->dataDirectory).filePath(QStringLiteral("archivist.db"));
    if (QFileInfo(source) == QFileInfo(target) || sourceSchema < 0) {
        fail({Errors::invalidArgument, QStringLiteral("Choose a separate, readable development database.")});
        return finish();
    }
    const QString profile = location.value->dataDirectory;
    ProfileLock access;
    if (const Error busy = access.acquire(m_home, profile); busy.isError()) {
        fail(busy);
        return finish();
    }
    if (!writeMarker(profile, m_operation.id, QStringLiteral("importing into"))) {
        fail({Errors::storage, QStringLiteral("Cannot lock the profile for import.")});
        return finish();
    }
    auto unlock = qScopeGuard([&] { removeMarker(profile); });
    finishStage(QStringLiteral("validate"));
    startStage(QStringLiteral("preserve"));
    if (QFileInfo::exists(target) && !m_operation.request.value(QStringLiteral("replace")).toBool()) {
        fail({Errors::conflict, QStringLiteral("Stable already has data. Confirm replacement first.")});
        return finish();
    }
    Backups backups(m_home);
    const auto kept = backups.create(*location.value, QStringLiteral("Before importing %1").arg(source), stable.value->id);
    if (!kept.ok()) {
        fail(kept.error);
        return finish();
    }
    m_operation.result.insert(QStringLiteral("preservedBackup"), kept.value->id);
    finishStage(QStringLiteral("preserve"), QStringLiteral("done"), kept.value->id);

    startStage(QStringLiteral("copy"));
    QTemporaryDir trial(QDir(m_home.backupsDir()).filePath(QStringLiteral("import-XXXXXX")));
    if (!trial.isValid()) {
        fail({Errors::storage, trial.errorString()});
        return finish();
    }
    const QString db = trial.filePath(QStringLiteral("archivist.db"));
    const Error copied = Sqlite::backup(source, db);
    if (copied.isError()) {
        fail(copied);
        return finish();
    }
    const QString key = QFileInfo(source).dir().filePath(QStringLiteral("credential-vault.key"));
    const QString stagedKey = trial.filePath(QStringLiteral("credential-vault.key"));
    const bool hasKey = QFileInfo::exists(key);
    if (hasKey) {
        const Error staged = replaceProfileFile(key, stagedKey);
        if (staged.isError()) {
            fail(staged);
            return finish();
        }
    }
    finishStage(QStringLiteral("copy"));
    startStage(QStringLiteral("migrate"));
    QByteArray output;
    const auto report = upgradeDatabases(m_home, *stable.value, trial.path(), &output, m_operation.id);
    log(QString::fromUtf8(output));
    const QString problem = report.ok() ? migrationProblem(*report.value, stable.value->latestSchema) : report.error.message;
    if (!problem.isEmpty()) {
        fail({Errors::verificationFailed, QStringLiteral("The imported copy failed migration: %1").arg(problem)});
        return finish();
    }
    const QString snapshot = trial.filePath(QStringLiteral("ready.db"));
    Error result = Sqlite::backup(db, snapshot);
    if (result.isError()) {
        fail(result);
        return finish();
    }
    m_operation.result.insert(QStringLiteral("profile"), profile);
    m_operation.result.insert(QStringLiteral("previousStable"), stable.value->id);
    m_operation.result.insert(QStringLiteral("backup"), kept.value->id);
    m_operation.result.insert(QStringLiteral("recoveryArmed"), true);
    if (!m_operations.save(m_operation) || !writeMarker(profile, m_operation.id, QStringLiteral("importing into"), true)) {
        fail({Errors::storage, QStringLiteral("Cannot journal import.")});
        return finish();
    }
    result = replaceProfileFile(snapshot, target, true);
    if (!result.isError() && hasKey) {
        result = replaceProfileFile(stagedKey, QDir(profile).filePath(QStringLiteral("credential-vault.key")));
    }
    if (result.isError()) {
        const Error restored = backups.restore(*kept.value, *location.value);
        fail(restored.isError() ? restored : result);
        if (restored.isError()) {
            unlock.dismiss();
            m_operation.state = opInterrupted;
        }
        return finish();
    }
    finishStage(QStringLiteral("migrate"));
    m_operation.summary = QStringLiteral("Imported %1 into Stable").arg(QFileInfo(source).fileName());
    return finish();
}
} // namespace Forge
