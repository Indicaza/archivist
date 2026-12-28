#include "forge_records.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <QSet>

namespace Forge
{
namespace
{
const QString settingsFormat = QStringLiteral("forge-settings/1");
const QString installationFormat = QStringLiteral("forge-installation/1");
const QString channelsFormat = QStringLiteral("forge-channels/1");
const QString operationFormat = QStringLiteral("forge-operation/1");
const QString approvalFormat = QStringLiteral("forge-approval/1");

QString str(const QJsonObject &o, const char *key)
{
    return o.value(QLatin1String(key)).toString();
}
} // namespace

bool validChannel(const QString &channel)
{
    return channel == channelStable || channel == channelPreview || channel == channelExperimental;
}

// ---- Settings ---------------------------------------------------------------

QJsonObject Settings::toJson() const
{
    return {
        {QStringLiteral("format"), settingsFormat},
        {QStringLiteral("repository"), repository},
        {QStringLiteral("remote"), remote},
        {QStringLiteral("stableProfile"), QJsonObject{{QStringLiteral("mode"), stableProfileMode}, {QStringLiteral("path"), stableProfilePath}}},
        {QStringLiteral("limits"), QJsonObject{{QStringLiteral("buildParallelism"), buildParallelism},
                                               {QStringLiteral("concurrentBuilds"), concurrentBuilds},
                                               {QStringLiteral("keepWorkSlots"), keepWorkSlots},
                                               {QStringLiteral("keepExperimental"), keepExperimental}}},
        {QStringLiteral("buildEnvironment"), buildEnvironment},
        {QStringLiteral("desktopShortcut"), desktopShortcut},
    };
}

Settings Settings::fromJson(const QJsonObject &object)
{
    Settings s;
    s.repository = str(object, "repository");
    if (!str(object, "remote").isEmpty()) {
        s.remote = str(object, "remote");
    }
    const QJsonObject stable = object.value(QStringLiteral("stableProfile")).toObject();
    if (str(stable, "mode") == QLatin1String("directory")) {
        s.stableProfileMode = QStringLiteral("directory");
        s.stableProfilePath = str(stable, "path");
    }
    const QJsonObject limits = object.value(QStringLiteral("limits")).toObject();
    s.buildParallelism = qBound(0, limits.value(QStringLiteral("buildParallelism")).toInt(0), 256);
    s.concurrentBuilds = qBound(1, limits.value(QStringLiteral("concurrentBuilds")).toInt(1), 8);
    s.keepWorkSlots = qBound(1, limits.value(QStringLiteral("keepWorkSlots")).toInt(3), 32);
    s.keepExperimental = qBound(0, limits.value(QStringLiteral("keepExperimental")).toInt(6), 100);
    s.buildEnvironment = object.value(QStringLiteral("buildEnvironment")).toObject();
    s.desktopShortcut = object.value(QStringLiteral("desktopShortcut")).toBool(true);
    return s;
}

int Settings::effectiveParallelism() const
{
    if (buildParallelism > 0) {
        return buildParallelism;
    }
    // Leave room for the Stable app the person is using.
    return qMax(1, QThread::idealThreadCount() - 2);
}

Result<Settings> loadSettings(const Home &home)
{
    const Result<QJsonObject> read = readJson(home.settingsFile());
    if (!read.ok()) {
        return Result<Settings>::fail(read.error);
    }
    return Result<Settings>::ok(Settings::fromJson(*read.value));
}

bool saveSettings(const Home &home, const Settings &settings, QString *error)
{
    return writeJson(home.settingsFile(), settings.toJson(), error);
}

// ---- Installations --------------------------------------------------------

QJsonObject Installation::toJson() const
{
    return {
        {QStringLiteral("format"), installationFormat},
        {QStringLiteral("id"), id},
        {QStringLiteral("channel"), channel},
        {QStringLiteral("label"), label},
        {QStringLiteral("createdAt"), createdAt},
        {QStringLiteral("state"), state},
        {QStringLiteral("brokenReason"), brokenReason},
        {QStringLiteral("buildOperation"), buildOperation},
        {QStringLiteral("promotedFrom"), promotedFrom},
        {QStringLiteral("profile"), QJsonObject{{QStringLiteral("mode"), profileMode}, {QStringLiteral("path"), profilePath}}},
        {QStringLiteral("executable"), executable},
        {QStringLiteral("artifact"), QJsonObject{{QStringLiteral("sha256"), artifactSha256}, {QStringLiteral("bytes"), artifactBytes}}},
        {QStringLiteral("manifestSha256"), manifestSha256},
        {QStringLiteral("lastLaunchAt"), lastLaunchAt},
        {QStringLiteral("verification"), QJsonObject{{QStringLiteral("operation"), latestVerification},
                                                     {QStringLiteral("status"), verificationStatus},
                                                     {QStringLiteral("artifactSha256"), verifiedArtifactSha256}}},
        {QStringLiteral("pinned"), pinned},
        {QStringLiteral("source"), source},
        {QStringLiteral("latestSchema"), latestSchema},
    };
}

Result<Installation> Installation::fromJson(const QJsonObject &o)
{
    if (str(o, "format") != installationFormat) {
        return Result<Installation>::fail(Errors::integrity, QStringLiteral("Unknown installation record format."));
    }
    Installation i;
    i.id = str(o, "id");
    i.channel = str(o, "channel");
    if (!validId(i.id) || !validChannel(i.channel)) {
        return Result<Installation>::fail(Errors::integrity, QStringLiteral("Installation record has an invalid id or channel."));
    }
    i.label = str(o, "label");
    i.createdAt = str(o, "createdAt");
    i.state = str(o, "state").isEmpty() ? QStringLiteral("ready") : str(o, "state");
    i.brokenReason = str(o, "brokenReason");
    i.buildOperation = str(o, "buildOperation");
    i.promotedFrom = str(o, "promotedFrom");
    const QJsonObject profile = o.value(QStringLiteral("profile")).toObject();
    i.profileMode = str(profile, "mode");
    i.profilePath = str(profile, "path");
    i.executable = str(o, "executable");
    // Executables are always inside the installation folder.
    if (i.executable.isEmpty() || QDir::isAbsolutePath(i.executable) || i.executable.contains(QStringLiteral(".."))) {
        return Result<Installation>::fail(Errors::integrity, QStringLiteral("Installation %1 names an executable outside its folder.").arg(i.id));
    }
    const QJsonObject artifact = o.value(QStringLiteral("artifact")).toObject();
    i.artifactSha256 = str(artifact, "sha256");
    i.artifactBytes = artifact.value(QStringLiteral("bytes")).toInteger();
    i.manifestSha256 = str(o, "manifestSha256");
    i.lastLaunchAt = str(o, "lastLaunchAt");
    const QJsonObject verification = o.value(QStringLiteral("verification")).toObject();
    i.latestVerification = str(verification, "operation");
    i.verificationStatus = str(verification, "status");
    i.verifiedArtifactSha256 = str(verification, "artifactSha256");
    i.pinned = o.value(QStringLiteral("pinned")).toBool();
    i.source = o.value(QStringLiteral("source")).toObject();
    i.latestSchema = o.value(QStringLiteral("latestSchema")).toInt();
    return Result<Installation>::ok(i);
}

QString Installation::root(const Home &home) const
{
    return QDir(home.installsDir()).filePath(id);
}

QString Installation::executablePath(const Home &home) const
{
    return QDir::cleanPath(QDir(root(home)).filePath(executable));
}

QString Installation::profileDirectory(const Home &home) const
{
    Q_UNUSED(home);
    return profilePath;
}

Registry::Registry(Home home) : m_home(std::move(home)) {}

QList<Installation> Registry::installations(QStringList *damaged) const
{
    QList<Installation> list;
    const QStringList files = QDir(m_home.installationsDir()).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString &file : files) {
        const Result<QJsonObject> read = readJson(QDir(m_home.installationsDir()).filePath(file));
        const Result<Installation> parsed = read.ok() ? Installation::fromJson(*read.value) : Result<Installation>::fail(read.error);
        if (parsed.ok() && parsed.value->id + QStringLiteral(".json") == file) {
            list.append(*parsed.value);
        } else if (damaged) {
            damaged->append(file);
        }
    }
    std::sort(list.begin(), list.end(), [](const Installation &a, const Installation &b) { return a.createdAt > b.createdAt; });
    return list;
}

