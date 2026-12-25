#include "App/Domains/Lab/lab_store.h"

#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>

namespace
{
constexpr int activeInterval = 700;
constexpr int idleInterval = 4000;

QString stampOf(const QVariantMap &run)
{
    const QVariantMap progress = run.value(QStringLiteral("progress")).toMap();
    return run.value(QStringLiteral("status")).toString() + QLatin1Char('/') + progress.value(QStringLiteral("done")).toString() + QLatin1Char('/')
           + run.value(QStringLiteral("updatedAt")).toString() + QLatin1Char('/') + run.value(QStringLiteral("humanRatings")).toString();
}
}

LabStore::LabStore(QObject *parent)
    : QObject(parent)
    , m_root(Lab::Records::defaultRoot())
    , m_capabilities(Lab::capabilities(m_root))
{
    m_poll.setInterval(idleInterval);
    connect(&m_poll, &QTimer::timeout, this, &LabStore::poll);
}

bool LabStore::runnerAvailable() const
{
    return !runnerPath().isEmpty();
}

QString LabStore::runnerPath()
{
    // Beside the app first (a packaged build), then where this build made it.
#ifdef Q_OS_WIN
    const QString name = QStringLiteral("archivist-lab.exe");
#else
    const QString name = QStringLiteral("archivist-lab");
#endif
    const QString beside = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    if (QFileInfo(beside).isExecutable()) {
        return beside;
    }
#ifdef ARCHIVIST_LAB_BINARY
    const QString built = QStringLiteral(ARCHIVIST_LAB_BINARY);
    if (QFileInfo(built).isExecutable()) {
        return built;
    }
#endif
    return {};
}

void LabStore::refresh()
{
    m_experiments = Lab::Records::listExperiments(m_root);
    m_datasets = Lab::listDatasets(m_root);
    emit libraryChanged();
    m_runs = Lab::Records::listRuns(m_root, 100);
    emit runsChanged();
    if (!m_selectedRunId.isEmpty()) {
        loadSelection();
    }
    if (!m_poll.isActive()) {
        m_poll.start();
    }
}

void LabStore::poll()
{
    const QVariantList runs = Lab::Records::listRuns(m_root, 100);
    bool active = false;
    for (const QVariant &item : runs) {
        active = active || Lab::Records::isActive(item.toMap().value(QStringLiteral("status")).toString());
    }
    if (runs != m_runs) {
        m_runs = runs;
        emit runsChanged();
    }
    if (!m_selectedRunId.isEmpty()) {
        const auto run = Lab::Records::readRun(m_root, m_selectedRunId);
        if (run && stampOf(*run) != m_selectionStamp) {
            loadSelection();
        }
    }
    m_poll.setInterval(active ? activeInterval : idleInterval);
}

void LabStore::loadSelection()
{
    const QString directory = Lab::Records::runDirectory(m_root, m_selectedRunId);
    m_selectedRun = Lab::Records::readRun(m_root, m_selectedRunId).value_or(QVariantMap{});
    QVariantMap plan = Lab::Records::readJson(QDir(directory).filePath(QStringLiteral("plan.json"))).value_or(QVariantMap{});
    plan.remove(QStringLiteral("trials"));
    m_selectedPlan = plan;
    m_results = Lab::Records::results(m_root, m_selectedRunId).value_or(QVariantMap{});
    m_trials = Lab::Records::trialSummaries(m_root, m_selectedRunId);
    m_selectionStamp = stampOf(m_selectedRun);
    emit selectionChanged();
}

void LabStore::selectRun(const QString &runId)
{
    if (!runId.isEmpty() && !Lab::Records::isRunId(runId)) {
        return;
    }
    m_selectedRunId = runId;
    if (runId.isEmpty()) {
        m_selectedRun.clear();
        m_selectedPlan.clear();
        m_results.clear();
        m_trials.clear();
        m_selectionStamp.clear();
        emit selectionChanged();
        return;
    }
    loadSelection();
}

QVariantMap LabStore::newDefinition(const QString &id) const
{
    const QVariantMap definition = Lab::templateDefinition(Lab::slug(id.isEmpty() ? QStringLiteral("my-experiment") : id));
    return {{QStringLiteral("definition"), definition}, {QStringLiteral("yaml"), Lab::writeYaml(definition)}};
}

QVariantMap LabStore::loadExperiment(const QString &path) const
{
    QVariantMap out{{QStringLiteral("path"), path}};
    // Only definitions the lab lists: the repository's and the lab root's.
    bool listed = false;
    for (const QString &folder : Lab::Records::experimentFolders(m_root)) {
        listed = listed || QFileInfo(path).absolutePath() == QFileInfo(folder).absoluteFilePath();
    }
    if (!listed) {
        out.insert(QStringLiteral("error"), QStringLiteral("That file isn't in an experiments folder."));
        return out;
    }
    const QString text = Lab::Records::readText(path);
    out.insert(QStringLiteral("text"), text);
    Lab::Issue issue;
    const auto definition = Lab::parseDefinition(text, &issue);
    if (definition) {
        out.insert(QStringLiteral("definition"), *definition);
    } else {
        out.insert(QStringLiteral("error"), issue.message);
    }
    return out;
}

