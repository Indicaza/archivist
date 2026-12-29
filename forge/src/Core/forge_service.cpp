#include "forge_service.h"

#include <algorithm>

#include <QDir>
#include <QtNumeric>
#include <QDirIterator>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>

namespace Forge
{
namespace
{
QJsonObject stageJson(const Stage &s)
{
    QJsonObject o{{QStringLiteral("id"), s.id}, {QStringLiteral("label"), s.label}, {QStringLiteral("state"), s.state},
                  {QStringLiteral("startedAt"), s.startedAt}, {QStringLiteral("endedAt"), s.endedAt}, {QStringLiteral("detail"), s.detail}};
    if (s.total > 0) {
        o.insert(QStringLiteral("done"), s.done);
        o.insert(QStringLiteral("total"), s.total);
    }
    return o;
}

QJsonObject operationJson(const Operation &op)
{
    QJsonObject o = op.toJson();
    o.remove(QStringLiteral("format"));
    o.insert(QStringLiteral("elapsedMs"), op.elapsedMs());
    o.insert(QStringLiteral("finished"), operationFinished(op.state));
    return o;
}

QString humanBytes(qint64 bytes)
{
    if (bytes >= 1024LL * 1024 * 1024) {
        return QStringLiteral("%1 GB").arg(bytes / 1073741824.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg(bytes / 1048576.0, 0, 'f', 0);
}
} // namespace

QList<Stage> buildStages()
{
    return {{QStringLiteral("prepare"), QStringLiteral("Preparing source")},
            {QStringLiteral("dependencies"), QStringLiteral("Checking dependencies")},
            {QStringLiteral("editor"), QStringLiteral("Building editor assets")},
            {QStringLiteral("configure"), QStringLiteral("Configuring")},
            {QStringLiteral("compile"), QStringLiteral("Compiling")},
            {QStringLiteral("package"), QStringLiteral("Packaging")},
            {QStringLiteral("install"), QStringLiteral("Installing")}};
}

QList<Stage> verifyStages()
{
    return {{QStringLiteral("integrity"), QStringLiteral("Checking the artifact")},
            {QStringLiteral("identity"), QStringLiteral("Checking its profile isolation")},
            {QStringLiteral("smoke"), QStringLiteral("Desktop smoke check")},
            {QStringLiteral("lab"), QStringLiteral("Intelligence fixture")},
            {QStringLiteral("record"), QStringLiteral("Recording evidence")}};
}

Service::Service(Home home, Actor actor) : m_home(std::move(home)), m_actor(std::move(actor))
{
    m_home.ensure();
}

QJsonObject Service::ok(const QJsonValue &result)
{
    return {{QStringLiteral("ok"), true}, {QStringLiteral("result"), result}};
}

QJsonObject Service::failure(const Error &error)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error.toJson()}};
}

Settings Service::loadSettingsOrDefault()
{
    const Result<Settings> s = loadSettings(m_home);
    return s.ok() ? *s.value : Settings();
}

QSet<QString> Service::stableHistory()
{
    QSet<QString> ids;
    const Result<Registry::Channels> channels = Registry(m_home).channels();
    if (channels.ok()) {
        ids.insert(channels.value->stable);
        ids.insert(channels.value->lastKnownGood);
        // The last three Stable installations stay for rollback.
        int kept = 0;
        for (const auto &entry : channels.value->history) {
            if (!ids.contains(entry.installation)) {
                if (kept >= 3) {
                    continue;
                }
                kept += 1;
            }
            ids.insert(entry.installation);
        }
    }
    ids.remove(QString());
    return ids;
}

QString Service::protectedReason(const Installation &installation, const QString &removalId)
{
    const Result<Registry::Channels> channels = Registry(m_home).channels();
    if (channels.ok() && channels.value->stable == installation.id) {
        return QStringLiteral("it is the current Stable");
    }
    if (channels.ok() && channels.value->lastKnownGood == installation.id) {
        return QStringLiteral("it is the last known-good Stable");
    }
    if (stableHistory().contains(installation.id)) {
        return QStringLiteral("it is kept for rolling Stable back");
    }
    if (runtimeState(m_home, installation).running()) {
        return QStringLiteral("it is running");
    }
    if (installation.pinned) {
        return QStringLiteral("you pinned it");
    }
    for (const Operation &op : Operations(m_home).list(40)) {
        if (op.id != removalId && !operationFinished(op.state) && op.installation == installation.id) {
            return QStringLiteral("an operation is using it");
        }
    }
    return {};
}

QJsonObject Service::describe(const Installation &i, bool detailed)
{
    QJsonObject o = i.toJson();
    o.remove(QStringLiteral("format"));
    o.insert(QStringLiteral("root"), i.root(m_home));
    o.insert(QStringLiteral("executablePath"), i.executablePath(m_home));
    o.insert(QStringLiteral("runtime"), runtimeState(m_home, i).toJson());
    const QString protection = protectedReason(i);
    o.insert(QStringLiteral("protected"), !protection.isEmpty());
    o.insert(QStringLiteral("protectedReason"), protection);
    if (i.channel == channelStable) {
        const Result<Registry::Channels> channels = Registry(m_home).channels();
        const bool current = channels.ok() && channels.value->stable == i.id;
        o.insert(QStringLiteral("stableRole"), current ? QStringLiteral("current") : stableHistory().contains(i.id) ? QStringLiteral("rollback") : QStringLiteral("retired"));
    }
    if (detailed) {
        const Result<QJsonObject> manifest = readJson(QDir(i.root(m_home)).filePath(manifestFileName));
        o.insert(QStringLiteral("manifest"), manifest.ok() ? *manifest.value : QJsonObject());
        const QString integrity = checkIntegrity(m_home, i);
        o.insert(QStringLiteral("integrity"), integrity.isEmpty() ? QStringLiteral("intact") : integrity);
        if (!i.latestVerification.isEmpty()) {
            const Result<QJsonObject> verification = readJson(QDir(m_home.verificationDir()).filePath(i.latestVerification + QStringLiteral("/result.json")));
            if (verification.ok()) {
                o.insert(QStringLiteral("verificationResult"), *verification.value);
            }
        }
        if (i.profileMode == QLatin1String("directory") && QFileInfo(i.profilePath).isDir()) {
            o.insert(QStringLiteral("profileBytes"), directorySize(i.profilePath));
        }
    }
    return o;
}