Result<Installation> Registry::installation(const QString &id) const
{
    if (!validId(id)) {
        return Result<Installation>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not an installation id.").arg(id));
    }
    const QString path = QDir(m_home.installationsDir()).filePath(id + QStringLiteral(".json"));
    if (!QFileInfo::exists(path)) {
        return Result<Installation>::fail(Errors::notFound, QStringLiteral("There is no installation %1.").arg(id));
    }
    const Result<QJsonObject> read = readJson(path);
    if (!read.ok()) {
        return Result<Installation>::fail(read.error);
    }
    Result<Installation> parsed = Installation::fromJson(*read.value);
    if (parsed.ok() && parsed.value->id != id) {
        return Result<Installation>::fail(Errors::integrity, QStringLiteral("The record for %1 names another installation.").arg(id));
    }
    return parsed;
}

bool Registry::save(const Installation &installation, QString *error) const
{
    return writeJson(QDir(m_home.installationsDir()).filePath(installation.id + QStringLiteral(".json")), installation.toJson(), error);
}

bool Registry::forget(const QString &id, QString *error) const
{
    if (!validId(id)) {
        if (error) {
            *error = QStringLiteral("Invalid id.");
        }
        return false;
    }
    return QFile::remove(QDir(m_home.installationsDir()).filePath(id + QStringLiteral(".json")));
}

