// archivist-lab: the Intelligence Lab from the command line, for people and
// for coding agents (src/Core/Domains/Lab/LAB.md). The app runs the same
// program for every run it starts, so the two are the same engine.
//
//   archivist-lab capabilities                      what can be varied and measured
//   archivist-lab dimensions [--group <g>]          changeable paths with ranges and defaults
//   archivist-lab datasets | dataset <id>           fixtures, splits and cases
//   archivist-lab experiments                       saved definitions
//   archivist-lab template [--id <id>]              a starting definition (YAML)
//   archivist-lab validate <file|->                 errors with paths, codes, hints
//   archivist-lab plan <file|->                     variants, trials, estimate
//   archivist-lab run <file|-> [--detach] [--allow-paid --max-spend <usd>]
//   archivist-lab resume <run> [--detach]
//   archivist-lab list | status <run> | cancel <run>
//   archivist-lab results <run> | compare <run> [--metric <id>]
//   archivist-lab trials <run> [--variant <id>] [--case <id>] [--failed]
//   archivist-lab trial <run> <trial> [--full]
//   archivist-lab export <run> [--format json|md|csv] [--out <file>]
//   archivist-lab propose <run> [--save]
//   archivist-lab rate <run> <trial> [--overall n] [--accuracy n] [--clarity n] [--tone n]
//                      [--preference this|other|tie --against <trial>] [--note <text>]
//   archivist-lab feedback <run> <trial> --answer <text> [--note <text>]
//
// Every command takes --json (one envelope on stdout:
// {schema: "archivist.lab.response", schemaVersion, operation, ok,
//  result | error {code, message, hint, issues}}) and --root <folder>
// (default $ARCHIVIST_LAB_DIR, else <Observatory folder>/lab).
//
// Safety: runs use disposable profiles, scripted models by default, and a
// local gateway that enforces the definition's limits. Ambient provider
// variables are removed before anything runs. Paid requests need the
// definition's limits.maxSpendUsd AND --allow-paid --max-spend here; the
// key is then borrowed read-only from Archivist's vault and never written.
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Identity/local_profiles.h"
#include "Core/Domains/Skills/skill_tools.h"
#include "Core/Domains/Lab/lab_formation.h"
#include "Core/Domains/Lab/lab_perf.h"
#include "Core/Domains/Lab/lab_longitudinal.h"
#include "Core/Domains/Lab/lab_retrieval.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_evaluators.h"
#include "Core/Domains/Lab/lab_metrics.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Lab/lab_trial.h"
#include "Core/Domains/Orchestration/harness_connections.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/database_location.h"

#include <algorithm>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#include <cstdio>

using namespace Lab;

namespace
{
QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err()
{
    static QTextStream stream(stderr);
    return stream;
}

struct Failure
{
    QString code;
    QString message;
    QString hint;
    QVariantList issues;
};

bool g_json = false;
QString g_operation;

int respond(const QVariant &result, const QString &text)
{
    if (g_json) {
        const QJsonObject envelope{
            {QStringLiteral("schema"), Records::responseSchema},
            {QStringLiteral("schemaVersion"), Records::schemaVersion},
            {QStringLiteral("operation"), g_operation},
            {QStringLiteral("ok"), true},
            {QStringLiteral("result"), QJsonValue::fromVariant(result)},
        };
        out() << QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Indented));
    } else {
        out() << text;
        if (!text.endsWith(QLatin1Char('\n'))) {
            out() << "\n";
        }
    }
    out().flush();
    return 0;
}

int fail(const Failure &failure, int exitCode = 1)
{
    if (g_json) {
        QJsonObject error{{QStringLiteral("code"), failure.code}, {QStringLiteral("message"), failure.message}};
        if (!failure.hint.isEmpty()) {
            error.insert(QStringLiteral("hint"), failure.hint);
        }
        if (!failure.issues.isEmpty()) {
            error.insert(QStringLiteral("issues"), QJsonArray::fromVariantList(failure.issues));
        }
        const QJsonObject envelope{
            {QStringLiteral("schema"), Records::responseSchema},
            {QStringLiteral("schemaVersion"), Records::schemaVersion},
            {QStringLiteral("operation"), g_operation},
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), error},
        };
        out() << QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Indented));
        out().flush();
    } else {
        err() << failure.message << "\n";
        for (const QVariant &item : failure.issues) {
            const QVariantMap issue = item.toMap();
            err() << "  " << issue.value(QStringLiteral("path")).toString() << ": " << issue.value(QStringLiteral("message")).toString() << " ["
                  << issue.value(QStringLiteral("code")).toString() << "]";
            if (!issue.value(QStringLiteral("hint")).toString().isEmpty()) {
                err() << " " << issue.value(QStringLiteral("hint")).toString();
            }
            err() << "\n";
        }
        if (!failure.hint.isEmpty()) {
            err() << failure.hint << "\n";
        }
        err().flush();
    }
    return exitCode;
}

std::optional<QString> readInput(const QString &path, Failure *failure)
{
    if (path == QStringLiteral("-")) {
        QFile input;
        if (!input.open(stdin, QIODevice::ReadOnly)) {
            *failure = {QStringLiteral("READ_FAILED"), QStringLiteral("Can't read standard input."), {}, {}};
            return std::nullopt;
        }
        return QString::fromUtf8(input.readAll());
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *failure = {QStringLiteral("NOT_FOUND"), QStringLiteral("Can't read %1.").arg(path), QStringLiteral("Give a path to a YAML or JSON definition, or - for standard input."), {}};
        return std::nullopt;
    }
    return QString::fromUtf8(file.readAll());
}

QString metricLabel(const QString &id)
{
    const MetricInfo *info = metric(id);
    return info ? info->label : id;
}

QString formatValue(const QString &id, double value)
{
    const MetricInfo *info = metric(id);
    const QString unit = info ? info->unit : QString();
    if (unit == QStringLiteral("ratio")) {
        return QString::number(value, 'f', 3);
    }
    if (unit == QStringLiteral("usd-micros")) {
        return QStringLiteral("$%1").arg(value / 1e6, 0, 'f', 5);
    }
    if (unit == QStringLiteral("ms")) {
        return QStringLiteral("%1 ms").arg(qRound(value));
    }
    return QString::number(value, 'f', std::abs(value) >= 100 ? 0 : 2);
}

QString pad(const QString &text, int width)
{
    if (text.size() < width) {
        return text.leftJustified(width);
    }
    // Keep both ends: sweep labels differ only in their trailing value.
    const qsizetype head = (width - 2) / 2;
    return text.left(head) + QStringLiteral("\u2026") + text.right(width - 2 - head) + QLatin1Char(' ');
}