QJsonObject Service::status()
{
    Registry registry(m_home);
    Operations ops(m_home);
    const Settings settings = loadSettingsOrDefault();
    QStringList damaged;
    QJsonArray list;
    const QList<Installation> all = registry.installations(&damaged);
    for (const Installation &i : all) {
        list.append(describe(i, false));
    }
    const Result<Registry::Channels> channels = registry.channels();
    QJsonArray active;
    QJsonArray recent;
    QJsonArray recovery;
    QSet<QString> recovered;
    const QList<Operation> history = ops.list(60, true);
    for (const Operation &op : history) {
        if (op.kind == QLatin1String("recover") && op.state == opSucceeded) {
            recovered.insert(op.request.value(QStringLiteral("operation")).toString());
        }
    }
    for (Operation op : history) {
        ops.settleIfStale(op);
        if (!operationFinished(op.state)) {
            active.append(operationJson(op));
        } else if (recent.size() < 12) {
            recent.append(operationJson(op));
        }
        if ((op.kind == QLatin1String("promote") || op.result.value(QStringLiteral("recoveryArmed")).toBool())
            && op.state == opInterrupted && !op.result.contains(QStringLiteral("recoveredBy")) && !recovered.contains(op.id)) {
            recovery.append(QJsonObject{{QStringLiteral("operation"), op.id}, {QStringLiteral("summary"), op.summary},
                                        {QStringLiteral("message"), QStringLiteral("A Stable change was interrupted. Forge can finish or undo it.")}});
        }
    }
    QJsonArray pending;
    for (const Approval &a : Approvals(m_home).list()) {
        if (a.state == QLatin1String("pending")) {
            QJsonObject o = a.toJson();
            o.remove(QStringLiteral("format"));
            pending.append(o);
        }
    }
    // What the person may need to fix before building.
    QJsonObject environment;
    const Result<QString> repo = Git(settings.repository, settings.remote).checkRepository();
    environment.insert(QStringLiteral("repository"), settings.repository);
    environment.insert(QStringLiteral("repositoryOk"), repo.ok());
    if (!repo.ok()) {
        environment.insert(QStringLiteral("repositoryError"), repo.error.toJson());
    }
    QJsonArray missing;
    for (const QString &tool : {QStringLiteral("git"), QStringLiteral("node"), QStringLiteral("cmake"), QStringLiteral("ninja")}) {
        if (QStandardPaths::findExecutable(tool).isEmpty()) {
            missing.append(tool);
        }
    }
    environment.insert(QStringLiteral("missingTools"), missing);
    const qint64 free = freeBytes(m_home.root());
    environment.insert(QStringLiteral("freeBytes"), free);
    environment.insert(QStringLiteral("lowDisk"), free >= 0 && free < 5LL * 1024 * 1024 * 1024);

    QJsonObject stable;
    if (channels.ok() && !channels.value->stable.isEmpty()) {
        const Result<Installation> s = registry.installation(channels.value->stable);
        stable = s.ok() ? describe(*s.value, false) : QJsonObject{{QStringLiteral("missing"), channels.value->stable}};
    }
    return ok(QJsonObject{
        {QStringLiteral("home"), m_home.root()},
        {QStringLiteral("stable"), stable},
        {QStringLiteral("lastKnownGood"), channels.ok() ? channels.value->lastKnownGood : QString()},
        {QStringLiteral("channelsDamaged"), !channels.ok()},
        {QStringLiteral("installations"), list},
        {QStringLiteral("damagedRecords"), QJsonArray::fromStringList(damaged)},
        {QStringLiteral("activeOperations"), active},
        {QStringLiteral("recentOperations"), recent},
        {QStringLiteral("recovery"), recovery},
        {QStringLiteral("pendingApprovals"), pending},
        {QStringLiteral("environment"), environment},
    });
}

QJsonObject Service::installations()
{
    QJsonArray list;
    for (const Installation &i : Registry(m_home).installations()) {
        list.append(describe(i, false));
    }
    return ok(list);
}

QJsonObject Service::installation(const QString &id)
{
    const Result<Installation> i = Registry(m_home).installation(id);
    return i.ok() ? ok(describe(*i.value, true)) : failure(i.error);
}

QJsonObject Service::sources(const QString &filter)
{
    const Settings settings = loadSettingsOrDefault();
    Git git(settings.repository, settings.remote);
    const Result<QString> repo = git.checkRepository();
    if (!repo.ok()) {
        return failure(repo.error);
    }
    QString stableSha;
    const Result<Registry::Channels> channels = Registry(m_home).channels();
    if (channels.ok() && !channels.value->stable.isEmpty()) {
        const Result<Installation> s = Registry(m_home).installation(channels.value->stable);
        if (s.ok()) {
            stableSha = s.value->source.value(QStringLiteral("builtSha")).toString(s.value->source.value(QStringLiteral("sha")).toString());
        }
    }
    QJsonArray list;
    for (const Source &s : git.list()) {
        if (!filter.isEmpty() && !s.label.contains(filter, Qt::CaseInsensitive) && !s.summary.contains(filter, Qt::CaseInsensitive)
            && !s.sha.startsWith(filter, Qt::CaseInsensitive)) {
            continue;
        }
        QJsonObject o = s.toJson();
        o.insert(QStringLiteral("differsFromStable"), stableSha.isEmpty() || stableSha != s.sha);
        list.append(o);
    }
    return ok(QJsonObject{{QStringLiteral("repository"), *repo.value}, {QStringLiteral("sources"), list}});
}

QJsonObject Service::fetchSources()
{
    const Settings settings = loadSettingsOrDefault();
    const Error e = Git(settings.repository, settings.remote).fetch();
    return e.isError() ? failure(e) : ok(QJsonObject{{QStringLiteral("fetched"), settings.remote}});
}

QJsonObject Service::resolveSource(const QString &spec)
{
    const Settings settings = loadSettingsOrDefault();
    const Result<Source> s = Git(settings.repository, settings.remote).resolve(spec);
    return s.ok() ? ok(s.value->toJson()) : failure(s.error);
}

QJsonObject Service::operations(int limit)
{
    QJsonArray list;
    Operations ops(m_home);
    for (Operation op : ops.list(limit)) {
        ops.settleIfStale(op);
        list.append(operationJson(op));
    }
    return ok(list);
}

QJsonObject Service::operation(const QString &id)
{
    Operations ops(m_home);
    Result<Operation> op = ops.load(id);
    if (!op.ok()) {
        return failure(op.error);
    }
    ops.settleIfStale(*op.value);
    QJsonObject o = operationJson(*op.value);
    o.insert(QStringLiteral("log"), ops.logFile(id));
    return ok(o);
}

QJsonObject Service::operationLog(const QString &id, qint64 maxBytes)
{
    Operations ops(m_home);
    if (!ops.load(id).ok()) {
        return failure({Errors::notFound, QStringLiteral("There is no operation %1.").arg(id)});
    }
    return ok(QJsonObject{{QStringLiteral("path"), ops.logFile(id)},
                          {QStringLiteral("tail"), QString::fromUtf8(tail(ops.logFile(id), qBound(qint64(1024), maxBytes, qint64(4 * 1024 * 1024))))}});
}