Result<Registry::Channels> Registry::channels() const
{
    const Result<QJsonObject> read = readJson(m_home.channelsFile());
    if (!read.ok()) {
        return Result<Channels>::fail(read.error);
    }
    const QJsonObject o = *read.value;
    Channels c;
    if (o.isEmpty()) {
        return Result<Channels>::ok(c);
    }
    if (str(o, "format") != channelsFormat) {
        return Result<Channels>::fail(Errors::integrity, QStringLiteral("The channel record has an unknown format."));
    }
    c.stable = str(o, "stable");
    c.lastKnownGood = str(o, "lastKnownGood");
    for (const QJsonValue &value : o.value(QStringLiteral("history")).toArray()) {
        const QJsonObject e = value.toObject();
        c.history.append({str(e, "installation"), str(e, "activatedAt"), str(e, "operation"), str(e, "backup")});
    }
    if ((!c.stable.isEmpty() && !validId(c.stable)) || (!c.lastKnownGood.isEmpty() && !validId(c.lastKnownGood))) {
        return Result<Channels>::fail(Errors::integrity, QStringLiteral("The channel record names an invalid installation."));
    }
    return Result<Channels>::ok(c);
}

bool Registry::saveChannels(const Channels &c, QString *error) const
{
    QJsonArray history;
    for (const StableHistoryEntry &e : c.history) {
        history.append(QJsonObject{{QStringLiteral("installation"), e.installation}, {QStringLiteral("activatedAt"), e.activatedAt},
                                   {QStringLiteral("operation"), e.operation}, {QStringLiteral("backup"), e.backup}});
    }
    return writeJson(m_home.channelsFile(),
                     {{QStringLiteral("format"), channelsFormat}, {QStringLiteral("stable"), c.stable},
                      {QStringLiteral("lastKnownGood"), c.lastKnownGood}, {QStringLiteral("history"), history}},
                     error);
}