QString describeRun(const QVariantMap &run)
{
    const QVariantMap progress = run.value(QStringLiteral("progress")).toMap();
    const QVariantMap usage = run.value(QStringLiteral("usage")).toMap();
    QString text = QStringLiteral("%1  %2\n  %3, %4 of %5 trials (%6 failed)")
                       .arg(run.value(QStringLiteral("runId")).toString(), run.value(QStringLiteral("title")).toString(), run.value(QStringLiteral("status")).toString())
                       .arg(progress.value(QStringLiteral("done")).toInt())
                       .arg(progress.value(QStringLiteral("total")).toInt())
                       .arg(progress.value(QStringLiteral("failed")).toInt());
    if (!usage.isEmpty()) {
        const qint64 tokens = usage.value(QStringLiteral("inputTokens")).toLongLong() + usage.value(QStringLiteral("outputTokens")).toLongLong();
        const int unreported = usage.value(QStringLiteral("unreportedUsage")).toInt();
        // A request that reported no usage counts at its reservation for the
        // limits; the total is then not a measurement.
        text += QStringLiteral(", %1 requests, %2, $%3 spent").arg(usage.value(QStringLiteral("requests")).toInt())
                    .arg(unreported > 0 ? QStringLiteral("tokens unknown (%1 requests reported no usage; %2 reserved against the limit)").arg(unreported).arg(tokens)
                                        : QStringLiteral("%1 tokens").arg(tokens))
                    .arg(usage.value(QStringLiteral("spentMicros")).toDouble() / 1e6, 0, 'f', 4);
        // Spent is the provider's reported usage plus, for requests that
        // reported none (failed, aborted, lost in a crash), their worst case.
        if (usage.value(QStringLiteral("unconfirmedMicros")).toLongLong() > 0) {
            text += QStringLiteral(" ($%1 reported by the provider, up to $%2 estimated for requests that reported nothing)")
                        .arg(usage.value(QStringLiteral("confirmedMicros")).toDouble() / 1e6, 0, 'f', 4)
                        .arg(usage.value(QStringLiteral("unconfirmedMicros")).toDouble() / 1e6, 0, 'f', 4);
        }
    }
    text += QLatin1Char('\n');
    if (!run.value(QStringLiteral("statusNote")).toString().isEmpty()) {
        text += QStringLiteral("  %1\n").arg(run.value(QStringLiteral("statusNote")).toString());
    }
    if (!run.value(QStringLiteral("stopReason")).toString().isEmpty()) {
        text += QStringLiteral("  %1\n").arg(run.value(QStringLiteral("stopReason")).toString());
    }
    return text;
}

QString describeComparison(const QVariantMap &results, const QString &focusMetric)
{
    QString text;
    QTextStream stream(&text);
    stream << results.value(QStringLiteral("title")).toString() << " (" << results.value(QStringLiteral("runId")).toString() << ")\n";
    for (const QVariant &note : results.value(QStringLiteral("notes")).toList()) {
        stream << "  note: " << note.toString() << "\n";
    }
    stream << "\n";
    for (const QVariant &item : results.value(QStringLiteral("comparisons")).toList()) {
        const QVariantMap comparison = item.toMap();
        stream << pad(comparison.value(QStringLiteral("label")).toString(), 28) << comparison.value(QStringLiteral("verdict")).toString().toUpper()
               << "  cases better/worse/same " << comparison.value(QStringLiteral("wins")).toInt() << "/" << comparison.value(QStringLiteral("losses")).toInt() << "/"
               << comparison.value(QStringLiteral("ties")).toInt() << "\n";
        stream << "    " << comparison.value(QStringLiteral("summary")).toString() << "\n";
        for (const QVariant &reason : comparison.value(QStringLiteral("reasons")).toList()) {
            stream << "    " << reason.toString() << "\n";
        }
        for (const QVariant &item : comparison.value(QStringLiteral("regressions")).toList()) {
            const QVariantMap regression = item.toMap();
            stream << "    worse on " << regression.value(QStringLiteral("caseId")).toString() << ": trials "
                   << regression.value(QStringLiteral("candidateTrials")).toStringList().join(QStringLiteral(", ")) << " (baseline "
                   << regression.value(QStringLiteral("baselineTrials")).toStringList().join(QStringLiteral(", ")) << ")\n";
        }
    }
    stream << "\n" << pad(QStringLiteral("metric"), 30);
    const QVariantList variantList = results.value(QStringLiteral("variants")).toList();
    for (const QVariant &item : variantList) {
        stream << pad(item.toMap().value(QStringLiteral("label")).toString(), 22);
    }
    stream << "\n";
    for (const MetricInfo &info : metricCatalog()) {
        if (!focusMetric.isEmpty() && info.id != focusMetric) {
            continue;
        }
        QString row = pad(info.label, 30);
        bool any = false;
        for (const QVariant &item : variantList) {
            const QVariantMap summary = item.toMap().value(QStringLiteral("metrics")).toMap().value(info.id).toMap();
            if (summary.value(QStringLiteral("n")).toInt() == 0) {
                row += pad(QStringLiteral("-"), 22);
                continue;
            }
            any = true;
            const QVariantList ci = summary.value(QStringLiteral("ci95")).toList();
            QString cell = formatValue(info.id, summary.value(QStringLiteral("mean")).toDouble());
            if (ci.size() == 2 && summary.value(QStringLiteral("n")).toInt() > 1 && info.unit == QStringLiteral("ratio")) {
                cell += QStringLiteral(" ±%1").arg((ci.at(1).toDouble() - ci.at(0).toDouble()) / 2.0, 0, 'f', 3);
            }
            row += pad(cell, 22);
        }
        if (any) {
            stream << row << "\n";
        }
    }
    return text;
}

// Paid authorization from the command line, checked before anything runs.
std::optional<Authorization> authorizationFrom(const QCommandLineParser &parser, Failure *failure)
{
    Authorization authorization;
    authorization.paid = parser.isSet(QStringLiteral("allow-paid"));
    if (parser.isSet(QStringLiteral("max-spend"))) {
        bool number = false;
        const double dollars = parser.value(QStringLiteral("max-spend")).toDouble(&number);
        if (!number || !(dollars > 0) || dollars > 1000) {
            *failure = {QStringLiteral("BAD_ARGUMENT"), QStringLiteral("--max-spend needs an amount in US dollars, such as 0.50."), {}, {}};
            return std::nullopt;
        }
        authorization.maxSpendMicros = qRound64(dollars * 1e6);
    }
    if (authorization.paid && authorization.maxSpendMicros <= 0) {
        *failure = {QStringLiteral("BAD_ARGUMENT"), QStringLiteral("--allow-paid needs --max-spend <US dollars>."), {}, {}};
        return std::nullopt;
    }
    return authorization;
}

// Borrows connections (read-only) for the providers a run forwards to.
bool borrowConnections(const QVariantMap &planned, Authorization &authorization, Failure *failure)
{
    QStringList providers;
    const auto addEngine = [&providers](const QVariantMap &engine) {
        const QString provider = engine.value(QStringLiteral("provider")).toString();
        if (!provider.isEmpty() && provider != QStringLiteral("mock") && !providers.contains(provider)) {
            providers.append(provider);
        }
    };
    for (const QVariant &item : planned.value(QStringLiteral("variants")).toList()) {
        addEngine(item.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap());
    }
    const QVariantMap judge = planned.value(QStringLiteral("definition")).toMap().value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")).toMap();
    if (judge.value(QStringLiteral("enabled")).toBool()) {
        addEngine(judge.value(QStringLiteral("engine")).toMap());
    }
    if (providers.isEmpty()) {
        return true;
    }
    // The person's own profile, resolved as the app does, only to read its
    // saved connections. Its database is never opened for writing.
    const QString labName = QCoreApplication::applicationName();
    QCoreApplication::setApplicationName(QStringLiteral("Archivist"));
    LocalProfiles::selectActiveAtStartup();
    QString error;
    const auto connections = HarnessConnections::Connections::borrow(providers, DatabaseLocations::resolve(DatabaseLocations::current()).path, &error);
    QCoreApplication::setApplicationName(labName);
    if (!connections) {
        *failure = {QStringLiteral("NO_CONNECTION"), error + QStringLiteral(" Nothing was sent."), {}, {}};
        return false;
    }
    for (const QString &provider : std::as_const(providers)) {
        authorization.upstreams.insert(provider, connections->configFor(provider));
    }
    return true;
}

// The trials run Archivist's own runtime, which logs as it would in the
// app. Those lines belong in the run's engine.log, not in the output an AI
// or a person reads.
QFile *g_runLog = nullptr;

