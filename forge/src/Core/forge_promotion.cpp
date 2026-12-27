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

// Where an installation keeps its data, from the app itself.
Result<ProfileLocation> profileOf(const Home &home, const Installation &installation)
{
    const Result<QJsonObject> info = installationInfo(installation, home);
    if (!info.ok()) {
        return Result<ProfileLocation>::fail(info.error);
    }
    const QJsonObject identity = info.value->value(QStringLiteral("identity")).toObject();
    if (identity.value(QStringLiteral("outcome")).toString() == QLatin1String("refused")) {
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
    if (location.dataDirectory.isEmpty()) {
        return Result<ProfileLocation>::fail(Errors::integrity, QStringLiteral("The app didn't say where its profile is."));
    }
    return Result<ProfileLocation>::ok(location);
}

bool writeMarker(const QString &profile, const QString &operation, const QString &what)
{
    QDir().mkpath(profile);
    return writeJson(QDir(profile).filePath(QStringLiteral("forge-maintenance.json")),
                     {{QStringLiteral("pid"), QCoreApplication::applicationPid()}, {QStringLiteral("operation"), what},
                      {QStringLiteral("forgeOperation"), operation}, {QStringLiteral("startedAt"), nowIso()}});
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
    if (result.isEmpty()) {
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
    for (const QJsonValue &v : report.value(QStringLiteral("databases")).toArray()) {
        const QJsonObject db = v.toObject();
        if (db.value(QStringLiteral("to")).toInt() != expected) {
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
    approvals.save(*approval.value);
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
        if (current.ok()) {
            previous = *current.value;
        }
    }
    m_operation.result.insert(QStringLiteral("previousStable"), previous ? previous->id : QString());
    finishStage(QStringLiteral("validate"), QStringLiteral("done"), candidate.value->artifactSha256.left(12));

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
        const Result<ProfileLocation> location = profileOf(m_home, *previous);
        if (!location.ok()) {
            fail(location.error);
            return finish();
        }
        profile = *location.value;
    } else if (m_settings.stableProfileMode == QLatin1String("directory")) {
        profile.dataDirectory = m_settings.stableProfilePath;
    }
    if (!profile.dataDirectory.isEmpty()) {
        writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("upgrading"));
    }
    m_operation.result.insert(QStringLiteral("profile"), profile.dataDirectory);
    finishStage(QStringLiteral("quiesce"));

    auto releaseMarker = [&]() {
        if (!profile.dataDirectory.isEmpty()) {
            removeMarker(profile.dataDirectory);
        }
    };

    // Backup: a recoverable, consistent copy of everything in the profile.
    startStage(QStringLiteral("backup"));
    std::optional<BackupManifest> backup;
    const bool hasData = !profile.dataDirectory.isEmpty() && QFileInfo::exists(QDir(profile.dataDirectory).filePath(QStringLiteral("archivist.db")));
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

    // Install: the verified artifact, copied byte for byte and re-hashed.
    startStage(QStringLiteral("install"));
    const QString staging = QDir(m_home.installsDir()).filePath(QStringLiteral(".staging-") + m_operation.id);
    removeManaged(m_home, m_home.installsDir(), staging);
    QString copyError;
    if (!copyTree(QDir(candidate.value->root(m_home)).filePath(QStringLiteral("app")), QDir(staging).filePath(QStringLiteral("app")), &copyError)
        || !copyTree(QDir(candidate.value->root(m_home)).filePath(QStringLiteral("kit")), QDir(staging).filePath(QStringLiteral("kit")), &copyError)) {
        removeManaged(m_home, m_home.installsDir(), staging);
        releaseMarker();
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
        releaseMarker();
        fail(promoted.ok() ? Error{Errors::integrity, QStringLiteral("The copied artifact doesn't match the verified one; not promoting.")} : promoted.error);
        return finish();
    }
    // The verification belongs to the artifact, which is unchanged.
    promoted.value->verificationStatus = QStringLiteral("passed");
    promoted.value->latestVerification = candidate.value->latestVerification;
    promoted.value->verifiedArtifactSha256 = candidate.value->artifactSha256;
    registry.save(*promoted.value);
    m_operation.installation = promoted.value->id;
    m_operation.result.insert(QStringLiteral("newStable"), promoted.value->id);
    save();
    finishStage(QStringLiteral("install"), QStringLiteral("done"), promoted.value->id);

    auto restorePrevious = [&](const QString &why) {
        log(QStringLiteral("Restoring Stable's data from %1: %2").arg(backup ? backup->id : QStringLiteral("(none)"), why));
        if (backup) {
            const Result<BackupManifest> partial = backups.create(profile, QStringLiteral("State left by a failed promotion of %1").arg(candidate.value->label),
                                                                  promoted.value->id);
            const Error restored = backups.restore(*backup, profile);
            if (restored.isError()) {
                log(QStringLiteral("!! restore failed: %1").arg(restored.message));
            }
            Q_UNUSED(partial);
        }
        // The copy never became Stable: take it away so it isn't mistaken
        // for one (the candidate it was copied from stays).
        QString removeError;
        if (registry.forget(promoted.value->id, &removeError)) {
            removeManaged(m_home, m_home.installsDir(), promoted.value->root(m_home), &removeError);
        }
        if (!removeError.isEmpty()) {
            log(QStringLiteral("!! couldn't remove the unused Stable copy %1: %2").arg(promoted.value->id, removeError));
        }
    };

    // Migrate the real profile while nothing else can open it.
    startStage(QStringLiteral("migrate"));
    if (hasData) {
        QByteArray output;
        const Result<QJsonObject> report = upgradeDatabases(m_home, *promoted.value, {}, &output, m_operation.id);
        log(QString::fromUtf8(output));
        const QString problem = report.ok() ? migrationProblem(*report.value, promoted.value->latestSchema) : report.error.message;
        if (!problem.isEmpty()) {
            restorePrevious(problem);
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
    state.history.prepend({promoted.value->id, nowIso(), m_operation.id, backup ? backup->id : QString()});
    if (previous) {
        state.lastKnownGood = previous->id;
    }
    state.stable = promoted.value->id;
    QString error;
    if (!registry.saveChannels(state, &error)) {
        restorePrevious(error);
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
    releaseMarker();
    finishStage(QStringLiteral("activate"));

    // Confirm: the new Stable resolves its identity, and starts when asked.
    startStage(QStringLiteral("confirm"));
    const Error started = confirmStarts(m_home, *promoted.value, m_operation.request.value(QStringLiteral("launch")).toBool(false), registry);
    if (started.isError()) {
        // Roll back automatically: the previous Stable with its data.
        stop(m_home, *promoted.value, 3000);
        if (previous) {
            writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("rolling back"));
            restorePrevious(started.message);
            state.history.prepend({previous->id, nowIso(), m_operation.id, QString()});
            state.stable = previous->id;
            registry.saveChannels(state);
            updateStableShortcut(m_home, &*previous);
            releaseMarker();
        }
        fail({started.category, started.message, previous ? QStringLiteral("Forge restored the previous Stable and its data.") : started.hint});
        m_operation.result.insert(QStringLiteral("rolledBack"), previous.has_value());
        return finish();
    }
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
        // An interrupted promotion: find how far it got from its journal.
        Operations operations(m_home);
        Result<Operation> interrupted = operations.load(m_operation.request.value(QStringLiteral("operation")).toString());
        if (!interrupted.ok() || interrupted.value->kind != QLatin1String("promote")) {
            fail({Errors::notFound, QStringLiteral("There is no interrupted promotion to recover.")});
            return finish();
        }
        operations.settleIfStale(*interrupted.value);
        const QString profile = interrupted.value->result.value(QStringLiteral("profile")).toString();
        const QString backupId = interrupted.value->result.value(QStringLiteral("backup")).toString();
        const QString newStable = interrupted.value->result.value(QStringLiteral("newStable")).toString();
        const Stage *activate = interrupted.value->stage(QStringLiteral("activate"));
        const Stage *migrate = interrupted.value->stage(QStringLiteral("migrate"));
        const bool activated = activate && activate->state == QLatin1String("done");
        const bool migrationStarted = migrate && migrate->state != QLatin1String("pending");
        finishStage(QStringLiteral("validate"), QStringLiteral("done"),
                    activated ? QStringLiteral("it had activated the new Stable") : QStringLiteral("it stopped before activation"));
        startStage(QStringLiteral("restore"));
        QString outcome;
        if (activated || state.stable == newStable) {
            outcome = QStringLiteral("The new Stable was already active; the profile was released.");
        } else if (migrationStarted && !backupId.isEmpty()) {
            const Result<BackupManifest> backup = backups.load(backupId);
            if (!backup.ok()) {
                fail({Errors::integrity, QStringLiteral("The promotion's backup %1 is missing; Stable's data was not changed by Forge.").arg(backupId)});
                return finish();
            }
            ProfileLocation location{profile, backup.value->settingsKind == QLatin1String("file") ? backup.value->settingsFile : QString()};
            backups.create(location, QStringLiteral("State left by an interrupted promotion"), newStable);
            const Error restored = backups.restore(*backup.value, location);
            if (restored.isError()) {
                fail(restored);
                return finish();
            }
            outcome = QStringLiteral("Stable's data was restored from %1, taken just before the promotion.").arg(backupId);
        } else {
            outcome = QStringLiteral("The promotion stopped before it changed Stable's data.");
        }
        if (!newStable.isEmpty() && state.stable != newStable) {
            // The half-installed copy is not Stable; keep it out of the way.
            Result<Installation> orphan = registry.installation(newStable);
            if (orphan.ok()) {
                orphan.value->state = QStringLiteral("broken");
                orphan.value->brokenReason = QStringLiteral("Left by an interrupted promotion.");
                registry.save(*orphan.value);
            }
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
        if (found.ok()) {
            current = *found.value;
        }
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
    writeMarker(profile.dataDirectory, m_operation.id, QStringLiteral("rolling back"));
    finishStage(QStringLiteral("quiesce"));

    // Is today's data usable by the older build?
    const QString database = QDir(profile.dataDirectory).filePath(QStringLiteral("archivist.db"));
    const int schemaNow = QFileInfo::exists(database) ? Sqlite::userVersion(database) : 0;
    const bool compatible = schemaNow <= target.value->latestSchema;

    // Keep the newer state, always, before anything is restored.
    startStage(QStringLiteral("preserve"));
    std::optional<BackupManifest> newer;
    if (QFileInfo::exists(database)) {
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
            const bool fits = candidate.schema <= target.value->latestSchema && candidate.schema >= 0;
            if ((wanted.isEmpty() && fits && candidate.installation == targetId) || candidate.id == wanted) {
                match = candidate;
                break;
            }
        }
        if (!match || match->schema > target.value->latestSchema) {
            removeMarker(profile.dataDirectory);
            fail({Errors::conflict,
                  QStringLiteral("Today's data is schema %1, newer than %2 can open (%3), and there is no backup from its time.")
                      .arg(schemaNow).arg(target.value->label).arg(target.value->latestSchema),
                  QStringLiteral("Nothing was changed. Keep the current Stable, or promote a build that can open this data.")});
            return finish();
        }
        const Error restored = backups.restore(*match, profile);
        if (restored.isError()) {
            removeMarker(profile.dataDirectory);
            fail(restored);
            return finish();
        }
        m_operation.result.insert(QStringLiteral("dataRestored"), true);
        m_operation.result.insert(QStringLiteral("restoredBackup"), match->id);
        finishStage(QStringLiteral("restore"), QStringLiteral("done"),
                    QStringLiteral("restored %1 (schema %2); newer data kept in %3").arg(match->id).arg(match->schema).arg(newer ? newer->id : QStringLiteral("-")));
    }

    startStage(QStringLiteral("activate"));
    state.history.prepend({target.value->id, nowIso(), m_operation.id, newer ? newer->id : QString()});
    state.stable = target.value->id;
    state.lastKnownGood = target.value->id;
    QString error;
    if (!registry.saveChannels(state, &error)) {
        removeMarker(profile.dataDirectory);
        fail({Errors::storage, error});
        return finish();
    }
    if (m_settings.desktopShortcut) {
        updateStableShortcut(m_home, &*target.value);
    }
    removeMarker(profile.dataDirectory);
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
    const Result<Registry::Channels> channels = registry.channels();
    if (!stableLock.acquire(m_home) || !channels.ok() || channels.value->stable.isEmpty()) {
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
    finishStage(QStringLiteral("validate"));

    startStage(QStringLiteral("preserve"));
    if (QFileInfo::exists(target)) {
        if (!m_operation.request.value(QStringLiteral("replace")).toBool()) {
            fail({Errors::conflict, QStringLiteral("Stable already has data."), QStringLiteral("Import only goes into an empty Stable profile unless you choose to replace it (its data is backed up first).")});
            return finish();
        }
        const Result<BackupManifest> kept = Backups(m_home).create(*location.value, QStringLiteral("Stable data kept before importing %1").arg(source), stable.value->id);
        if (!kept.ok()) {
            fail(kept.error);
            return finish();
        }
        m_operation.result.insert(QStringLiteral("preservedBackup"), kept.value->id);
        finishStage(QStringLiteral("preserve"), QStringLiteral("done"), kept.value->id);
    } else {
        finishStage(QStringLiteral("preserve"), QStringLiteral("skipped"), QStringLiteral("Stable had no data"));
    }

    startStage(QStringLiteral("copy"));
    writeMarker(location.value->dataDirectory, m_operation.id, QStringLiteral("importing into"));
    QFile::remove(target + QStringLiteral("-wal"));
    QFile::remove(target + QStringLiteral("-shm"));
    const Error copied = Sqlite::backup(source, target);
    if (copied.isError()) {
        removeMarker(location.value->dataDirectory);
        fail(copied);
        return finish();
    }
    QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    // The vault key beside the database: without it saved API keys can't be
    // read (they are sealed with it).
    const QString key = QDir(QFileInfo(source).absolutePath()).filePath(QStringLiteral("credential-vault.key"));
    const QString targetKey = QDir(location.value->dataDirectory).filePath(QStringLiteral("credential-vault.key"));
    if (QFileInfo::exists(key)) {
        QFile::remove(targetKey);
        QFile::copy(key, targetKey);
        QFile::setPermissions(targetKey, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    finishStage(QStringLiteral("copy"), QStringLiteral("done"), QFileInfo::exists(key) ? QStringLiteral("database and vault key") : QStringLiteral("database"));

    startStage(QStringLiteral("migrate"));
    QByteArray output;
    const Result<QJsonObject> report = upgradeDatabases(m_home, *stable.value, {}, &output, m_operation.id);
    log(QString::fromUtf8(output));
    removeMarker(location.value->dataDirectory);
    const QString problem = report.ok() ? migrationProblem(*report.value, stable.value->latestSchema) : report.error.message;
    if (!problem.isEmpty()) {
        fail({Errors::verificationFailed, QStringLiteral("The imported data didn't migrate: %1").arg(problem)});
        return finish();
    }
    finishStage(QStringLiteral("migrate"));
    m_operation.summary = QStringLiteral("Imported %1 into Stable").arg(QFileInfo(source).fileName());
    return finish();
}
} // namespace Forge