// ---- Operations -----------------------------------------------------------

bool operationFinished(const QString &state)
{
    return state == opSucceeded || state == opFailed || state == opCancelled || state == opInterrupted;
}

Actor Actor::fromJson(const QJsonObject &object)
{
    Actor a;
    a.kind = str(object, "kind") == QLatin1String("agent") ? QStringLiteral("agent") : QStringLiteral("human");
    a.name = str(object, "name");
    return a;
}

QJsonObject Operation::toJson() const
{
    QJsonArray stageList;
    for (const Stage &s : stages) {
        QJsonObject o{{QStringLiteral("id"), s.id}, {QStringLiteral("label"), s.label}, {QStringLiteral("state"), s.state},
                      {QStringLiteral("startedAt"), s.startedAt}, {QStringLiteral("endedAt"), s.endedAt},
                      {QStringLiteral("detail"), s.detail}};
        if (s.total > 0) {
            o.insert(QStringLiteral("done"), s.done);
            o.insert(QStringLiteral("total"), s.total);
        }
        stageList.append(o);
    }
    QJsonObject o{
        {QStringLiteral("format"), operationFormat},
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("state"), state},
        {QStringLiteral("actor"), actor.toJson()},
        {QStringLiteral("request"), request},
        {QStringLiteral("stages"), stageList},
        {QStringLiteral("createdAt"), createdAt},
        {QStringLiteral("startedAt"), startedAt},
        {QStringLiteral("endedAt"), endedAt},
        {QStringLiteral("workerPid"), workerPid},
        {QStringLiteral("installation"), installation},
        {QStringLiteral("result"), result},
        {QStringLiteral("summary"), summary},
    };
    if (error.isError()) {
        o.insert(QStringLiteral("error"), error.toJson());
    }
    return o;
}

Result<Operation> Operation::fromJson(const QJsonObject &o)
{
    if (str(o, "format") != operationFormat || !validId(str(o, "id"))) {
        return Result<Operation>::fail(Errors::integrity, QStringLiteral("Unknown or damaged operation record."));
    }
    Operation op;
    op.id = str(o, "id");
    op.kind = str(o, "kind");
    op.state = str(o, "state");
    op.actor = Actor::fromJson(o.value(QStringLiteral("actor")).toObject());
    op.request = o.value(QStringLiteral("request")).toObject();
    for (const QJsonValue &v : o.value(QStringLiteral("stages")).toArray()) {
        const QJsonObject s = v.toObject();
        Stage stage;
        stage.id = str(s, "id");
        stage.label = str(s, "label");
        stage.state = str(s, "state");
        stage.startedAt = str(s, "startedAt");
        stage.endedAt = str(s, "endedAt");
        stage.detail = str(s, "detail");
        stage.done = s.value(QStringLiteral("done")).toInt(-1);
        stage.total = s.value(QStringLiteral("total")).toInt(-1);
        op.stages.append(stage);
    }
    op.createdAt = str(o, "createdAt");
    op.startedAt = str(o, "startedAt");
    op.endedAt = str(o, "endedAt");
    op.workerPid = o.value(QStringLiteral("workerPid")).toInteger();
    op.installation = str(o, "installation");
    op.result = o.value(QStringLiteral("result")).toObject();
    op.error = Error::fromJson(o.value(QStringLiteral("error")).toObject());
    op.summary = str(o, "summary");
    return Result<Operation>::ok(op);
}

Stage *Operation::stage(const QString &stageId)
{
    for (Stage &s : stages) {
        if (s.id == stageId) {
            return &s;
        }
    }
    return nullptr;
}

qint64 Operation::elapsedMs() const
{
    const QDateTime start = parseIso(startedAt.isEmpty() ? createdAt : startedAt);
    const QDateTime end = endedAt.isEmpty() ? QDateTime::currentDateTimeUtc() : parseIso(endedAt);
    return start.isValid() && end.isValid() ? start.msecsTo(end) : 0;
}

