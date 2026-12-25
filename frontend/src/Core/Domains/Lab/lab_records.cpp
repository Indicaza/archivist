#include "Core/Domains/Lab/lab_records.h"

#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Observatory/observatory_records.h"

#include <QDateTime>
#include <QDir>
#include <QHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#endif

namespace Lab::Records
{
namespace
{
QString repositoryExperiments()
{
#ifdef ARCHIVIST_REPOSITORY_ROOT
    return QDir(QStringLiteral(ARCHIVIST_REPOSITORY_ROOT)).filePath(QStringLiteral("lab/experiments"));
#else
    return {};
#endif
}
} // namespace

bool isActive(const QString &status)
{
    return status == queued || status == preparing || status == running || status == evaluating;
}

QString defaultRoot()
{
    const QString fromEnvironment = qEnvironmentVariable("ARCHIVIST_LAB_DIR");
    if (!fromEnvironment.isEmpty()) {
        return QDir(fromEnvironment).absolutePath();
    }
    return QDir(Observatory::defaultRoot()).filePath(QStringLiteral("lab"));
}

QString newRunId()
{
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss"));
    return QStringLiteral("lab-%1-%2").arg(stamp).arg(QRandomGenerator::global()->bounded(0x1000000), 6, 16, QLatin1Char('0'));
}

bool isRunId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^lab-[0-9]{8}T[0-9]{6}-[0-9a-f]{6}$"));
    return pattern.match(id).hasMatch();
}

bool isTrialId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^t[0-9]{4,6}$"));
    return pattern.match(id).hasMatch();
}

QString runDirectory(const QString &root, const QString &runId)
{
    return QDir(root).filePath(QStringLiteral("runs/") + runId);
}

bool writeJson(const QString &path, const QVariant &value)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QJsonValue json = QJsonValue::fromVariant(value);
    file.write(json.isArray() ? QJsonDocument(json.toArray()).toJson(QJsonDocument::Indented) : QJsonDocument(json.toObject()).toJson(QJsonDocument::Indented));
    return file.commit();
}

std::optional<QVariantMap> readJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) {
        return std::nullopt;
    }
    return document.object().toVariantMap();
}

bool writeText(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(text.toUtf8());
    return file.commit();
}

QString readText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void appendLine(const QString &path, const QVariantMap &value)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) {
        return;
    }
    // A line cut short by a crash must not swallow the next one: start on a
    // fresh line whenever the file doesn't end with one.
    QByteArray line = QJsonDocument(QJsonObject::fromVariantMap(value)).toJson(QJsonDocument::Compact) + '\n';
    if (file.size() > 0 && file.seek(file.size() - 1) && file.read(1) != "\n") {
        line.prepend('\n');
    }
    file.seek(file.size());
    file.write(line);
    file.flush();
}

QVariantList readLines(const QString &path)
{
    QVariantList out;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return out;
    }
    for (const QByteArray &line : file.readAll().split('\n')) {
        if (line.trimmed().isEmpty()) {
            continue;
        }
        const QJsonDocument document = QJsonDocument::fromJson(line);
        if (document.isObject()) {
            out.append(document.object().toVariantMap());
        }
    }
    return out;
}

bool processAlive(qint64 pid)
{
    if (pid <= 0) {
        return false;
    }
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!process) {
        return false;
    }
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
#else
    return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

std::optional<QVariantMap> readRun(const QString &root, const QString &runId)
{
    if (!isRunId(runId)) {
        return std::nullopt;
    }
    auto run = readJson(QDir(runDirectory(root, runId)).filePath(QStringLiteral("run.json")));
    if (!run) {
        return std::nullopt;
    }
    const QString status = run->value(QStringLiteral("status")).toString();
    // A queued run has no process until its runner starts; give it a moment.
    const bool starting = status == queued && !run->contains(QStringLiteral("pid"))
                          && QDateTime::fromString(run->value(QStringLiteral("createdAt")).toString(), Qt::ISODateWithMs).secsTo(QDateTime::currentDateTimeUtc()) < 120;
    if (isActive(status) && !starting && !processAlive(run->value(QStringLiteral("pid")).toLongLong())) {
        run->insert(QStringLiteral("status"), interrupted);
        run->insert(QStringLiteral("statusNote"), QStringLiteral("The run's process is gone. `archivist-lab resume %1` finishes it.").arg(runId));
    }
    run->insert(QStringLiteral("cancelRequested"), cancelRequested(root, runId));
    return run;
}