QJsonObject Service::compare(const QString &candidateId, const QString &baselineId)
{
    Registry registry(m_home);
    QString baseline = baselineId;
    if (baseline.isEmpty()) {
        const Result<Registry::Channels> channels = registry.channels();
        baseline = channels.ok() ? channels.value->stable : QString();
    }
    const Result<Installation> a = registry.installation(candidateId);
    const Result<Installation> b = registry.installation(baseline);
    if (!a.ok()) {
        return failure(a.error);
    }
    if (!b.ok()) {
        return failure({Errors::notFound, QStringLiteral("There is no baseline to compare with."), QStringLiteral("Install Stable, or name a baseline.")});
    }
    auto evidence = [&](const Installation &i) {
        QJsonObject e;
        const Result<QJsonObject> manifest = readJson(QDir(i.root(m_home)).filePath(manifestFileName));
        const QJsonObject m = manifest.ok() ? *manifest.value : QJsonObject();
        qint64 buildMs = 0;
        const QJsonObject durations = m.value(QStringLiteral("durationsMs")).toObject();
        for (auto it = durations.begin(); it != durations.end(); ++it) {
            buildMs += it.value().toInteger();
        }
        e.insert(QStringLiteral("id"), i.id);
        e.insert(QStringLiteral("label"), i.label);
        e.insert(QStringLiteral("sha"), i.source.value(QStringLiteral("builtSha")).toString(i.source.value(QStringLiteral("sha")).toString()));
        e.insert(QStringLiteral("artifactBytes"), i.artifactBytes);
        e.insert(QStringLiteral("buildMs"), durations.isEmpty() ? QJsonValue() : QJsonValue(buildMs));
        e.insert(QStringLiteral("filesCompiled"), m.value(QStringLiteral("build")).toObject().value(QStringLiteral("filesCompiled")));
        e.insert(QStringLiteral("schema"), i.latestSchema);
        e.insert(QStringLiteral("qt"), m.value(QStringLiteral("build")).toObject().value(QStringLiteral("qtVersion")));
        const Result<QJsonObject> verification = i.latestVerification.isEmpty()
            ? Result<QJsonObject>::ok({})
            : readJson(QDir(m_home.verificationDir()).filePath(i.latestVerification + QStringLiteral("/result.json")));
        const QJsonObject v = verification.ok() ? *verification.value : QJsonObject();
        e.insert(QStringLiteral("verified"), v.isEmpty() ? QJsonValue() : QJsonValue(v.value(QStringLiteral("passed")).toBool()));
        e.insert(QStringLiteral("verifiedArtifact"), v.value(QStringLiteral("artifactSha256")).toString() == i.artifactSha256 && !v.isEmpty());
        const QJsonObject smoke = v.value(QStringLiteral("smoke")).toObject();
        e.insert(QStringLiteral("windowReadyMs"), smoke.value(QStringLiteral("windowReadyMs")));
        e.insert(QStringLiteral("smokeMs"), smoke.value(QStringLiteral("durationMs")));
        e.insert(QStringLiteral("smokeOk"), smoke.value(QStringLiteral("ok")));
        const QJsonObject lab = v.value(QStringLiteral("lab")).toObject();
        e.insert(QStringLiteral("labOk"), lab.value(QStringLiteral("skipped")).toBool() ? QJsonValue() : lab.value(QStringLiteral("ok")));
        e.insert(QStringLiteral("labMs"), lab.value(QStringLiteral("durationMs")));
        e.insert(QStringLiteral("labCorrectness"), lab.value(QStringLiteral("metrics")).toObject().value(QStringLiteral("quality.correctness")));
        e.insert(QStringLiteral("labVerdicts"), lab.value(QStringLiteral("verdicts")));
        e.insert(QStringLiteral("platform"), v.value(QStringLiteral("platform")));
        e.insert(QStringLiteral("verificationOperation"), i.latestVerification);
        return e;
    };
    const QJsonObject left = evidence(*a.value);
    const QJsonObject right = evidence(*b.value);
    // Measurements are comparable only under the same conditions.
    QJsonArray differences;
    const QJsonObject pa = left.value(QStringLiteral("platform")).toObject();
    const QJsonObject pb = right.value(QStringLiteral("platform")).toObject();
    for (const QString &key : {QStringLiteral("os"), QStringLiteral("arch"), QStringLiteral("host"), QStringLiteral("cores"), QStringLiteral("display")}) {
        if (!pa.isEmpty() && !pb.isEmpty() && pa.value(key) != pb.value(key)) {
            differences.append(QStringLiteral("%1 differs (%2 vs %3)").arg(key, pa.value(key).toVariant().toString(), pb.value(key).toVariant().toString()));
        }
    }
    if (pa.isEmpty() || pb.isEmpty()) {
        differences.append(QStringLiteral("one side has no verification run, so its runtime measurements are missing"));
    }
    if (left.value(QStringLiteral("qt")) != right.value(QStringLiteral("qt"))) {
        differences.append(QStringLiteral("built with different Qt versions"));
    }
    QJsonArray rows;
    // Timings come from one run each, so only a large change is flagged; build
    // time depends on how much was already compiled and is never judged.
    auto row = [&](const QString &metric, const QString &key, const QString &unit, bool lowerIsBetter, double threshold = 0.25) {
        const QJsonValue x = left.value(key);
        const QJsonValue y = right.value(key);
        QJsonObject r{{QStringLiteral("metric"), metric}, {QStringLiteral("unit"), unit}, {QStringLiteral("candidate"), x}, {QStringLiteral("baseline"), y}};
        if (x.isDouble() && y.isDouble() && y.toDouble() != 0) {
            const double delta = (x.toDouble() - y.toDouble()) / y.toDouble();
            r.insert(QStringLiteral("change"), delta);
            r.insert(QStringLiteral("better"), lowerIsBetter ? delta < -threshold : delta > threshold);
            r.insert(QStringLiteral("worse"), lowerIsBetter ? delta > threshold : delta < -threshold);
        }
        rows.append(r);
    };
    row(QStringLiteral("Window ready"), QStringLiteral("windowReadyMs"), QStringLiteral("ms"), true);
    row(QStringLiteral("Smoke check"), QStringLiteral("smokeOk"), QString(), false);
    row(QStringLiteral("Smoke duration"), QStringLiteral("smokeMs"), QStringLiteral("ms"), true);
    row(QStringLiteral("Intelligence fixture"), QStringLiteral("labOk"), QString(), false);
    row(QStringLiteral("Fixture correctness"), QStringLiteral("labCorrectness"), QStringLiteral("score"), false, 0.005);
    row(QStringLiteral("Fixture duration"), QStringLiteral("labMs"), QStringLiteral("ms"), true);
    row(QStringLiteral("Build time"), QStringLiteral("buildMs"), QStringLiteral("ms"), true, qInf());
    row(QStringLiteral("Artifact size"), QStringLiteral("artifactBytes"), QStringLiteral("bytes"), true);
    row(QStringLiteral("Schema"), QStringLiteral("schema"), QString(), false);
    return ok(QJsonObject{{QStringLiteral("candidate"), left}, {QStringLiteral("baseline"), right}, {QStringLiteral("rows"), rows},
                          {QStringLiteral("conditionDifferences"), differences}});
}

QJsonObject Service::diagnostics(const QString &id)
{
    const Result<Installation> found = Registry(m_home).installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    const QJsonObject d = describe(*found.value, true);
    const QJsonObject m = d.value(QStringLiteral("manifest")).toObject();
    QStringList lines;
    lines << QStringLiteral("Archivist installation %1 (%2)").arg(found.value->id, found.value->channel)
          << QStringLiteral("Label: %1").arg(found.value->label)
          << QStringLiteral("Source: %1 at %2").arg(found.value->source.value(QStringLiteral("spec")).toString(),
                                                    found.value->source.value(QStringLiteral("builtSha")).toString())
          << QStringLiteral("Dirty snapshot: %1").arg(found.value->source.value(QStringLiteral("snapshotSha")).toString(QStringLiteral("no")))
          << QStringLiteral("Artifact: %1 (%2)").arg(found.value->artifactSha256, humanBytes(found.value->artifactBytes))
          << QStringLiteral("Integrity: %1").arg(d.value(QStringLiteral("integrity")).toString())
          << QStringLiteral("Platform: %1 %2, Qt %3").arg(m.value(QStringLiteral("platform")).toObject().value(QStringLiteral("os")).toString(),
                                                          m.value(QStringLiteral("platform")).toObject().value(QStringLiteral("arch")).toString(),
                                                          m.value(QStringLiteral("build")).toObject().value(QStringLiteral("qtVersion")).toString())
          << QStringLiteral("Schema: %1").arg(found.value->latestSchema)
          << QStringLiteral("Profile: %1 %2").arg(found.value->profileMode, found.value->profilePath)
          << QStringLiteral("Running: %1").arg(d.value(QStringLiteral("runtime")).toObject().value(QStringLiteral("running")).toBool() ? QStringLiteral("yes") : QStringLiteral("no"))
          << QStringLiteral("Verification: %1 (%2)").arg(found.value->verificationStatus.isEmpty() ? QStringLiteral("never") : found.value->verificationStatus,
                                                         found.value->latestVerification)
          << QStringLiteral("Folder: %1").arg(found.value->root(m_home));
    const QJsonObject result = d.value(QStringLiteral("verificationResult")).toObject();
    for (const QJsonValue &c : result.value(QStringLiteral("smoke")).toObject().value(QStringLiteral("checks")).toArray()) {
        const QJsonObject check = c.toObject();
        lines << QStringLiteral("  %1 %2 · %3").arg(check.value(QStringLiteral("ok")).toBool() ? QStringLiteral("ok  ") : QStringLiteral("FAIL"),
                                                     check.value(QStringLiteral("name")).toString(), check.value(QStringLiteral("detail")).toString().left(140));
    }
    return ok(QJsonObject{{QStringLiteral("text"), lines.join(QLatin1Char('\n'))}, {QStringLiteral("installation"), d}});
}