Operations::Operations(Home home) : m_home(std::move(home)) {}

QString Operations::folder(const QString &id) const
{
    return QDir(m_home.operationsDir()).filePath(id);
}

Result<Operation> Operations::create(const QString &kind, const Actor &actor, const QJsonObject &request, const QList<Stage> &stages)
{
    Operation op;
    op.id = QStringLiteral("op-%1-%2").arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss")), randomToken(4));
    op.kind = kind;
    op.actor = actor;
    op.request = request;
    op.stages = stages;
    op.createdAt = nowIso();
    if (!QDir().mkpath(folder(op.id))) {
        return Result<Operation>::fail(Errors::storage, QStringLiteral("Can't create the operation folder."));
    }
    QString error;
    if (!save(op, &error)) {
        return Result<Operation>::fail(Errors::storage, error);
    }
    return Result<Operation>::ok(op);
}

Result<Operation> Operations::load(const QString &id) const
{
    if (!validId(id)) {
        return Result<Operation>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not an operation id.").arg(id));
    }
    const QString path = folder(id) + QStringLiteral("/operation.json");
    if (!QFileInfo::exists(path)) {
        return Result<Operation>::fail(Errors::notFound, QStringLiteral("There is no operation %1.").arg(id));
    }
    const Result<QJsonObject> read = readJson(path);
    if (!read.ok()) {
        return Result<Operation>::fail(read.error);
    }
    Result<Operation> op = Operation::fromJson(*read.value);
    if (op.ok() && op.value->id != id) {
        return Result<Operation>::fail(Errors::integrity, QStringLiteral("The record for %1 names another operation.").arg(id));
    }
    return op;
}

bool Operations::save(const Operation &operation, QString *error) const
{
    return writeJson(folder(operation.id) + QStringLiteral("/operation.json"), operation.toJson(), error);
}