void logToRun(QtMsgType, const QMessageLogContext &, const QString &message)
{
    if (g_runLog) {
        g_runLog->write(message.toUtf8() + '\n');
        g_runLog->flush();
    }
}

int executeRun(const QString &root, const QString &runId, const QCommandLineParser &parser)
{
    Failure failure;
    auto authorization = authorizationFrom(parser, &failure);
    if (!authorization) {
        return fail(failure, 2);
    }
    const auto planned = Records::readJson(QDir(Records::runDirectory(root, runId)).filePath(QStringLiteral("plan.json")));
    if (!planned) {
        return fail({QStringLiteral("RUN_NOT_FOUND"), QStringLiteral("No run %1.").arg(runId), QStringLiteral("`archivist-lab list` shows the runs."), {}});
    }
    if (!borrowConnections(*planned, *authorization, &failure)) {
        return fail(failure, 2);
    }
    EngineOptions options;
    options.authorization = *authorization;
    options.keepProfiles = parser.isSet(QStringLiteral("keep-profiles"));
    if (parser.isSet(QStringLiteral("no-latency"))) {
        options.mockLatencyScale = 0;
    }
    // A local model on a laptop CPU can need minutes for one tool-using turn.
    if (const int seconds = parser.value(QStringLiteral("trial-timeout")).toInt(); seconds > 0) {
        options.trialTimeoutMs = std::min(seconds, 3600) * 1000;
    }
    QFile runLog(QDir(Records::runDirectory(root, runId)).filePath(QStringLiteral("engine.log")));
    if (runLog.open(QIODevice::WriteOnly | QIODevice::Append)) {
        g_runLog = &runLog;
        qInstallMessageHandler(logToRun);
    }
    const struct LogReset {
        ~LogReset()
        {
            qInstallMessageHandler(nullptr);
            g_runLog = nullptr;
        }
    } logReset;
    Engine engine(root, runId, options);
    QString error;
    if (!engine.start(&error)) {
        return fail({QStringLiteral("RUN_FAILED"), error, {}, {}});
    }
    int lastDone = -1;
    QObject::connect(&engine, &Engine::progress, &engine, [&lastDone](const QVariantMap &run) {
        const int done = run.value(QStringLiteral("progress")).toMap().value(QStringLiteral("done")).toInt();
        if (!g_json && done != lastDone && (done % 10 == 0 || done == run.value(QStringLiteral("progress")).toMap().value(QStringLiteral("total")).toInt())) {
            lastDone = done;
            err() << "\r  " << run.value(QStringLiteral("status")).toString() << " " << done << "/"
                  << run.value(QStringLiteral("progress")).toMap().value(QStringLiteral("total")).toInt() << " trials   ";
            err().flush();
        }
    });
    QString final;
    QObject::connect(&engine, &Engine::finished, &engine, [&final](const QString &status) {
        final = status;
        QCoreApplication::quit();
    });
    QCoreApplication::exec();
    if (!g_json) {
        err() << "\n";
    }
    const auto run = Records::readRun(root, runId);
    const auto results = Records::results(root, runId);
    QVariantMap result{{QStringLiteral("run"), run.value_or(QVariantMap{})}, {QStringLiteral("results"), results.value_or(QVariantMap{})}};
    const int code = respond(result, describeRun(run.value_or(QVariantMap{})) + QLatin1Char('\n') + describeComparison(results.value_or(QVariantMap{}), {}) +
                                         QStringLiteral("\nReport: %1\n").arg(QDir(Records::runDirectory(root, runId)).filePath(QStringLiteral("report.md"))));
    return final == Records::completed ? code : 3;
}

int detach(const QString &root, const QString &runId, const QCommandLineParser &parser)
{
    QStringList arguments{QStringLiteral("execute"), runId, QStringLiteral("--root"), root, QStringLiteral("--json")};
    if (parser.isSet(QStringLiteral("allow-paid"))) {
        arguments << QStringLiteral("--allow-paid") << QStringLiteral("--max-spend") << parser.value(QStringLiteral("max-spend"));
    }
    if (parser.isSet(QStringLiteral("no-latency"))) {
        arguments << QStringLiteral("--no-latency");
    }
    if (parser.isSet(QStringLiteral("trial-timeout"))) {
        arguments << QStringLiteral("--trial-timeout") << parser.value(QStringLiteral("trial-timeout"));
    }
    if (parser.isSet(QStringLiteral("keep-profiles"))) {
        arguments << QStringLiteral("--keep-profiles");
    }
    QProcess process;
    process.setProgram(QCoreApplication::applicationFilePath());
    process.setArguments(arguments);
    const QString log = QDir(Records::runDirectory(root, runId)).filePath(QStringLiteral("engine.log"));
    process.setStandardOutputFile(log, QIODevice::Append);
    process.setStandardErrorFile(log, QIODevice::Append);
    process.setStandardInputFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) { args->flags |= 0x08000000; /* CREATE_NO_WINDOW */ });