QVariantMap LabStore::parse(const QString &text) const
{
    Lab::Issue issue;
    const auto definition = Lab::parseDefinition(text, &issue);
    if (!definition) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), issue.message}};
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("definition"), *definition}};
}

QString LabStore::toYaml(const QVariantMap &definition) const
{
    return Lab::writeYaml(definition);
}

QVariantMap LabStore::check(const QString &text) const
{
    const Lab::PlanResult planned = Lab::plan(text, m_root);
    QVariantMap out{
        {QStringLiteral("ok"), planned.ok},
        {QStringLiteral("errors"), planned.validation.value(QStringLiteral("errors"))},
        {QStringLiteral("warnings"), planned.validation.value(QStringLiteral("warnings"))},
    };
    if (planned.ok) {
        out.insert(QStringLiteral("variants"), planned.plan.value(QStringLiteral("variants")));
        out.insert(QStringLiteral("cases"), planned.plan.value(QStringLiteral("cases")));
        out.insert(QStringLiteral("estimate"), planned.plan.value(QStringLiteral("estimate")));
        out.insert(QStringLiteral("definition"), planned.plan.value(QStringLiteral("definition")));
        out.insert(QStringLiteral("paid"), Lab::usesPaidProviders(planned.plan.value(QStringLiteral("definition")).toMap()));
    }
    return out;
}

QString LabStore::save(const QString &text)
{
    Lab::Issue issue;
    const auto definition = Lab::parseDefinition(text, &issue);
    if (!definition) {
        setError(issue.message);
        return {};
    }
    QString error;
    const QString path = Lab::Records::saveExperiment(m_root, *definition, &error);
    if (path.isEmpty()) {
        setError(error);
        return {};
    }
    m_experiments = Lab::Records::listExperiments(m_root);
    emit libraryChanged();
    return path;
}

QString LabStore::start(const QString &text, double maxSpendUsd)
{
    if (!runnerAvailable()) {
        setError(QStringLiteral("The lab runner (archivist-lab) isn't built beside the app."));
        return {};
    }
    Lab::Authorization authorization;
    if (maxSpendUsd > 0 && qRound64(qMin(maxSpendUsd, 1000.0) * 1e6) > 0) {
        authorization.paid = true;
        authorization.maxSpendMicros = qRound64(qMin(maxSpendUsd, 1000.0) * 1e6);
    }
    QString error;
    const QString runId = Lab::createRun(m_root, text, QStringLiteral("app"), authorization, &error);
    if (runId.isEmpty()) {
        setError(error);
        return {};
    }
    QStringList extra;
    if (authorization.paid) {
        extra << QStringLiteral("--allow-paid") << QStringLiteral("--max-spend") << QString::number(double(authorization.maxSpendMicros) / 1e6, 'f', 6); // exactly what run.json records
    }
    if (!spawn(runId, extra)) {
        return {};
    }
    m_runs = Lab::Records::listRuns(m_root, 100);
    emit runsChanged();
    selectRun(runId);
    m_poll.setInterval(activeInterval);
    emit runStarted(runId);
    return runId;
}

bool LabStore::spawn(const QString &runId, const QStringList &extra)
{
    QString error;
    if (!launchRunner(m_root, runId, extra, &error)) {
        setError(error);
        return false;
    }
    return true;
}

bool LabStore::launchRunner(const QString &labRoot, const QString &runId, const QStringList &extra, QString *error)
{
    const QString runner = runnerPath();
    if (runner.isEmpty()) {
        if (error) {
            *error = QStringLiteral("This build has no archivist-lab runner.");
        }
        return false;
    }
    QProcess process;
    process.setProgram(runner);
    process.setArguments(QStringList{QStringLiteral("execute"), runId, QStringLiteral("--root"), labRoot, QStringLiteral("--json")} + extra);
    const QString log = QDir(Lab::Records::runDirectory(labRoot, runId)).filePath(QStringLiteral("engine.log"));
    process.setStandardOutputFile(log, QIODevice::Append);
    process.setStandardErrorFile(log, QIODevice::Append);
    process.setStandardInputFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) { args->flags |= 0x08000000; /* CREATE_NO_WINDOW */ });
#endif
    if (!process.startDetached()) {
        if (error) {
            *error = QStringLiteral("Couldn't start the lab runner: %1").arg(process.errorString());
        }
        return false;
    }
    return true;
}

void LabStore::cancel(const QString &runId)
{
    if (!Lab::Records::isRunId(runId)) {
        return;
    }
    Lab::Records::requestCancel(m_root, runId);
    poll();
}