QJsonObject Service::storage(bool measure)
{
    Registry registry(m_home);
    QJsonArray areas;
    auto area = [&](const QString &id, const QString &label, const QString &path, const QString &note) {
        const qint64 bytes = measure && QFileInfo(path).isDir() ? directorySize(path) : -1;
        areas.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("label"), label}, {QStringLiteral("path"), path},
                                 {QStringLiteral("bytes"), bytes}, {QStringLiteral("note"), note}});
    };
    area(QStringLiteral("installs"), QStringLiteral("Installed applications"), m_home.installsDir(), QStringLiteral("immutable packaged builds"));
    area(QStringLiteral("work"), QStringLiteral("Build folders and source worktrees"), m_home.workDir(), QStringLiteral("reused for incremental builds"));
    area(QStringLiteral("profiles"), QStringLiteral("Preview and Experimental profiles"), m_home.profilesDir(), QStringLiteral("disposable test data"));
    area(QStringLiteral("verification"), QStringLiteral("Verification evidence"), m_home.verificationDir(), QString());
    area(QStringLiteral("backups"), QStringLiteral("Recovery backups"), m_home.backupsDir(), QStringLiteral("protected: hold your data and keys"));
    area(QStringLiteral("operations"), QStringLiteral("Operation logs"), m_home.operationsDir(), QString());
    // The compiler cache is shared with ordinary builds; Forge only reports it.
    QProcess ccache;
    ccache.start(QStringLiteral("ccache"), {QStringLiteral("--print-stats")});
    qint64 cacheBytes = -1;
    if (ccache.waitForStarted(2000) && ccache.waitForFinished(5000) && ccache.exitCode() == 0) {
        for (const QString &line : QString::fromUtf8(ccache.readAllStandardOutput()).split(QLatin1Char('\n'))) {
            if (line.startsWith(QStringLiteral("cache_size_kibibyte"))) {
                cacheBytes = line.section(QLatin1Char('\t'), 1).toLongLong() * 1024;
            }
        }
    }
    areas.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("compiler-cache")}, {QStringLiteral("label"), QStringLiteral("Compiler cache (ccache)")},
                             {QStringLiteral("bytes"), cacheBytes}, {QStringLiteral("note"), QStringLiteral("shared with your other builds; managed by ccache")}});
    return ok(QJsonObject{{QStringLiteral("areas"), areas}, {QStringLiteral("freeBytes"), freeBytes(m_home.root())}});
}

Result<QStringList> Service::stableProfilePaths() const
{
    const auto settings = loadSettings(m_home);
    if (!settings.ok()) return Result<QStringList>::fail(settings.error);
    QStringList paths;
    if (settings.value->stableProfileMode == QLatin1String("directory")) {
        paths.append(settings.value->stableProfilePath);
    }
    Registry registry(m_home);
    const auto channels = registry.channels();
    if (!channels.ok()) return Result<QStringList>::fail(channels.error);
    bool found = channels.value->stable.isEmpty();
    QStringList damaged;
    const auto installations = registry.installations(&damaged);
    for (const auto &build : installations) {
        if (build.channel != channelStable) continue;
        if (build.id == channels.value->stable) found = true;
        if (build.profilePath.isEmpty()) {
            return Result<QStringList>::fail(Errors::integrity, QStringLiteral("Stable's profile location is unknown."));
        }
        paths.append(build.profilePath);
    }
    if (!found || !damaged.isEmpty()) {
        return Result<QStringList>::fail(Errors::integrity, QStringLiteral("Repair the installation registry before cleanup."));
    }
    paths.removeDuplicates();
    return Result<QStringList>::ok(paths);
}

bool Service::touchesStable(const QJsonObject &item, const QStringList &paths)
{
    for (const QString &path : paths) {
        if (Home::pathsOverlap(item.value(QStringLiteral("path")).toString(), path)
            || Home::pathsOverlap(item.value(QStringLiteral("profile")).toString(), path)) return true;
    }
    return false;
}