QVariantList listRuns(const QString &root, int limit)
{
    QStringList ids = QDir(QDir(root).filePath(QStringLiteral("runs"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
    QVariantList out;
    for (const QString &id : std::as_const(ids)) {
        if (out.size() >= limit) {
            break;
        }
        const auto run = readRun(root, id);
        if (!run) {
            continue;
        }
        QVariantList verdicts;
        if (const auto result = results(root, id)) {
            for (const QVariant &item : result->value(QStringLiteral("comparisons")).toList()) {
                verdicts.append(QVariantMap{{QStringLiteral("candidateId"), item.toMap().value(QStringLiteral("candidateId"))},
                                            {QStringLiteral("label"), item.toMap().value(QStringLiteral("label"))},
                                            {QStringLiteral("verdict"), item.toMap().value(QStringLiteral("verdict"))}});
            }
        }
        out.append(QVariantMap{
            {QStringLiteral("runId"), id},
            {QStringLiteral("experimentId"), run->value(QStringLiteral("experimentId"))},
            {QStringLiteral("title"), run->value(QStringLiteral("title"))},
            {QStringLiteral("status"), run->value(QStringLiteral("status"))},
            {QStringLiteral("createdAt"), run->value(QStringLiteral("createdAt"))},
            {QStringLiteral("finishedAt"), run->value(QStringLiteral("finishedAt"))},
            {QStringLiteral("progress"), run->value(QStringLiteral("progress"))},
            {QStringLiteral("usage"), run->value(QStringLiteral("usage"))},
            {QStringLiteral("startedBy"), run->value(QStringLiteral("startedBy"))},
            {QStringLiteral("verdicts"), verdicts},
        });
    }
    return out;
}

std::optional<QVariantMap> results(const QString &root, const QString &runId)
{
    if (!isRunId(runId)) {
        return std::nullopt;
    }
    return readJson(QDir(runDirectory(root, runId)).filePath(QStringLiteral("results.json")));
}

std::optional<QVariantMap> trial(const QString &root, const QString &runId, const QString &trialId)
{
    if (!isRunId(runId) || !isTrialId(trialId)) {
        return std::nullopt;
    }
    return readJson(QDir(runDirectory(root, runId)).filePath(QStringLiteral("trials/%1.json").arg(trialId)));
}

QVariantList trialSummaries(const QString &root, const QString &runId)
{
    if (!isRunId(runId)) {
        return {};
    }
    // A resumed run appends a trial again after it was cancelled or
    // stopped; the latest line is the trial's result.
    const QVariantList lines = readLines(QDir(runDirectory(root, runId)).filePath(QStringLiteral("trials.jsonl")));
    QVariantList out;
    QHash<QString, int> at;
    for (const QVariant &line : lines) {
        const QString id = line.toMap().value(QStringLiteral("trialId")).toString();
        if (at.contains(id)) {
            out[at.value(id)] = line;
        } else {
            at.insert(id, out.size());
            out.append(line);
        }
    }
    return out;
}

void requestCancel(const QString &root, const QString &runId)
{
    if (!isRunId(runId)) {
        return;
    }
    writeText(QDir(runDirectory(root, runId)).filePath(QStringLiteral("cancel-requested")), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
}

bool cancelRequested(const QString &root, const QString &runId)
{
    return isRunId(runId) && QFileInfo::exists(QDir(runDirectory(root, runId)).filePath(QStringLiteral("cancel-requested")));
}

QStringList experimentFolders(const QString &root)
{
    QStringList folders;
    const QString repository = repositoryExperiments();
    if (!repository.isEmpty()) {
        folders.append(repository);
    }
    folders.append(QDir(root).filePath(QStringLiteral("experiments")));
    return folders;
}

QVariantList listExperiments(const QString &root)
{
    QVariantList out;
    const QString repository = repositoryExperiments();
    for (const QString &folder : experimentFolders(root)) {
        const QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("*.yaml"), QStringLiteral("*.yml"), QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            Issue error;
            const auto definition = parseDefinition(readText(file.absoluteFilePath()), &error);
            QVariantMap entry{
                {QStringLiteral("path"), file.absoluteFilePath()},
                {QStringLiteral("source"), folder == repository ? QStringLiteral("repository") : QStringLiteral("lab")},
                {QStringLiteral("updatedAt"), file.lastModified().toUTC().toString(Qt::ISODate)},
            };
            if (definition) {
                entry.insert(QStringLiteral("id"), definition->value(QStringLiteral("id")));
                entry.insert(QStringLiteral("title"), definition->value(QStringLiteral("title")));
                entry.insert(QStringLiteral("hypothesis"), definition->value(QStringLiteral("hypothesis")).toString().isEmpty()
                                                              ? definition->value(QStringLiteral("objective"))
                                                              : definition->value(QStringLiteral("hypothesis")));
                entry.insert(QStringLiteral("dataset"), definition->value(QStringLiteral("dataset")).toMap().value(QStringLiteral("id")));
            } else {
                entry.insert(QStringLiteral("id"), file.completeBaseName());
                entry.insert(QStringLiteral("error"), error.message);
            }
            out.append(entry);
        }
    }
    return out;
}

QString saveExperiment(const QString &root, const QVariantMap &definition, QString *error)
{
    const QString id = definition.value(QStringLiteral("id")).toString();
    if (slug(id) != id || id.isEmpty()) {
        if (error) {
            *error = QStringLiteral("The experiment needs an id of lower-case letters, digits, dots and dashes.");
        }
        return {};
    }
    const QString path = QDir(root).filePath(QStringLiteral("experiments/%1.yaml").arg(id));
    if (!writeText(path, writeYaml(definition))) {
        if (error) {
            *error = QStringLiteral("Can't write %1.").arg(path);
        }
        return {};
    }
    return path;
}

void addHumanRating(const QString &root, const QString &runId, const QVariantMap &rating)
{
    if (!isRunId(runId)) {
        return;
    }
    QVariantMap stamped = rating;
    stamped.insert(QStringLiteral("ratedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    appendLine(QDir(runDirectory(root, runId)).filePath(QStringLiteral("human.jsonl")), stamped);
}

QVariantList humanRatings(const QString &root, const QString &runId)
{
    if (!isRunId(runId)) {
        return {};
    }
    return readLines(QDir(runDirectory(root, runId)).filePath(QStringLiteral("human.jsonl")));
}
}