QList<Operation> Operations::list(int limit, bool includeUnresolved) const
{
    QList<Operation> ops;
    const QStringList ids = QDir(m_home.operationsDir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    // Polling needs older unfinished journals too. Only skip immutable terminal
    // records already read by this thread. A fresh process scans once.
    static thread_local QSet<QString> closed;
    QSet<QString> stillClosed;
    for (const QString &id : ids) {
        const bool older = limit > 0 && ops.size() >= limit;
        if (older && !includeUnresolved) break;
        if (older && closed.contains(folder(id))) {
            stillClosed.insert(folder(id));
            continue;
        }
        const auto op = load(id);
        if (!op.ok()) continue;
        const bool pending = !operationFinished(op.value->state)
            || (op.value->state == opInterrupted && !op.value->result.contains(QStringLiteral("recoveredBy"))
                && (op.value->kind == QLatin1String("promote") || op.value->result.value(QStringLiteral("recoveryArmed")).toBool()));
        if (includeUnresolved && !pending) stillClosed.insert(folder(id));
        if (!older || pending) ops.append(*op.value);
    }
    if (includeUnresolved) closed.swap(stillClosed);
    return ops;
}

bool Operations::requestCancel(const QString &id) const
{
    if (!validId(id) || !QFileInfo(folder(id)).isDir()) {
        return false;
    }
    return writeText(folder(id) + QStringLiteral("/cancel-requested"), nowIso().toUtf8());
}

bool Operations::cancelRequested(const QString &id) const
{
    return QFileInfo::exists(folder(id) + QStringLiteral("/cancel-requested"));
}

bool Operations::settleIfStale(Operation &operation) const
{
    if (operation.state != opRunning) {
        return false;
    }
    if (operation.workerPid > 0 && Processes::alive(operation.workerPid)) {
        return false;
    }
    operation.state = opInterrupted;
    operation.endedAt = nowIso();
    for (Stage &s : operation.stages) {
        if (s.state == QLatin1String("running")) {
            s.state = QStringLiteral("failed");
            s.endedAt = operation.endedAt;
            s.detail = QStringLiteral("Interrupted: Forge's worker stopped before this finished.");
        }
    }
    if (!operation.error.isError()) {
        operation.error = {Errors::internal, QStringLiteral("The operation was interrupted (the worker process exited)."),
                           operation.kind == QLatin1String("promote") || operation.kind == QLatin1String("rollback")
                               ? QStringLiteral("Open Recovery to check Stable and finish or undo the change.")
                               : QStringLiteral("Retry it.")};
    }
    save(operation);
    return true;
}

// ---- Approvals --------------------------------------------------------------

QJsonObject Approval::toJson() const
{
    return {{QStringLiteral("format"), approvalFormat}, {QStringLiteral("id"), id}, {QStringLiteral("kind"), kind},
            {QStringLiteral("state"), state}, {QStringLiteral("request"), request}, {QStringLiteral("requestedBy"), requestedBy.toJson()},
            {QStringLiteral("requestedAt"), requestedAt}, {QStringLiteral("decidedAt"), decidedAt},
            {QStringLiteral("decidedBy"), decidedBy}, {QStringLiteral("reason"), reason}, {QStringLiteral("operation"), operation}};
}

Result<Approval> Approval::fromJson(const QJsonObject &o)
{
    if (str(o, "format") != approvalFormat || !validId(str(o, "id"))) {
        return Result<Approval>::fail(Errors::integrity, QStringLiteral("Unknown or damaged approval record."));
    }
    Approval a;
    a.id = str(o, "id");
    a.kind = str(o, "kind");
    a.state = str(o, "state");
    a.request = o.value(QStringLiteral("request")).toObject();
    a.requestedBy = Actor::fromJson(o.value(QStringLiteral("requestedBy")).toObject());
    a.requestedAt = str(o, "requestedAt");
    a.decidedAt = str(o, "decidedAt");
    a.decidedBy = str(o, "decidedBy");
    a.reason = str(o, "reason");
    a.operation = str(o, "operation");
    return Result<Approval>::ok(a);
}

Approvals::Approvals(Home home) : m_home(std::move(home)) {}

Result<Approval> Approvals::create(const QString &kind, const QJsonObject &request, const Actor &actor, const QString &reason)
{
    Approval a;
    a.id = QStringLiteral("ap-%1-%2").arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss")), randomToken(4));
    a.kind = kind;
    a.request = request;
    a.requestedBy = actor;
    a.requestedAt = nowIso();
    a.reason = reason;
    QString error;
    if (!save(a, &error)) {
        return Result<Approval>::fail(Errors::storage, error);
    }
    return Result<Approval>::ok(a);
}

Result<Approval> Approvals::load(const QString &id) const
{
    if (!validId(id)) {
        return Result<Approval>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not an approval id.").arg(id));
    }
    const QString path = QDir(m_home.approvalsDir()).filePath(id + QStringLiteral(".json"));
    if (!QFileInfo::exists(path)) {
        return Result<Approval>::fail(Errors::notFound, QStringLiteral("There is no approval request %1.").arg(id));
    }
    const Result<QJsonObject> read = readJson(path);
    return read.ok() ? Approval::fromJson(*read.value) : Result<Approval>::fail(read.error);
}

bool Approvals::save(const Approval &approval, QString *error) const
{
    return writeJson(QDir(m_home.approvalsDir()).filePath(approval.id + QStringLiteral(".json")), approval.toJson(), error);
}

QList<Approval> Approvals::list() const
{
    QList<Approval> list;
    const QStringList files = QDir(m_home.approvalsDir()).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name | QDir::Reversed);
    for (const QString &file : files) {
        Result<Approval> a = load(file.chopped(5));
        if (a.ok()) {
            list.append(*a.value);
        }
    }
    return list;
}
} // namespace Forge