QJsonObject Service::cleanupPlan()
{
    Registry registry(m_home);
    const Settings settings = loadSettingsOrDefault();
    QJsonArray items;
    const auto protectedPaths = stableProfilePaths();
    if (!protectedPaths.ok()) return failure(protectedPaths.error);
    int keptExperimental = 0;
    int keptPreview = 0;
    QSet<QString> known;
    QList<Installation> all = registry.installations();
    std::sort(all.begin(), all.end(), [](const Installation &a, const Installation &b) { return a.createdAt > b.createdAt; }); // newest first
    for (const Installation &i : all) {
        known.insert(i.id);
        if (!protectedReason(i).isEmpty()) {
            continue; // current Stable, rollback history, running, pinned, busy
        }
        QString why;
        if (i.state != QLatin1String("ready")) {
            why = QStringLiteral("damaged");
        } else if (i.verificationStatus == QLatin1String("failed")) {
            why = QStringLiteral("failed its checks");
        } else if (i.channel == channelStable) {
            why = QStringLiteral("a Stable copy outside the rollback history");
        } else if (i.channel == channelExperimental) {
            if (keptExperimental++ < settings.keepExperimental) {
                continue;
            }
            why = QStringLiteral("older Experimental build");
        } else {
            if (keptPreview++ < settings.keepExperimental) {
                continue;
            }
            why = QStringLiteral("older Preview build");
        }
        const bool ownProfile = i.channel != channelStable && i.profileMode == QLatin1String("directory") && m_home.manages(m_home.profilesDir(), i.profilePath);
        const qint64 profileBytes = ownProfile ? directorySize(i.profilePath) : 0;
        items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("install:") + i.id}, {QStringLiteral("kind"), QStringLiteral("installation")},
                                 {QStringLiteral("area"), QStringLiteral("installs")}, {QStringLiteral("path"), i.root(m_home)},
                                 {QStringLiteral("installation"), i.id}, {QStringLiteral("bytes"), i.artifactBytes + profileBytes},
                                 {QStringLiteral("label"), i.label},
                                 {QStringLiteral("reason"), why},
                                 {QStringLiteral("profile"), ownProfile ? i.profilePath : QString()}});
    }
    // Profiles and packages whose installation is gone.
    for (const QString &name : QDir(m_home.profilesDir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!known.contains(name)) {
            const QString path = QDir(m_home.profilesDir()).filePath(name);
            items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("orphan-profile:") + name}, {QStringLiteral("kind"), QStringLiteral("profile")},
                                     {QStringLiteral("area"), QStringLiteral("profiles")}, {QStringLiteral("path"), path},
                                     {QStringLiteral("bytes"), directorySize(path)}, {QStringLiteral("label"), name},
                                     {QStringLiteral("reason"), QStringLiteral("profile of a removed installation")}});
        }
    }
    for (const QString &name : QDir(m_home.installsDir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const bool staging = name.startsWith(QStringLiteral(".staging-"));
        bool activeStaging = false;
        if (staging) {
            const Result<Operation> op = Operations(m_home).load(name.mid(9));
            activeStaging = op.ok() && !operationFinished(op.value->state);
        }
        if ((staging && !activeStaging) || (!staging && !known.contains(name))) {
            const QString path = QDir(m_home.installsDir()).filePath(name);
            items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("orphan-install:") + name}, {QStringLiteral("kind"), QStringLiteral("package")},
                                     {QStringLiteral("area"), QStringLiteral("installs")}, {QStringLiteral("path"), path},
                                     {QStringLiteral("bytes"), directorySize(path)}, {QStringLiteral("label"), name},
                                     {QStringLiteral("reason"), staging ? QStringLiteral("left by an interrupted build") : QStringLiteral("not in the registry")}});
        }
    }
    // Idle build slots beyond the ones kept warm, least recently used first.
    QFileInfoList workSlots = QDir(m_home.workDir()).entryInfoList({QStringLiteral("slot-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
    for (int index = settings.keepWorkSlots; index < workSlots.size(); ++index) {
        const QString path = workSlots[index].absoluteFilePath();
        QLockFile lock(path + QStringLiteral(".lock"));
        if (!lock.tryLock(0)) {
            continue; // in use
        }
        lock.unlock();
        items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("slot:") + workSlots[index].fileName()}, {QStringLiteral("kind"), QStringLiteral("worktree")},
                                 {QStringLiteral("area"), QStringLiteral("work")}, {QStringLiteral("path"), path},
                                 {QStringLiteral("bytes"), directorySize(path)}, {QStringLiteral("label"), workSlots[index].fileName()},
                                 {QStringLiteral("reason"), QStringLiteral("build folder not used recently (rebuilds from cache)")}});
    }
    // Evidence of installations that no longer exist.
    for (const QString &name : QDir(m_home.verificationDir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const Result<QJsonObject> result = readJson(QDir(m_home.verificationDir()).filePath(name + QStringLiteral("/result.json")));
        const QString installation = result.ok() ? result.value->value(QStringLiteral("installation")).toString() : QString();
        if (!installation.isEmpty() && !known.contains(installation)) {
            const QString path = QDir(m_home.verificationDir()).filePath(name);
            items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("evidence:") + name}, {QStringLiteral("kind"), QStringLiteral("evidence")},
                                     {QStringLiteral("area"), QStringLiteral("verification")}, {QStringLiteral("path"), path},
                                     {QStringLiteral("bytes"), directorySize(path)}, {QStringLiteral("label"), QStringLiteral("Check results for %1").arg(installation)},
                                     {QStringLiteral("reason"), QStringLiteral("its installation was removed")}});
        }
    }
    qint64 total = 0;
    QJsonArray safe;
    for (const QJsonValue &v : items) {
        if (touchesStable(v.toObject(), *protectedPaths.value)) continue;
        safe.append(v);
        total += v.toObject().value(QStringLiteral("bytes")).toInteger();
    }
    return ok(QJsonObject{{QStringLiteral("items"), safe}, {QStringLiteral("reclaimableBytes"), total},
                          {QStringLiteral("neverRemoved"), QJsonArray{QStringLiteral("Stable and its rollback history"), QStringLiteral("running installations"),
                                                                      QStringLiteral("pinned installations"), QStringLiteral("recovery backups"),
                                                                      QStringLiteral("your own checkout and worktrees")}}});
}

QJsonObject Service::approvals()
{
    QJsonArray list;
    for (const Approval &a : Approvals(m_home).list()) {
        QJsonObject o = a.toJson();
        o.remove(QStringLiteral("format"));
        list.append(o);
    }
    return ok(list);
}

QJsonObject Service::settings()
{
    QJsonObject s = loadSettingsOrDefault().toJson();
    s.remove(QStringLiteral("format"));
    s.insert(QStringLiteral("effectiveParallelism"), loadSettingsOrDefault().effectiveParallelism());
    s.insert(QStringLiteral("home"), m_home.root());
    return ok(s);
}