#endif
    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        return fail({QStringLiteral("START_FAILED"), QStringLiteral("Couldn't start the runner: %1").arg(process.errorString()), {}, {}});
    }
    const auto run = Records::readRun(root, runId);
    return respond(QVariantMap{{QStringLiteral("runId"), runId}, {QStringLiteral("pid"), pid}, {QStringLiteral("run"), run.value_or(QVariantMap{})}},
                   QStringLiteral("Started %1 in the background (pid %2).\n  status: archivist-lab status %1\n  cancel: archivist-lab cancel %1\n").arg(runId).arg(pid));
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    // Its own identity, so nothing this process saves lands in the app's settings.
    QCoreApplication::setOrganizationName(QStringLiteral("Archivist"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("archivist.local"));
    QCoreApplication::setApplicationName(QStringLiteral("Archivist Lab"));
    // Never inherit a key or endpoint from the shell.
    HarnessProfile::scrubAmbientCredentials();
    // The tool families a trial's Agent may be granted (the tools benchmark):
    // commands in the sandbox and skills, as in the app. Not the Lab's own
    // tools, so a trial can't start experiments.
    ExecutionTools::registerExecutionTools();
    SkillTools::registerSkillTools();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Design, run and compare Archivist intelligence experiments."));
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("capabilities, dimensions, datasets, dataset, experiments, template, validate, plan, run, "
                                                                            "resume, list, status, cancel, results, compare, trials, trial, export, propose, rate, feedback, formation, retrieval, perf, longitudinal"));
    parser.addOptions({
        {QStringLiteral("json"), QStringLiteral("One JSON envelope on stdout")},
        {QStringLiteral("root"), QStringLiteral("Lab folder (default $ARCHIVIST_LAB_DIR, else <Observatory folder>/lab)"), QStringLiteral("folder")},
        {QStringLiteral("detach"), QStringLiteral("run/resume: return at once and run in the background")},
        {QStringLiteral("allow-paid"), QStringLiteral("run: allow paid requests (needs --max-spend)")},
        {QStringLiteral("max-spend"), QStringLiteral("run: the most this run may spend, in US dollars"), QStringLiteral("usd")},
        {QStringLiteral("no-latency"), QStringLiteral("run: scripted models answer without simulated latency")},
        {QStringLiteral("trial-timeout"), QStringLiteral("run, resume: seconds one trial may take (default 120, at most 3600)"), QStringLiteral("seconds")},
        {QStringLiteral("keep-profiles"), QStringLiteral("run: keep each trial's disposable profile for inspection")},
        {QStringLiteral("started-by"), QStringLiteral("run: who started it (person, app, agent name)"), QStringLiteral("name"), QStringLiteral("cli")},
        {QStringLiteral("group"), QStringLiteral("dimensions: only this group"), QStringLiteral("group")},
        {QStringLiteral("metric"), QStringLiteral("compare: only this metric"), QStringLiteral("id")},
        {QStringLiteral("variant"), QStringLiteral("trials: only this variant"), QStringLiteral("id")},
        {QStringLiteral("case"), QStringLiteral("trials: only this case"), QStringLiteral("id")},
        {QStringLiteral("failed"), QStringLiteral("trials: only trials with a failed check")},
        {QStringLiteral("full"), QStringLiteral("trial: include the request bodies")},
        {QStringLiteral("format"), QStringLiteral("export: json, md or csv"), QStringLiteral("format"), QStringLiteral("json")},
        {QStringLiteral("out"), QStringLiteral("export: write to this file"), QStringLiteral("file")},
        {QStringLiteral("save"), QStringLiteral("propose: save the proposal under <root>/experiments")},
        {QStringLiteral("id"), QStringLiteral("template: the experiment id"), QStringLiteral("id"), QStringLiteral("my-experiment")},
        {QStringLiteral("limit"), QStringLiteral("list: how many runs"), QStringLiteral("n"), QStringLiteral("30")},
        {QStringLiteral("wait"), QStringLiteral("status: block until the run stops (finished, failed, cancelled or interrupted) instead of polling")},
        {QStringLiteral("timeout"), QStringLiteral("status --wait: give up after this many seconds (exit 3)"), QStringLiteral("seconds"), QStringLiteral("3600")},
        {QStringLiteral("overall"), QStringLiteral("rate: 1-5"), QStringLiteral("n")},
        {QStringLiteral("accuracy"), QStringLiteral("rate: 1-5"), QStringLiteral("n")},
        {QStringLiteral("clarity"), QStringLiteral("rate: 1-5"), QStringLiteral("n")},
        {QStringLiteral("tone"), QStringLiteral("rate: 1-5"), QStringLiteral("n")},
        {QStringLiteral("preference"), QStringLiteral("rate: this, other or tie"), QStringLiteral("choice")},
        {QStringLiteral("against"), QStringLiteral("rate: the trial compared with"), QStringLiteral("trial")},
        {QStringLiteral("note"), QStringLiteral("rate/feedback: a note"), QStringLiteral("text")},
        {QStringLiteral("rater"), QStringLiteral("rate: who rated"), QStringLiteral("name"), QStringLiteral("person")},
        {QStringLiteral("answer"), QStringLiteral("feedback: the answer that would have been right"), QStringLiteral("text")},
        {QStringLiteral("dataset"), QStringLiteral("formation: a formation dataset (lab/datasets/archivist-formation/dev.json)"), QStringLiteral("file")},
        {QStringLiteral("strategies"), QStringLiteral("formation: static, local, adaptive (comma separated)"), QStringLiteral("list"), QStringLiteral("static")},
        {QStringLiteral("url"), QStringLiteral("formation: a model server on this computer, ending in /v1 (default $ARCHIVIST_LOCAL_AI_URL)"), QStringLiteral("url")},
        {QStringLiteral("model"), QStringLiteral("formation: the model to ask"), QStringLiteral("id")},
        {QStringLiteral("reps"), QStringLiteral("formation: repetitions"), QStringLiteral("n"), QStringLiteral("1")},
        {QStringLiteral("replay"), QStringLiteral("formation: judge the answers in this formation record again instead of asking a model"), QStringLiteral("record")},
        {QStringLiteral("queries"), QStringLiteral("retrieval: a retrieval dataset (lab/datasets/archivist-retrieval/queries.json)"), QStringLiteral("file")},
        {QStringLiteral("embedding-url"), QStringLiteral("retrieval: an embedding server on this computer, ending in /v1 (default $ARCHIVIST_LOCAL_EMBEDDING_URL)"), QStringLiteral("url")},
        {QStringLiteral("embedding-model"), QStringLiteral("retrieval: the embedding model"), QStringLiteral("id"), QStringLiteral("nomic-embed-text-v1.5")},
        {QStringLiteral("dimensions"), QStringLiteral("retrieval: the model's vector size"), QStringLiteral("n"), QStringLiteral("768")},
        {QStringLiteral("k"), QStringLiteral("retrieval: results that count as found"), QStringLiteral("n"), QStringLiteral("3")},
        {QStringLiteral("scales"), QStringLiteral("perf: memory counts (comma separated)"), QStringLiteral("list"), QStringLiteral("1000,10000,100000")},
        {QStringLiteral("samples"), QStringLiteral("perf: retrieval samples per scale"), QStringLiteral("n"), QStringLiteral("200")},
        {QStringLiteral("check-budgets"), QStringLiteral("perf: exit 1 when a measurement is over its budget")},
        {QStringLiteral("keep"), QStringLiteral("perf, longitudinal: keep the synthetic databases for inspection")},
        {QStringLiteral("checkpoints"), QStringLiteral("longitudinal: timeline days to check (comma separated; default every checkpoint)"), QStringLiteral("list")},
        {QStringLiteral("formation"), QStringLiteral("longitudinal: static, local or adaptive (local and adaptive need --url and --model)"), QStringLiteral("strategy"), QStringLiteral("static")},
        {QStringLiteral("flat"), QStringLiteral("longitudinal: don't follow renames from retrieved memories (the flat comparison)")},
        {QStringLiteral("split"), QStringLiteral("longitudinal: dev, heldout, confirm or all"), QStringLiteral("split"), QStringLiteral("all")},
        {QStringLiteral("check-privacy"), QStringLiteral("longitudinal: exit 1 when anything forgotten, deleted, paused or out of scope is stored or retrieved")},
    });
    parser.process(app);
    g_json = parser.isSet(QStringLiteral("json"));
    const QStringList args = parser.positionalArguments();
    if (args.isEmpty()) {
        parser.showHelp(2);
    }
    g_operation = args.first();
    const QString root = parser.isSet(QStringLiteral("root")) ? QDir(parser.value(QStringLiteral("root"))).absolutePath() : Records::defaultRoot();
    const QString command = args.first();
    const auto argument = [&args](int index) { return args.value(index); };
    const auto needRun = [&](Failure *failure) -> std::optional<QVariantMap> {
        const QString runId = argument(1);
        if (!Records::isRunId(runId)) {
            *failure = {QStringLiteral("BAD_ARGUMENT"), QStringLiteral("%1 needs a run id (lab-YYYYMMDDTHHMMSS-xxxxxx).").arg(command), QStringLiteral("`archivist-lab list` shows them."), {}};
            return std::nullopt;
        }
        auto run = Records::readRun(root, runId);
        if (!run) {
            *failure = {QStringLiteral("RUN_NOT_FOUND"), QStringLiteral("No run %1 in %2.").arg(runId, root), QStringLiteral("`archivist-lab list` shows them."), {}};
        }
        return run;
    };
    Failure failure;

    if (command == QStringLiteral("formation")) {
        Lab::Formation::Options options;
        options.datasetPath = parser.value(QStringLiteral("dataset"));
        options.strategies = parser.value(QStringLiteral("strategies")).split(QLatin1Char(','), Qt::SkipEmptyParts);
        const QString url = parser.isSet(QStringLiteral("url")) ? parser.value(QStringLiteral("url")) : qEnvironmentVariable("ARCHIVIST_LOCAL_AI_URL");
        options.baseUrl = QUrl(url);
        options.model = parser.value(QStringLiteral("model"));
        options.repetitions = parser.value(QStringLiteral("reps")).toInt();
        options.replayPath = parser.value(QStringLiteral("replay"));
        const QVariantMap outcome = Lab::Formation::run(options);
        if (!outcome.value(QStringLiteral("ok")).toBool()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), outcome.value(QStringLiteral("error")).toString(), {}, {}});
        }
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QString path = Lab::Formation::save(root, record);
        return respond(QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("record"), record}},
                       Lab::Formation::describe(record) + QStringLiteral("\nRecord: %1\n").arg(path));
    }

    if (command == QStringLiteral("retrieval")) {
        Lab::RetrievalBench::Options options;
        options.queriesPath = QFileInfo(parser.value(QStringLiteral("queries"))).absoluteFilePath();
        // The datasets the queries name sit beside the retrieval dataset.
        options.datasetsRoot = QFileInfo(QFileInfo(options.queriesPath).absolutePath()).absolutePath();
        options.baseUrl = QUrl(parser.isSet(QStringLiteral("embedding-url")) ? parser.value(QStringLiteral("embedding-url")) : qEnvironmentVariable("ARCHIVIST_LOCAL_EMBEDDING_URL"));
        options.model = parser.value(QStringLiteral("embedding-model"));
        options.dimensions = parser.value(QStringLiteral("dimensions")).toInt();
        options.k = std::max(1, parser.value(QStringLiteral("k")).toInt());
        options.workDirectory = QDir(root).filePath(QStringLiteral("retrieval/work"));
        const QVariantMap outcome = Lab::RetrievalBench::run(options);
        if (!outcome.value(QStringLiteral("ok")).toBool()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), outcome.value(QStringLiteral("error")).toString(), {}, {}});
        }
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QString path = Lab::RetrievalBench::save(root, record);
        return respond(QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("record"), record}},
                       Lab::RetrievalBench::describe(record) + QStringLiteral("\nRecord: %1\n").arg(path));
    }

    if (command == QStringLiteral("perf")) {
        Lab::Perf::Options options;
        options.scales.clear();
        for (const QString &part : parser.value(QStringLiteral("scales")).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            if (part.toInt() > 0) {
                options.scales.append(part.toInt());
            }
        }
        options.queries = std::max(10, parser.value(QStringLiteral("samples")).toInt());
        options.workDirectory = QDir(root).filePath(QStringLiteral("perf/work"));
        options.keepProfiles = parser.isSet(QStringLiteral("keep"));
        const QVariantMap outcome = Lab::Perf::run(options);
        if (!outcome.value(QStringLiteral("ok")).toBool()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), outcome.value(QStringLiteral("error")).toString(), {}, {}});
        }
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QString path = Lab::Perf::save(root, record);
        const int status = respond(QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("record"), record}},
                                   Lab::Perf::describe(record) + QStringLiteral("\nRecord: %1\n").arg(path));
        return parser.isSet(QStringLiteral("check-budgets")) && !Lab::Perf::budgetBreaches(record).isEmpty() ? 1 : status;
    }

    if (command == QStringLiteral("longitudinal")) {
        Lab::Longitudinal::Options options;
        const QString datasetArgument = parser.isSet(QStringLiteral("dataset")) ? parser.value(QStringLiteral("dataset")) : QStringLiteral("archivist-longitudinal");
        options.datasetDirectory = QFileInfo(datasetArgument).isDir() ? QFileInfo(datasetArgument).absoluteFilePath() : findDataset(root, datasetArgument);
        if (options.datasetDirectory.isEmpty()) {
            return fail({QStringLiteral("DATASET_NOT_FOUND"), QStringLiteral("No dataset %1.").arg(datasetArgument), QStringLiteral("`archivist-lab datasets` lists them."), {}});
        }
        for (const QString &part : parser.value(QStringLiteral("checkpoints")).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            options.checkpoints.append(part.toInt());
        }
        options.split = parser.value(QStringLiteral("split"));
        options.workDirectory = QDir(root).filePath(QStringLiteral("longitudinal/work"));
        options.keepProfiles = parser.isSet(QStringLiteral("keep"));
        options.formation = parser.value(QStringLiteral("formation"));
        options.formationUrl = QUrl(parser.isSet(QStringLiteral("url")) ? parser.value(QStringLiteral("url")) : qEnvironmentVariable("ARCHIVIST_LOCAL_AI_URL"));
        options.formationModel = parser.value(QStringLiteral("model"));
        options.followRenames = !parser.isSet(QStringLiteral("flat"));
        const QVariantMap outcome = Lab::Longitudinal::run(options);
        if (!outcome.value(QStringLiteral("ok")).toBool()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), outcome.value(QStringLiteral("error")).toString(), {}, {}});
        }
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QString path = Lab::Longitudinal::save(root, record);
        const int status = respond(QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("record"), record}},
                                   Lab::Longitudinal::describe(record) + QStringLiteral("\nRecord: %1\n").arg(path));
        return parser.isSet(QStringLiteral("check-privacy")) && !Lab::Longitudinal::privacyFailures(record).isEmpty() ? 1 : status;
    }

    if (command == QStringLiteral("capabilities")) {
        const QVariantMap result = capabilities(root);
        QString text = QStringLiteral("Intelligence Lab (%1), records in %2\n\nWhat can vary:\n").arg(engineVersion, root);
        for (const QVariant &item : dimensionGroups()) {
            text += QStringLiteral("  %1  %2\n").arg(pad(item.toMap().value(QStringLiteral("id")).toString(), 10), item.toMap().value(QStringLiteral("description")).toString());
        }
        text += QStringLiteral("\nScripted models:\n");
        for (const QVariant &item : mockModels()) {
            text += QStringLiteral("  %1  %2\n").arg(pad(item.toMap().value(QStringLiteral("id")).toString(), 16), item.toMap().value(QStringLiteral("description")).toString());
        }
        text += QStringLiteral("\nEvaluators:\n");
        for (const QVariant &item : evaluatorCatalog()) {
            text += QStringLiteral("  %1  %2\n").arg(pad(item.toMap().value(QStringLiteral("id")).toString(), 20), item.toMap().value(QStringLiteral("description")).toString());
        }
        text += QStringLiteral("\n`archivist-lab dimensions` lists every changeable path; `archivist-lab template` prints a definition to start from.\n");
        return respond(result, text);
    }
    if (command == QStringLiteral("dimensions")) {
        QVariantList list;
        QString text;
        for (const QVariant &item : dimensions()) {
            const QVariantMap dimension = item.toMap();
            if (parser.isSet(QStringLiteral("group")) && dimension.value(QStringLiteral("group")).toString() != parser.value(QStringLiteral("group"))) {
                continue;
            }
            list.append(dimension);
            QString range;
            if (dimension.contains(QStringLiteral("minimum"))) {
                range = QStringLiteral(" %1..%2").arg(dimension.value(QStringLiteral("minimum")).toString(), dimension.value(QStringLiteral("maximum")).toString());
            }
            if (!dimension.value(QStringLiteral("options")).toList().isEmpty()) {
                QStringList options;
                for (const QVariant &option : dimension.value(QStringLiteral("options")).toList()) {
                    options.append(option.typeId() == QMetaType::QVariantMap ? option.toMap().value(QStringLiteral("id")).toString() : option.toString());
                }
                range = QStringLiteral(" {%1}").arg(options.join(QLatin1Char('|')));
            }
            text += QStringLiteral("%1 %2%3  %4\n").arg(pad(dimension.value(QStringLiteral("path")).toString(), 44), dimension.value(QStringLiteral("type")).toString(), range,
                                                         dimension.value(QStringLiteral("description")).toString());
        }
        return respond(list, text);
    }
    if (command == QStringLiteral("datasets")) {
        const QVariantList list = listDatasets(root);
        QString text;
        for (const QVariant &item : list) {
            const QVariantMap dataset = item.toMap();
            text += QStringLiteral("%1 v%2  %3 cases  %4\n  %5\n").arg(dataset.value(QStringLiteral("id")).toString()).arg(dataset.value(QStringLiteral("version")).toInt())
                        .arg(dataset.value(QStringLiteral("cases")).toInt()).arg(dataset.value(QStringLiteral("title")).toString(), dataset.value(QStringLiteral("directory")).toString());
            if (!dataset.value(QStringLiteral("error")).toString().isEmpty()) {
                text += QStringLiteral("  error: %1\n").arg(dataset.value(QStringLiteral("error")).toString());
            }
        }
        return respond(list, text.isEmpty() ? QStringLiteral("No datasets found in %1.\n").arg(datasetSearchPath(root).join(QStringLiteral(", "))) : text);
    }
    if (command == QStringLiteral("dataset")) {
        const QString directory = findDataset(root, argument(1));
        QString error;
        const auto dataset = directory.isEmpty() ? std::nullopt : loadDataset(directory, &error);
        if (!dataset) {
            return fail({QStringLiteral("DATASET_NOT_FOUND"), directory.isEmpty() ? QStringLiteral("No dataset %1.").arg(argument(1)) : error,
                         QStringLiteral("`archivist-lab datasets` lists them."), {}});
        }
        QVariantMap result = dataset->summary();
        result.insert(QStringLiteral("directory"), dataset->directory);
        result.insert(QStringLiteral("libraries"), dataset->manifest.value(QStringLiteral("libraries")));
        result.insert(QStringLiteral("hats"), dataset->manifest.value(QStringLiteral("hats")));
        result.insert(QStringLiteral("cases"), dataset->cases);
        QString text = QStringLiteral("%1 v%2: %3\n").arg(dataset->id()).arg(dataset->version()).arg(dataset->manifest.value(QStringLiteral("title")).toString());
        for (const QVariant &item : dataset->cases) {
            const QVariantMap testCase = item.toMap();
            QStringList tags;
            for (const QVariant &tag : testCase.value(QStringLiteral("tags")).toList()) {
                tags.append(tag.toString());
            }
            text += QStringLiteral("  %1 %2 %3 [%4] %5\n").arg(pad(testCase.value(QStringLiteral("id")).toString(), 28), pad(testCase.value(QStringLiteral("split")).toString(), 8),
                                                              pad(testCase.value(QStringLiteral("domain")).toString(), 12), tags.join(QLatin1Char(',')),
                                                              testCase.value(QStringLiteral("question")).toString().left(70));
        }
        return respond(result, text);
    }
    if (command == QStringLiteral("experiments")) {
        const QVariantList list = Records::listExperiments(root);
        QString text;
        for (const QVariant &item : list) {
            const QVariantMap experiment = item.toMap();
            text += QStringLiteral("%1  %2\n  %3\n").arg(pad(experiment.value(QStringLiteral("id")).toString(), 32), experiment.value(QStringLiteral("title")).toString(),
                                                        experiment.value(QStringLiteral("path")).toString());
        }
        return respond(list, text.isEmpty() ? QStringLiteral("No saved experiments.\n") : text);
    }
    if (command == QStringLiteral("template")) {
        const QVariantMap definition = templateDefinition(slug(parser.value(QStringLiteral("id"))));
        return respond(QVariantMap{{QStringLiteral("definition"), definition}, {QStringLiteral("yaml"), writeYaml(definition)}}, writeYaml(definition));
    }
    if (command == QStringLiteral("validate") || command == QStringLiteral("plan")) {
        const auto text = readInput(argument(1).isEmpty() ? QStringLiteral("-") : argument(1), &failure);
        if (!text) {
            return fail(failure, 2);
        }
        const PlanResult planned = plan(*text, root);
        if (!planned.ok) {
            return fail({QStringLiteral("INVALID_DEFINITION"), QStringLiteral("The definition isn't valid."), {}, planned.validation.value(QStringLiteral("errors")).toList()});
        }
        if (command == QStringLiteral("validate")) {
            QString textOut = QStringLiteral("valid: %1 variants, %2 trials\n").arg(planned.plan.value(QStringLiteral("variants")).toList().size())
                                  .arg(planned.plan.value(QStringLiteral("trials")).toList().size());
            for (const QVariant &item : planned.validation.value(QStringLiteral("warnings")).toList()) {
                textOut += QStringLiteral("  warning %1: %2\n").arg(item.toMap().value(QStringLiteral("path")).toString(), item.toMap().value(QStringLiteral("message")).toString());
            }
            return respond(planned.validation, textOut);
        }
        QVariantMap result = planned.plan;
        result.insert(QStringLiteral("warnings"), planned.validation.value(QStringLiteral("warnings")));
        result.remove(QStringLiteral("trials")); // long; the count is in the estimate
        const QVariantMap estimate = planned.plan.value(QStringLiteral("estimate")).toMap();
        QString textOut;
        for (const QVariant &item : planned.plan.value(QStringLiteral("variants")).toList()) {
            const QVariantMap variant = item.toMap();
            textOut += QStringLiteral("  %1 %2 %3\n").arg(pad(variant.value(QStringLiteral("role")).toString(), 10), pad(variant.value(QStringLiteral("id")).toString(), 28),
                                                         variant.value(QStringLiteral("label")).toString());
        }
        textOut += QStringLiteral("%1 cases x %2 variants x %3 repetitions = %4 trials; about %5 requests, %6 tokens, %7 s; worst-case spend $%8.\n")
                       .arg(planned.plan.value(QStringLiteral("cases")).toList().size())
                       .arg(planned.plan.value(QStringLiteral("variants")).toList().size())
                       .arg(planned.plan.value(QStringLiteral("definition")).toMap().value(QStringLiteral("repetitions")).toInt())
                       .arg(estimate.value(QStringLiteral("trials")).toInt())
                       .arg(estimate.value(QStringLiteral("requests")).toInt())
                       .arg(estimate.value(QStringLiteral("tokens")).toLongLong())
                       .arg(estimate.value(QStringLiteral("runtimeSeconds")).toInt())
                       .arg(estimate.value(QStringLiteral("worstCaseSpendUsd")).toDouble(), 0, 'f', 4);
        return respond(result, textOut);
    }
    if (command == QStringLiteral("run")) {
        const auto text = readInput(argument(1).isEmpty() ? QStringLiteral("-") : argument(1), &failure);
        if (!text) {
            return fail(failure, 2);
        }
        const auto authorization = authorizationFrom(parser, &failure);
        if (!authorization) {
            return fail(failure, 2);
        }
        const PlanResult planned = plan(*text, root);
        if (!planned.ok) {
            return fail({QStringLiteral("INVALID_DEFINITION"), QStringLiteral("The definition isn't valid."), {}, planned.validation.value(QStringLiteral("errors")).toList()});
        }
        QString error;
        const QString runId = createRun(root, *text, parser.value(QStringLiteral("started-by")), *authorization, &error);
        if (runId.isEmpty()) {
            return fail({usesPaidProviders(planned.plan.value(QStringLiteral("definition")).toMap()) ? QStringLiteral("PAID_NOT_ALLOWED") : QStringLiteral("RUN_FAILED"), error, {}, {}}, 2);
        }
        return parser.isSet(QStringLiteral("detach")) ? detach(root, runId, parser) : executeRun(root, runId, parser);
    }
    if (command == QStringLiteral("execute") || command == QStringLiteral("resume")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        return command == QStringLiteral("resume") && parser.isSet(QStringLiteral("detach")) ? detach(root, argument(1), parser) : executeRun(root, argument(1), parser);
    }
    if (command == QStringLiteral("list")) {
        const QVariantList runs = Records::listRuns(root, parser.value(QStringLiteral("limit")).toInt());
        QString text;
        for (const QVariant &item : runs) {
            const QVariantMap run = item.toMap();
            QStringList verdicts;
            for (const QVariant &verdict : run.value(QStringLiteral("verdicts")).toList()) {
                verdicts.append(QStringLiteral("%1: %2").arg(verdict.toMap().value(QStringLiteral("candidateId")).toString(), verdict.toMap().value(QStringLiteral("verdict")).toString()));
            }
            text += QStringLiteral("%1  %2 %3\n").arg(run.value(QStringLiteral("runId")).toString(), pad(run.value(QStringLiteral("status")).toString(), 12),
                                                     run.value(QStringLiteral("title")).toString());
            if (!verdicts.isEmpty()) {
                text += QStringLiteral("    %1\n").arg(verdicts.join(QStringLiteral(", ")));
            }
        }
        return respond(runs, text.isEmpty() ? QStringLiteral("No runs in %1.\n").arg(root) : text);
    }
    if (command == QStringLiteral("status")) {
        auto run = needRun(&failure);
        if (!run) {
            return fail(failure, 2);
        }
        if (parser.isSet(QStringLiteral("wait"))) {
            // One blocking call instead of a polling loop: an AI driving the
            // CLI spends one tool call on the wait, not one per check.
            QElapsedTimer waited;
            waited.start();
            const qint64 timeoutMs = qint64(std::max(1, parser.value(QStringLiteral("timeout")).toInt())) * 1000;
            while (Records::isActive(run->value(QStringLiteral("status")).toString())) {
                if (waited.elapsed() >= timeoutMs) {
                    return fail({QStringLiteral("WAIT_TIMEOUT"), QStringLiteral("Run %1 is still %2 after %3 s.").arg(argument(1), run->value(QStringLiteral("status")).toString()).arg(timeoutMs / 1000),
                                 QStringLiteral("Wait again, or `archivist-lab cancel %1`.").arg(argument(1)), {}},
                                3);
                }
                QThread::msleep(500);
                run = Records::readRun(root, argument(1));
                if (!run) {
                    return fail({QStringLiteral("RUN_NOT_FOUND"), QStringLiteral("Run %1 disappeared.").arg(argument(1)), {}, {}}, 2);
                }
            }
        }
        return respond(*run, describeRun(*run));
    }
    if (command == QStringLiteral("cancel")) {
        const auto run = needRun(&failure);
        if (!run) {
            return fail(failure, 2);
        }
        if (!Records::isActive(run->value(QStringLiteral("status")).toString())) {
            return fail({QStringLiteral("NOT_RUNNING"), QStringLiteral("Run %1 is %2, not running.").arg(argument(1), run->value(QStringLiteral("status")).toString()), {}, {}});
        }
        Records::requestCancel(root, argument(1));
        return respond(QVariantMap{{QStringLiteral("runId"), argument(1)}, {QStringLiteral("cancelRequested"), true}},
                       QStringLiteral("Asked %1 to stop; finished trials are kept and summarized.\n").arg(argument(1)));
    }
    if (command == QStringLiteral("results") || command == QStringLiteral("compare")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        const auto results = Records::results(root, argument(1));
        if (!results) {
            return fail({QStringLiteral("NO_RESULTS"), QStringLiteral("Run %1 has no results yet.").arg(argument(1)), QStringLiteral("`archivist-lab status` shows its progress."), {}});
        }
        if (command == QStringLiteral("compare")) {
            const QString focus = parser.value(QStringLiteral("metric"));
            QVariantMap result{{QStringLiteral("runId"), argument(1)}, {QStringLiteral("primaryMetric"), results->value(QStringLiteral("primaryMetric"))},
                               {QStringLiteral("comparisons"), results->value(QStringLiteral("comparisons"))}, {QStringLiteral("notes"), results->value(QStringLiteral("notes"))}};
            return respond(result, describeComparison(*results, focus));
        }
        return respond(*results, describeComparison(*results, {}));
    }
    if (command == QStringLiteral("trials")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        QVariantList list;
        QString text;
        for (const QVariant &item : Records::trialSummaries(root, argument(1))) {
            const QVariantMap trial = item.toMap();
            if ((parser.isSet(QStringLiteral("variant")) && trial.value(QStringLiteral("variantId")).toString() != parser.value(QStringLiteral("variant")))
                || (parser.isSet(QStringLiteral("case")) && trial.value(QStringLiteral("caseId")).toString() != parser.value(QStringLiteral("case")))
                || (parser.isSet(QStringLiteral("failed")) && trial.value(QStringLiteral("failedChecks")).toList().isEmpty()
                    && trial.value(QStringLiteral("status")).toString() == QStringLiteral("completed"))) {
                continue;
            }
            list.append(trial);
            QStringList failed;
            for (const QVariant &check : trial.value(QStringLiteral("failedChecks")).toList()) {
                failed.append(check.toString());
            }
            text += QStringLiteral("%1 %2 %3 %4 correctness %5%6\n").arg(trial.value(QStringLiteral("trialId")).toString(), pad(trial.value(QStringLiteral("variantId")).toString(), 22),
                                                                       pad(trial.value(QStringLiteral("caseId")).toString(), 26), pad(trial.value(QStringLiteral("status")).toString(), 10))
                        .arg(trial.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("quality.correctness")).toString(),
                             failed.isEmpty() ? QString() : QStringLiteral("  failed: ") + failed.join(QStringLiteral(", ")));
        }
        return respond(list, text);
    }
    if (command == QStringLiteral("trial")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        auto trial = Records::trial(root, argument(1), argument(2));
        if (!trial) {
            return fail({QStringLiteral("TRIAL_NOT_FOUND"), QStringLiteral("No trial %1 in run %2.").arg(argument(2), argument(1)),
                         QStringLiteral("`archivist-lab trials <run>` lists them."), {}});
        }
        if (!parser.isSet(QStringLiteral("full"))) {
            QVariantList requests;
            for (const QVariant &item : trial->value(QStringLiteral("requests")).toList()) {
                QVariantMap request = item.toMap();
                request.remove(QStringLiteral("body"));
                requests.append(request);
            }
            trial->insert(QStringLiteral("requests"), requests);
        }
        QString text = QStringLiteral("%1  %2 on %3 (repetition %4): %5\n\nQ: %6\nA: %7\n\n")
                           .arg(argument(2), trial->value(QStringLiteral("variantId")).toString(), trial->value(QStringLiteral("caseId")).toString())
                           .arg(trial->value(QStringLiteral("repetition")).toInt())
                           .arg(trial->value(QStringLiteral("status")).toString(), trial->value(QStringLiteral("question")).toString(), trial->value(QStringLiteral("answer")).toString());
        text += QStringLiteral("Received:\n");
        for (const QVariant &item : trial->value(QStringLiteral("received")).toMap().value(QStringLiteral("sources")).toList()) {
            const QVariantMap source = item.toMap();
            text += QStringLiteral("  [%1] %2/%3 (%4 tokens)\n").arg(source.value(QStringLiteral("via")).toString(), source.value(QStringLiteral("library")).toString(),
                                                                     source.value(QStringLiteral("path")).toString()).arg(source.value(QStringLiteral("tokens")).toInt());
        }
        text += QStringLiteral("\nFindings:\n");
        for (const QVariant &item : trial->value(QStringLiteral("findings")).toList()) {
            const QVariantMap finding = item.toMap();
            const QVariant passed = finding.value(QStringLiteral("passed"));
            text += QStringLiteral("  %1 %2 = %3  %4\n").arg(passed.isNull() || !passed.isValid() ? QStringLiteral(" ") : passed.toBool() ? QStringLiteral("✓") : QStringLiteral("✗"),
                                                             pad(finding.value(QStringLiteral("metric")).toString(), 34))
                        .arg(finding.value(QStringLiteral("value")).toDouble())
                        .arg(finding.value(QStringLiteral("detail")).toString());
        }
        return respond(*trial, text);
    }
    if (command == QStringLiteral("export")) {
        const auto run = needRun(&failure);
        if (!run) {
            return fail(failure, 2);
        }
        const QString format = parser.value(QStringLiteral("format"));
        QString exportError;
        const QString content = exportRun(root, argument(1), format, &exportError);
        if (!exportError.isEmpty()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), exportError, {}, {}}, 2);
        }
        if (parser.isSet(QStringLiteral("out"))) {
            if (!Records::writeText(parser.value(QStringLiteral("out")), content)) {
                return fail({QStringLiteral("WRITE_FAILED"), QStringLiteral("Can't write %1.").arg(parser.value(QStringLiteral("out"))), {}, {}});
            }
            return respond(QVariantMap{{QStringLiteral("path"), QFileInfo(parser.value(QStringLiteral("out"))).absoluteFilePath()}, {QStringLiteral("format"), format}},
                           QStringLiteral("Wrote %1\n").arg(QFileInfo(parser.value(QStringLiteral("out"))).absoluteFilePath()));
        }
        if (g_json) {
            return respond(QVariantMap{{QStringLiteral("format"), format}, {QStringLiteral("content"), content}}, {});
        }
        out() << content;
        return 0;
    }
    if (command == QStringLiteral("propose")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        QString error;
        QVariantMap proposal = proposeFollowUp(root, argument(1), &error);
        if (proposal.isEmpty()) {
            return fail({QStringLiteral("NO_RESULTS"), error, {}, {}});
        }
        if (parser.isSet(QStringLiteral("save"))) {
            const QString path = Records::saveExperiment(root, proposal.value(QStringLiteral("definition")).toMap(), &error);
            if (path.isEmpty()) {
                return fail({QStringLiteral("WRITE_FAILED"), error, {}, {}});
            }
            proposal.insert(QStringLiteral("path"), path);
        }
        QString text;
        for (const QVariant &line : proposal.value(QStringLiteral("rationale")).toList()) {
            text += QStringLiteral("# %1\n").arg(line.toString());
        }
        text += proposal.value(QStringLiteral("yaml")).toString();
        if (proposal.contains(QStringLiteral("path"))) {
            text += QStringLiteral("\nSaved to %1\n").arg(proposal.value(QStringLiteral("path")).toString());
        }
        return respond(proposal, text);
    }
    if (command == QStringLiteral("rate")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        if (!Records::trial(root, argument(1), argument(2))) {
            return fail({QStringLiteral("TRIAL_NOT_FOUND"), QStringLiteral("No trial %1 in run %2.").arg(argument(2), argument(1)), {}, {}}, 2);
        }
        QVariantMap ratings;
        for (const QString &dimension : humanDimensions()) {
            if (!parser.isSet(dimension)) {
                continue;
            }
            bool number = false;
            const int value = parser.value(dimension).toInt(&number);
            if (!number || value < 1 || value > 5) {
                return fail({QStringLiteral("BAD_ARGUMENT"), QStringLiteral("--%1 is a whole number from 1 to 5.").arg(dimension), {}, {}}, 2);
            }
            ratings.insert(dimension, value);
        }
        const QString preference = parser.value(QStringLiteral("preference"));
        if (!preference.isEmpty() && !QStringList{QStringLiteral("this"), QStringLiteral("other"), QStringLiteral("tie")}.contains(preference)) {
            return fail({QStringLiteral("BAD_ARGUMENT"), QStringLiteral("--preference is this, other or tie."), {}, {}}, 2);
        }
        if (ratings.isEmpty() && preference.isEmpty()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), QStringLiteral("Give at least one rating (--overall, --accuracy, --clarity, --tone) or --preference."), {}, {}}, 2);
        }
        Records::addHumanRating(root, argument(1), {{QStringLiteral("trialId"), argument(2)}, {QStringLiteral("ratings"), ratings},
                                                    {QStringLiteral("preference"), preference}, {QStringLiteral("against"), parser.value(QStringLiteral("against"))},
                                                    {QStringLiteral("note"), parser.value(QStringLiteral("note"))}, {QStringLiteral("rater"), parser.value(QStringLiteral("rater"))}});
        QString error;
        writeResults(root, argument(1), &error);
        return respond(QVariantMap{{QStringLiteral("runId"), argument(1)}, {QStringLiteral("trialId"), argument(2)}, {QStringLiteral("ratings"), ratings}},
                       QStringLiteral("Rated %1; results updated.\n").arg(argument(2)));
    }
    if (command == QStringLiteral("feedback")) {
        if (!needRun(&failure)) {
            return fail(failure, 2);
        }
        const auto trial = Records::trial(root, argument(1), argument(2));
        if (!trial) {
            return fail({QStringLiteral("TRIAL_NOT_FOUND"), QStringLiteral("No trial %1 in run %2.").arg(argument(2), argument(1)), {}, {}}, 2);
        }
        if (parser.value(QStringLiteral("answer")).trimmed().isEmpty()) {
            return fail({QStringLiteral("BAD_ARGUMENT"), QStringLiteral("feedback needs --answer: what the right answer is."), {}, {}}, 2);
        }
        const auto planned = Records::readJson(QDir(Records::runDirectory(root, argument(1))).filePath(QStringLiteral("plan.json")));
        QVariantMap testCase;
        for (const QVariant &item : planned->value(QStringLiteral("cases")).toList()) {
            if (item.toMap().value(QStringLiteral("id")) == trial->value(QStringLiteral("caseId"))) {
                testCase = item.toMap();
            }
        }
        // A held-out case copied into development cases would leak the
        // held-out set into the cases people tune against.
        if (testCase.value(QStringLiteral("split")).toString() != QStringLiteral("dev")) {
            return fail({QStringLiteral("HELD_OUT"), QStringLiteral("%1 is a held-out case; feedback can only turn development cases into new cases.").arg(testCase.value(QStringLiteral("id")).toString()), {}, {}}, 2);
        }
        const QVariantMap feedbackCase{
            {QStringLiteral("id"), slug(QStringLiteral("feedback-%1-%2").arg(testCase.value(QStringLiteral("id")).toString(), argument(2)), 64)},
            {QStringLiteral("domain"), testCase.value(QStringLiteral("domain"))},
            {QStringLiteral("library"), testCase.value(QStringLiteral("library"))},
            {QStringLiteral("hat"), testCase.value(QStringLiteral("hat"))},
            {QStringLiteral("question"), testCase.value(QStringLiteral("question"))},
            {QStringLiteral("reference"), parser.value(QStringLiteral("answer"))},
            {QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QVariantList{parser.value(QStringLiteral("answer"))}}}},
            {QStringLiteral("sources"), testCase.value(QStringLiteral("sources"))},
            {QStringLiteral("rubric"), parser.value(QStringLiteral("note"))},
            {QStringLiteral("tags"), QVariantList{QStringLiteral("from-run-") + argument(1)}},
        };
        QString error;
        const QString id = appendFeedbackCase(planned->value(QStringLiteral("datasetDirectory")).toString(), feedbackCase, &error);
        if (id.isEmpty()) {
            return fail({QStringLiteral("WRITE_FAILED"), error, {}, {}});
        }
        return respond(QVariantMap{{QStringLiteral("caseId"), id}, {QStringLiteral("dataset"), planned->value(QStringLiteral("datasetDirectory"))}},
                       QStringLiteral("Added development case %1 to the dataset's feedback cases. Held-out cases are never changed.\n").arg(id));
    }
    return fail({QStringLiteral("UNKNOWN_COMMAND"), QStringLiteral("Unknown command %1.").arg(command), QStringLiteral("archivist-lab --help lists the commands."), {}}, 2);
}