void LabStore::resume(const QString &runId)
{
    const auto run = Lab::Records::readRun(m_root, runId);
    if (!run) {
        return;
    }
    const QString status = run->value(QStringLiteral("status")).toString();
    if (Lab::Records::isActive(status)) {
        setError(QStringLiteral("That run is still going."));
        return;
    }
    // A paid run resumes only from the command line, where a person gives
    // the spend limit again.
    if (run->value(QStringLiteral("authorization")).toMap().value(QStringLiteral("paid")).toBool()) {
        setError(QStringLiteral("Resume paid runs with `npm run lab -- resume %1 --allow-paid --max-spend <usd>`.").arg(runId));
        return;
    }
    if (spawn(runId, {})) {
        m_poll.setInterval(activeInterval);
        poll();
    }
}

QString LabStore::runFolder(const QString &runId) const
{
    return Lab::Records::isRunId(runId) ? Lab::Records::runDirectory(m_root, runId) : QString();
}

QString LabStore::definitionText(const QString &runId) const
{
    return Lab::Records::isRunId(runId) ? Lab::Records::readText(QDir(Lab::Records::runDirectory(m_root, runId)).filePath(QStringLiteral("experiment.yaml"))) : QString();
}

QVariantMap LabStore::trial(const QString &runId, const QString &trialId) const
{
    return Lab::Records::trial(m_root, runId, trialId).value_or(QVariantMap{});
}

QString LabStore::pairedTrialId(const QString &trialId, const QString &variantId) const
{
    QVariantMap source;
    for (const QVariant &item : m_trials) {
        if (item.toMap().value(QStringLiteral("trialId")).toString() == trialId) {
            source = item.toMap();
        }
    }
    for (const QVariant &item : m_trials) {
        const QVariantMap other = item.toMap();
        if (other.value(QStringLiteral("variantId")).toString() == variantId
            && other.value(QStringLiteral("caseId")) == source.value(QStringLiteral("caseId"))
            && other.value(QStringLiteral("repetition")) == source.value(QStringLiteral("repetition"))) {
            return other.value(QStringLiteral("trialId")).toString();
        }
    }
    return {};
}

void LabStore::rate(const QString &runId, const QVariantMap &rating)
{
    const QString trialId = rating.value(QStringLiteral("trialId")).toString();
    if (!Lab::Records::trial(m_root, runId, trialId)) {
        setError(QStringLiteral("No trial %1 in that run.").arg(trialId));
        return;
    }
    QVariantMap ratings;
    for (const QString &dimension : {QStringLiteral("overall"), QStringLiteral("accuracy"), QStringLiteral("clarity"), QStringLiteral("tone")}) {
        const int value = rating.value(dimension).toInt();
        if (value >= 1 && value <= 5) {
            ratings.insert(dimension, value);
        }
    }
    const QString preference = rating.value(QStringLiteral("preference")).toString();
    if (ratings.isEmpty() && preference.isEmpty()) {
        return;
    }
    Lab::Records::addHumanRating(m_root, runId, {{QStringLiteral("trialId"), trialId}, {QStringLiteral("ratings"), ratings},
                                                 {QStringLiteral("preference"), preference}, {QStringLiteral("against"), rating.value(QStringLiteral("against"))},
                                                 {QStringLiteral("note"), rating.value(QStringLiteral("note"))}, {QStringLiteral("rater"), QStringLiteral("app")}});
    QString error;
    if (!Lab::writeResults(m_root, runId, &error)) {
        setError(error);
    }
    if (runId == m_selectedRunId) {
        loadSelection();
    }
}

QVariantMap LabStore::propose(const QString &runId)
{
    QString error;
    QVariantMap proposal = Lab::proposeFollowUp(m_root, runId, &error);
    if (proposal.isEmpty()) {
        setError(error);
        return {};
    }
    proposal.insert(QStringLiteral("yaml"), Lab::writeYaml(proposal.value(QStringLiteral("definition")).toMap()));
    return proposal;
}

QString LabStore::exportRun(const QString &runId, const QString &format)
{
    if (!Lab::Records::isRunId(runId)) {
        return {};
    }
    QString error;
    const QString content = Lab::exportRun(m_root, runId, format, &error);
    if (!error.isEmpty()) {
        setError(error);
        return {};
    }
    const QString name = format == QStringLiteral("md") ? QStringLiteral("report.md")
                         : format == QStringLiteral("csv") ? QStringLiteral("trials.csv")
                                                          : QStringLiteral("export.json");
    const QString path = QDir(Lab::Records::runDirectory(m_root, runId)).filePath(name);
    if (format != QStringLiteral("md") && !Lab::Records::writeText(path, content)) {
        setError(QStringLiteral("Can't write %1.").arg(path));
        return {};
    }
    return path;
}

void LabStore::clearError()
{
    setError({});
}

void LabStore::setError(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}