QJsonObject Service::capabilities()
{
    auto op = [](const QString &name, const QString &description, const QString &who, const QJsonObject &input) {
        return QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("description"), description}, {QStringLiteral("allowed"), who},
                           {QStringLiteral("input"), input}};
    };
    const QJsonObject none;
    QJsonArray list{
        op(QStringLiteral("status"), QStringLiteral("Stable, installations, running state, active operations, pending approvals"), QStringLiteral("anyone"), none),
        op(QStringLiteral("sources"), QStringLiteral("Buildable revisions (local state; no network)"), QStringLiteral("anyone"), {{QStringLiteral("filter"), QStringLiteral("string?")}}),
        op(QStringLiteral("resolve"), QStringLiteral("Resolve a source spec to an exact commit"), QStringLiteral("anyone"), {{QStringLiteral("spec"), QStringLiteral("main | branch:<n> | remote:<n> | pr:<n> | commit:<sha> | worktree:<path>")}}),
        op(QStringLiteral("inspect"), QStringLiteral("One installation with its manifest and latest evidence"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("build"), QStringLiteral("Build and package a candidate (asynchronous; returns an operation id)"), QStringLiteral("agents: experimental only"),
           {{QStringLiteral("spec"), QStringLiteral("source spec")}, {QStringLiteral("channel"), QStringLiteral("experimental | preview")}, {QStringLiteral("label"), QStringLiteral("string?")}}),
        op(QStringLiteral("operation"), QStringLiteral("Progress and result of an operation"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("operation id")}}),
        op(QStringLiteral("log"), QStringLiteral("The end of an operation's log"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("operation id")}}),
        op(QStringLiteral("cancel"), QStringLiteral("Cancel an operation"), QStringLiteral("agents: their own"), {{QStringLiteral("id"), QStringLiteral("operation id")}}),
        op(QStringLiteral("launch"), QStringLiteral("Start an installation in its own profile"), QStringLiteral("agents: not Stable"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("stop"), QStringLiteral("Quit an installation"), QStringLiteral("agents: not Stable"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("verify"), QStringLiteral("Smoke check and Lab fixture against the exact executable"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("compare"), QStringLiteral("Candidate against a baseline (Stable by default)"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("installation id")}, {QStringLiteral("baseline"), QStringLiteral("installation id?")}}),
        op(QStringLiteral("diagnostics"), QStringLiteral("Compact text for a report"), QStringLiteral("anyone"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("promote"), QStringLiteral("Make a verified candidate Stable"), QStringLiteral("agents: request only; a person approves"), {{QStringLiteral("id"), QStringLiteral("installation id")}, {QStringLiteral("reason"), QStringLiteral("string")}}),
        op(QStringLiteral("rollback"), QStringLiteral("Return Stable to a previous installation"), QStringLiteral("agents: request only"), {{QStringLiteral("id"), QStringLiteral("installation id")}}),
        op(QStringLiteral("recover"), QStringLiteral("Finish or undo an interrupted Stable change"), QStringLiteral("agents: request only"), {{QStringLiteral("operation"), QStringLiteral("operation id")}}),
        op(QStringLiteral("cleanup-plan"), QStringLiteral("What can be removed safely, with sizes"), QStringLiteral("anyone"), none),
        op(QStringLiteral("cleanup"), QStringLiteral("Remove planned items"), QStringLiteral("agents: Experimental items only"), {{QStringLiteral("items"), QStringLiteral("item ids from cleanup-plan")}}),
    };
    return ok(QJsonObject{{QStringLiteral("schema"), QStringLiteral("archivist.forge.capabilities/1")}, {QStringLiteral("operations"), list},
                          {QStringLiteral("errors"), QJsonArray{Errors::invalidArgument, Errors::notFound, Errors::unauthorized, Errors::approvalRequired,
                                                                Errors::conflict, Errors::unavailable, Errors::sourceError, Errors::buildFailed,
                                                                Errors::verificationFailed, Errors::integrity, Errors::storage, Errors::cancelled, Errors::internal}}});
}

// ---- Acting -----------------------------------------------------------------

QJsonObject Service::startOperation(const QString &kind, const QJsonObject &request, const QList<Stage> &stages, const QString &installation,
                                    const QString &summary)
{
    Operations ops(m_home);
    // One consequential operation on an installation at a time.
    for (const Operation &op : ops.list(40)) {
        if (!operationFinished(op.state) && !installation.isEmpty() && op.installation == installation && op.kind != QLatin1String("build")) {
            return failure({Errors::conflict, QStringLiteral("%1 is already busy with %2 (%3).").arg(installation, op.kind, op.id)});
        }
    }
    Result<Operation> created = ops.create(kind, m_actor, request, stages);
    if (!created.ok()) {
        return failure(created.error);
    }
    Operation op = *created.value;
    op.installation = installation;
    op.summary = summary;
    ops.save(op);
    if (m_inlineWorkers) {
        Worker(m_home, op.id).run();
    } else {
        QString error;
        if (!startWorker(op.id, m_home, &error)) {
            op.state = opFailed;
            op.error = {Errors::unavailable, error};
            op.endedAt = nowIso();
            ops.save(op);
            return failure(op.error);
        }
    }
    return ok(QJsonObject{{QStringLiteral("operation"), op.id}, {QStringLiteral("kind"), kind}, {QStringLiteral("summary"), summary}});
}

QJsonObject Service::build(const QString &spec, const QString &channel, const QString &label, bool verifyAfter, bool allowDirty)
{
    const QString wanted = channel.isEmpty() ? channelExperimental : channel;
    if (wanted == channelStable) {
        return failure({Errors::invalidArgument, QStringLiteral("Builds go to Preview or Experimental; Stable changes only by promotion.")});
    }
    if (!validChannel(wanted)) {
        return failure({Errors::invalidArgument, QStringLiteral("Unknown channel %1.").arg(channel)});
    }
    if (m_actor.agent() && wanted != channelExperimental) {
        return failure({Errors::unauthorized, QStringLiteral("Agents build Experimental candidates only.")});
    }
    const Settings settings = loadSettingsOrDefault();
    const Result<Source> source = Git(settings.repository, settings.remote).resolve(spec, allowDirty);
    if (!source.ok()) {
        return failure(source.error);
    }
    const QString name = label.isEmpty() ? source.value->label : label;
    QJsonObject request{{QStringLiteral("source"), source.value->toJson()}, {QStringLiteral("channel"), wanted},
                        {QStringLiteral("label"), name}, {QStringLiteral("verify"), verifyAfter}};
    QJsonObject started = startOperation(QStringLiteral("build"), request, buildStages(), QString(),
                                         QStringLiteral("Build %1 (%2)").arg(name, source.value->buildSha().left(7)));
    if (started.value(QStringLiteral("ok")).toBool()) {
        QJsonObject result = started.value(QStringLiteral("result")).toObject();
        result.insert(QStringLiteral("source"), source.value->toJson());
        started.insert(QStringLiteral("result"), result);
    }
    return started;
}

QJsonObject Service::verify(const QString &id, bool lab)
{
    const Result<Installation> found = Registry(m_home).installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    return startOperation(QStringLiteral("verify"), {{QStringLiteral("installation"), id}, {QStringLiteral("lab"), lab}}, verifyStages(), id,
                          QStringLiteral("Verify %1").arg(found.value->label));
}

QJsonObject Service::cancel(const QString &operationId)
{
    Operations ops(m_home);
    const Result<Operation> op = ops.load(operationId);
    if (!op.ok()) {
        return failure(op.error);
    }
    if (m_actor.agent() && (op.value->actor.kind != m_actor.kind || op.value->actor.name != m_actor.name)) {
        return failure({Errors::unauthorized, QStringLiteral("Agents can cancel only operations they started.")});
    }
    if (operationFinished(op.value->state)) {
        return failure({Errors::conflict, QStringLiteral("%1 has already finished.").arg(operationId)});
    }
    // A promotion can't be stopped half-way; it is short, and undoes itself
    // on failure.
    if (op.value->kind == QLatin1String("promote") || op.value->kind == QLatin1String("rollback") || op.value->kind == QLatin1String("recover")) {
        return failure({Errors::conflict, QStringLiteral("A %1 can't be cancelled once started; it finishes or restores Stable by itself.").arg(op.value->kind)});
    }
    ops.requestCancel(operationId);
    return ok(QJsonObject{{QStringLiteral("operation"), operationId}, {QStringLiteral("cancelRequested"), true}});
}

QJsonObject Service::launch(const QString &id)
{
    Registry registry(m_home);
    const Result<Installation> found = registry.installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    if (m_actor.agent() && found.value->channel == channelStable) {
        return failure({Errors::unauthorized, QStringLiteral("Agents can't launch Stable.")});
    }
    const Result<LaunchResult> launched = Forge::launch(m_home, *found.value, registry);
    if (!launched.ok()) {
        return failure(launched.error);
    }
    return ok(QJsonObject{{QStringLiteral("installation"), id}, {QStringLiteral("pid"), launched.value->pid},
                          {QStringLiteral("profile"), launched.value->installationInfo.value(QStringLiteral("identity")).toObject().value(QStringLiteral("profileDirectory"))},
                          {QStringLiteral("removedVariables"), QJsonArray::fromStringList(launched.value->removedVariables)}});
}

QJsonObject Service::stop(const QString &id)
{
    const Result<Installation> found = Registry(m_home).installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    if (m_actor.agent() && found.value->channel == channelStable) {
        return failure({Errors::unauthorized, QStringLiteral("Agents can't stop Stable.")});
    }
    const Error e = Forge::stop(m_home, *found.value);
    return e.isError() ? failure(e) : ok(QJsonObject{{QStringLiteral("installation"), id}, {QStringLiteral("running"), false}});
}

QJsonObject Service::requestApproval(const QString &kind, const QJsonObject &request, const QString &reason)
{
    // Asking twice for the same change is one request, not two for a
    // person to sort out (and the asker can't withdraw its own).
    Result<Approval> created = Result<Approval>::fail(Errors::notFound, QString());
    const QList<Approval> existing = Approvals(m_home).list();
    for (const Approval &open : existing) {
        if (open.state == QLatin1String("pending") && open.kind == kind && open.request == request
            && open.requestedBy.kind == m_actor.kind && open.requestedBy.name == m_actor.name) {
            created = Result<Approval>::ok(open);
            break;
        }
    }
    if (!created.ok()) {
        created = Approvals(m_home).create(kind, request, m_actor, reason);
    }
    if (!created.ok()) {
        return failure(created.error);
    }
    QJsonObject result = failure({Errors::approvalRequired, QStringLiteral("A person has to approve this in Forge."),
                                  QStringLiteral("Request %1 is waiting in Forge's Approvals.").arg(created.value->id)});
    result.insert(QStringLiteral("approval"), created.value->id);
    return result;
}

QJsonObject Service::approveAndStart(const QString &kind, const QJsonObject &request, const QString &reason)
{
    Approvals approvals(m_home);
    Result<Approval> created = approvals.create(kind, request, m_actor, reason);
    if (!created.ok()) {
        return failure(created.error);
    }
    created.value->state = QStringLiteral("approved");
    created.value->decidedAt = nowIso();
    created.value->decidedBy = m_actor.name.isEmpty() ? QStringLiteral("person") : m_actor.name;
    approvals.save(*created.value);
    QJsonObject withApproval = request;
    withApproval.insert(QStringLiteral("approval"), created.value->id);
    if (kind == QLatin1String("promote")) {
        return startOperation(kind, withApproval,
                              {{QStringLiteral("validate"), QStringLiteral("Checking the verified artifact")},
                               {QStringLiteral("install"), QStringLiteral("Installing the verified artifact")},
                               {QStringLiteral("quiesce"), QStringLiteral("Stopping Stable")},
                               {QStringLiteral("backup"), QStringLiteral("Backing up your data")},
                               {QStringLiteral("trial"), QStringLiteral("Trying the migration on a copy")},
                               {QStringLiteral("migrate"), QStringLiteral("Migrating your data")},
                               {QStringLiteral("activate"), QStringLiteral("Switching Stable")},
                               {QStringLiteral("confirm"), QStringLiteral("Confirming it starts")}},
                              request.value(QStringLiteral("candidate")).toString(), QStringLiteral("Promote %1").arg(request.value(QStringLiteral("label")).toString()));
    }
    if (kind == QLatin1String("rollback")) {
        return startOperation(kind, withApproval,
                              {{QStringLiteral("validate"), QStringLiteral("Checking the previous installation")},
                               {QStringLiteral("quiesce"), QStringLiteral("Stopping Stable")},
                               {QStringLiteral("preserve"), QStringLiteral("Keeping today's data")},
                               {QStringLiteral("restore"), QStringLiteral("Restoring matching data")},
                               {QStringLiteral("activate"), QStringLiteral("Switching Stable")},
                               {QStringLiteral("confirm"), QStringLiteral("Confirming it starts")}},
                              request.value(QStringLiteral("target")).toString(), QStringLiteral("Roll back to %1").arg(request.value(QStringLiteral("label")).toString()));
    }
    if (kind == QLatin1String("recover")) {
        return startOperation(kind, withApproval,
                              {{QStringLiteral("validate"), QStringLiteral("Reading the interrupted Stable change")},
                               {QStringLiteral("restore"), QStringLiteral("Finishing or undoing it")}},
                              QString(), QStringLiteral("Recover an interrupted Stable change"));
    }
    return startOperation(kind, withApproval,
                          {{QStringLiteral("validate"), QStringLiteral("Checking the database")},
                           {QStringLiteral("preserve"), QStringLiteral("Keeping Stable's data")},
                           {QStringLiteral("copy"), QStringLiteral("Copying your data")},
                           {QStringLiteral("migrate"), QStringLiteral("Migrating it")}},
                          QString(), QStringLiteral("Import data into Stable"));
}

QJsonObject Service::promote(const QString &candidate, bool stopStable, bool launchAfter, const QString &reason)
{
    const Result<Installation> found = Registry(m_home).installation(candidate);
    if (!found.ok()) {
        return failure(found.error);
    }
    if (found.value->channel == channelStable) {
        return failure({Errors::invalidArgument, QStringLiteral("%1 is already Stable.").arg(found.value->label)});
    }
    if (found.value->verificationStatus != QLatin1String("passed") || found.value->verifiedArtifactSha256 != found.value->artifactSha256) {
        return failure({Errors::verificationFailed, QStringLiteral("%1 hasn't passed verification.").arg(found.value->label), QStringLiteral("Verify it first.")});
    }
    const QJsonObject request{{QStringLiteral("candidate"), candidate}, {QStringLiteral("artifactSha256"), found.value->artifactSha256},
                              {QStringLiteral("label"), found.value->label}, {QStringLiteral("stopStable"), stopStable},
                              {QStringLiteral("launch"), launchAfter}};
    if (m_actor.agent()) {
        return requestApproval(QStringLiteral("promote"), request, reason);
    }
    return approveAndStart(QStringLiteral("promote"), request, reason);
}

QJsonObject Service::rollback(const QString &requested, bool stopStable, bool launchAfter, const QString &reason)
{
    // No target means the Stable before this one: the last known-good, or
    // the newest earlier Stable that is still installed.
    QString target = requested;
    if (target.isEmpty()) {
        const Result<Registry::Channels> channels = Registry(m_home).channels();
        if (channels.ok()) {
            QStringList earlier{channels.value->lastKnownGood};
            for (const auto &entry : channels.value->history) {
                earlier.append(entry.installation); // newest first
            }
            for (const QString &id : earlier) {
                if (!id.isEmpty() && id != channels.value->stable && Registry(m_home).installation(id).ok()) {
                    target = id;
                    break;
                }
            }
        }
        if (target.isEmpty()) {
            return failure({Errors::notFound, QStringLiteral("There is no earlier Stable to roll back to."),
                            QStringLiteral("Rollback becomes available after a second promotion.")});
        }
    }
    const Result<Installation> found = Registry(m_home).installation(target);
    if (!found.ok()) {
        return failure(found.error);
    }
    const QJsonObject request{{QStringLiteral("target"), target}, {QStringLiteral("label"), found.value->label},
                              {QStringLiteral("stopStable"), stopStable}, {QStringLiteral("launch"), launchAfter}};
    if (m_actor.agent()) {
        return requestApproval(QStringLiteral("rollback"), request, reason);
    }
    return approveAndStart(QStringLiteral("rollback"), request, reason);
}

QJsonObject Service::recover(const QString &requested)
{
    // No operation means the one interrupted change, when there is one.
    QString operationId = requested;
    if (operationId.isEmpty()) {
        const QJsonArray pending = status().value(QStringLiteral("result")).toObject().value(QStringLiteral("recovery")).toArray();
        if (pending.isEmpty()) {
            return failure({Errors::notFound, QStringLiteral("Nothing needs recovery.")});
        }
        if (pending.size() > 1) {
            QStringList ids;
            for (const QJsonValue &v : pending) {
                ids.append(v.toObject().value(QStringLiteral("operation")).toString());
            }
            return failure({Errors::invalidArgument, QStringLiteral("Several changes were interrupted. Name one: %1.").arg(ids.join(QStringLiteral(", ")))});
        }
        operationId = pending.first().toObject().value(QStringLiteral("operation")).toString();
    }
    const QJsonObject request{{QStringLiteral("operation"), operationId}};
    if (m_actor.agent()) {
        return requestApproval(QStringLiteral("recover"), request, QStringLiteral("Interrupted Stable change"));
    }
    return approveAndStart(QStringLiteral("recover"), request, QStringLiteral("Interrupted Stable change"));
}

QJsonObject Service::importDevelopmentData(const QString &database, bool replace)
{
    if (m_actor.agent()) {
        return failure({Errors::unauthorized, QStringLiteral("Only a person can move personal data.")});
    }
    return approveAndStart(QStringLiteral("import"), {{QStringLiteral("database"), QDir::cleanPath(database)}, {QStringLiteral("replace"), replace}},
                           QStringLiteral("Import development data"));
}

QJsonObject Service::decide(const QString &approvalId, bool approve, bool confirmedInteractively)
{
    if (m_actor.agent()) {
        return failure({Errors::unauthorized, QStringLiteral("Agents can't approve requests, including their own.")});
    }
    if (!confirmedInteractively) {
        return failure({Errors::approvalRequired, QStringLiteral("Approving needs a person's confirmation in the Forge window or at an interactive terminal.")});
    }
    Approvals approvals(m_home);
    Result<Approval> found = approvals.load(approvalId);
    if (!found.ok()) {
        return failure(found.error);
    }
    if (found.value->state != QLatin1String("pending")) {
        return failure({Errors::conflict, QStringLiteral("Request %1 is already %2.").arg(approvalId, found.value->state)});
    }
    if (!approve) {
        found.value->state = QStringLiteral("rejected");
        found.value->decidedAt = nowIso();
        found.value->decidedBy = m_actor.name.isEmpty() ? QStringLiteral("person") : m_actor.name;
        approvals.save(*found.value);
        return ok(QJsonObject{{QStringLiteral("approval"), approvalId}, {QStringLiteral("state"), found.value->state}});
    }
    // Re-check what it asks for now: a stale request (a candidate rebuilt
    // or changed since) is refused, not approved.
    if (found.value->kind == QLatin1String("promote")) {
        const Result<Installation> candidate = Registry(m_home).installation(found.value->request.value(QStringLiteral("candidate")).toString());
        if (!candidate.ok() || candidate.value->artifactSha256 != found.value->request.value(QStringLiteral("artifactSha256")).toString()) {
            found.value->state = QStringLiteral("expired");
            approvals.save(*found.value);
            return failure({Errors::conflict, QStringLiteral("The candidate changed since it was requested; the request expired.")});
        }
    }
    found.value->state = QStringLiteral("used");
    found.value->decidedAt = nowIso();
    found.value->decidedBy = m_actor.name.isEmpty() ? QStringLiteral("person") : m_actor.name;
    approvals.save(*found.value);
    return approveAndStart(found.value->kind, found.value->request, QStringLiteral("Approved request %1 from %2").arg(approvalId, found.value->requestedBy.name));
}

QJsonObject Service::cleanup(const QJsonArray &itemIds)
{
    const QJsonObject plan = cleanupPlan();
    if (!plan.value(QStringLiteral("ok")).toBool()) return plan;
    const QJsonArray items = plan.value(QStringLiteral("result")).toObject().value(QStringLiteral("items")).toArray();
    QJsonArray chosen;
    QSet<QString> wanted;
    for (const QJsonValue &v : itemIds) {
        wanted.insert(v.toString());
    }
    for (const QJsonValue &v : items) {
        const QJsonObject item = v.toObject();
        if (!wanted.contains(item.value(QStringLiteral("id")).toString())) {
            continue;
        }
        if (m_actor.agent()) {
            const Result<Installation> i = Registry(m_home).installation(item.value(QStringLiteral("installation")).toString());
            if (!i.ok() || i.value->channel != channelExperimental) {
                return failure({Errors::unauthorized, QStringLiteral("Agents can remove Experimental builds only.")});
            }
        }
        chosen.append(item);
        wanted.remove(item.value(QStringLiteral("id")).toString());
    }
    if (!wanted.isEmpty()) {
        return failure({Errors::invalidArgument, QStringLiteral("Not in the cleanup plan (protected or unknown): %1").arg(QStringList(wanted.values()).join(QStringLiteral(", ")))});
    }
    if (chosen.isEmpty()) {
        return failure({Errors::invalidArgument, QStringLiteral("Nothing to remove.")});
    }
    return startOperation(QStringLiteral("cleanup"), {{QStringLiteral("items"), chosen}}, {{QStringLiteral("remove"), QStringLiteral("Removing")}}, QString(),
                          QStringLiteral("Clean up %1 items").arg(chosen.size()));
}

QJsonObject Service::remove(const QString &id)
{
    const Result<Installation> found = Registry(m_home).installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    if (m_actor.agent() && found.value->channel != channelExperimental) {
        return failure({Errors::unauthorized, QStringLiteral("Agents can remove Experimental builds only.")});
    }
    const QString reason = protectedReason(*found.value);
    if (!reason.isEmpty() || found.value->channel == channelStable) {
        return failure({Errors::conflict, QStringLiteral("%1 can't be removed: %2.").arg(found.value->label, reason.isEmpty() ? QStringLiteral("it is a Stable installation") : reason)});
    }
    QJsonObject item{{QStringLiteral("id"), QStringLiteral("install:") + id}, {QStringLiteral("kind"), QStringLiteral("installation")},
                     {QStringLiteral("area"), QStringLiteral("installs")}, {QStringLiteral("path"), found.value->root(m_home)},
                     {QStringLiteral("installation"), id}, {QStringLiteral("bytes"), found.value->artifactBytes}};
    if (found.value->profileMode == QLatin1String("directory") && m_home.manages(m_home.profilesDir(), found.value->profilePath)) {
        item.insert(QStringLiteral("profile"), found.value->profilePath);
    }
    const auto paths = stableProfilePaths();
    if (!paths.ok()) return failure(paths.error);
    if (touchesStable(item, *paths.value)) {
        return failure({Errors::conflict, QStringLiteral("This installation overlaps Stable's profile.")});
    }
    const QJsonArray items{item};
    return startOperation(QStringLiteral("cleanup"), {{QStringLiteral("items"), items}}, {{QStringLiteral("remove"), QStringLiteral("Removing")}}, id,
                          QStringLiteral("Remove %1").arg(found.value->label));
}

QJsonObject Service::setPinned(const QString &id, bool pinned)
{
    if (m_actor.agent()) {
        return failure({Errors::unauthorized, QStringLiteral("Only a person can pin installations.")});
    }
    Registry registry(m_home);
    Result<Installation> found = registry.installation(id);
    if (!found.ok()) {
        return failure(found.error);
    }
    found.value->pinned = pinned;
    registry.save(*found.value);
    return ok(QJsonObject{{QStringLiteral("installation"), id}, {QStringLiteral("pinned"), pinned}});
}

QJsonObject Service::updateSettings(const QJsonObject &changes)
{
    if (m_actor.agent()) {
        return failure({Errors::unauthorized, QStringLiteral("Only a person can change Forge's settings.")});
    }
    QLockFile lock(QDir(m_home.locksDir()).filePath(QStringLiteral("stable.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(2000)) return failure({Errors::conflict, QStringLiteral("Stable is busy.")});
    const auto existing = loadSettings(m_home);
    if (!existing.ok()) return failure(existing.error);
    QJsonObject current = existing.value->toJson();
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        if (it.key() == QLatin1String("limits") || it.key() == QLatin1String("stableProfile") || it.key() == QLatin1String("buildEnvironment")) {
            QJsonObject merged = current.value(it.key()).toObject();
            const QJsonObject incoming = it.value().toObject();
            for (auto inner = incoming.begin(); inner != incoming.end(); ++inner) {
                merged.insert(inner.key(), inner.value());
            }
            current.insert(it.key(), merged);
        } else if (it.key() == QLatin1String("repository") || it.key() == QLatin1String("remote") || it.key() == QLatin1String("desktopShortcut")) {
            current.insert(it.key(), it.value());
        } else {
            return failure({Errors::invalidArgument, QStringLiteral("Unknown setting %1.").arg(it.key())});
        }
    }
    Settings next = Settings::fromJson(current);
    if (changes.contains(QStringLiteral("stableProfile")) && next.stableProfileMode == QLatin1String("directory")) {
        if (!QDir::isAbsolutePath(next.stableProfilePath) || Home::pathsOverlap(next.stableProfilePath, m_home.root())) {
            return failure({Errors::invalidArgument, QStringLiteral("Choose a dedicated absolute Stable profile directory outside the Forge home.")});
        }
    }
    if (!next.repository.isEmpty()) {
        next.repository = QDir::cleanPath(QDir(next.repository).absolutePath());
    }
    QString error;
    if (!saveSettings(m_home, next, &error)) {
        return failure({Errors::storage, error});
    }
    return settings();
}
} // namespace Forge
