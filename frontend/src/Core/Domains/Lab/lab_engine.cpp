#include "Core/Domains/Lab/lab_engine.h"

#include "Core/Domains/Lab/lab_evaluators.h"
#include "Core/Domains/Lab/lab_gateway.h"
#include "Core/Domains/Lab/lab_metrics.h"
#include "Core/Domains/Lab/lab_mock_models.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Lab/lab_trial.h"
#include "Core/Domains/Models/model_prices.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Skills/skill_registry.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSysInfo>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace Lab
{
namespace
{
QString now()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

Issue issue(const QString &path, const QString &code, const QString &message, const QString &hint = {})
{
    return Issue{path, code, message, hint};
}

quint64 trialSeed(quint64 base, const QString &caseId, int repetition)
{
    // Identical for every variant of a case and repetition: comparisons are paired.
    const QByteArray digest = QCryptographicHash::hash(QStringLiteral("%1|%2|%3").arg(base).arg(caseId).arg(repetition).toUtf8(), QCryptographicHash::Sha256);
    quint64 seed = 0;
    for (int index = 0; index < 8; ++index) {
        seed = (seed << 8) | quint8(digest.at(index));
    }
    return seed & 0x1fffffffffffffULL; // stays exact in JSON
}

QString planPath(const QString &directory)
{
    return QDir(directory).filePath(QStringLiteral("plan.json"));
}

QString runPath(const QString &directory)
{
    return QDir(directory).filePath(QStringLiteral("run.json"));
}

QVariantMap findById(const QVariantList &items, const QString &id, const QString &key = QStringLiteral("id"))
{
    for (const QVariant &item : items) {
        if (item.toMap().value(key).toString() == id) {
            return item.toMap();
        }
    }
    return {};
}

QVariantMap estimate(const QVariantMap &normalized, const QVariantList &variantList, int caseCount)
{
    const int repetitions = normalized.value(QStringLiteral("repetitions")).toInt();
    const int perVariant = caseCount * repetitions;
    const QVariantMap judge = normalized.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")).toMap();
    const bool judging = judge.value(QStringLiteral("enabled")).toBool();
    const bool pairwise = judge.value(QStringLiteral("pairwise")).toBool();
    double requests = 0;
    double tokens = 0;
    qint64 worstMicros = 0;
    double seconds = 0;
    bool unknownPrice = false;
    for (const QVariant &item : variantList) {
        const QVariantMap config = item.toMap().value(QStringLiteral("config")).toMap();
        const QVariantMap engine = config.value(QStringLiteral("engine")).toMap();
        const QVariantMap context = config.value(QStringLiteral("context")).toMap().value(QStringLiteral("config")).toMap();
        const int total = context.value(QStringLiteral("totalTokens"), 16000).toInt();
        const int reserve = context.value(QStringLiteral("responseTokenReserve"), 2000).toInt();
        const bool tools = config.value(QStringLiteral("tools")).toMap().value(QStringLiteral("permissions")).toStringList().contains(QStringLiteral("library.read"));
        const double rounds = tools && engine.value(QStringLiteral("model")).toString() == QStringLiteral("mock-agentic") ? 1.5 : 1.1;
        requests += perVariant * rounds;
        const double inputPerTrial = std::min(total - reserve, 5000) * rounds;
        tokens += perVariant * (inputPerTrial + 200);
        const EngineRoute route = engineRoute(engine);
        if (route.route == QStringLiteral("mock")) {
            seconds += perVariant * 0.35;
        } else if (route.agentProvider == QStringLiteral("local")) {
            seconds += perVariant * 6.0;
        } else {
            seconds += perVariant * 4.0;
            const auto price = ModelPrices::find(route.agentProvider, engine.value(QStringLiteral("model")).toString());
            if (!price) {
                unknownPrice = true;
                continue;
            }
            const qint64 maxOut = engine.value(QStringLiteral("maxOutputTokens"), reserve).toLongLong();
            // The worst case, not the typical one: with library tools the
            // runtime may take up to 12 tool rounds plus a final answer.
            const qint64 worstRounds = tools ? 13 : 1;
            worstMicros += qint64(perVariant) * worstRounds * ((qint64(total - reserve) * price->input + maxOut * price->output) / 1'000'000);
        }
    }
    const int trials = perVariant * variantList.size();
    if (judging) {
        requests += trials;
        tokens += trials * 2500.0;
        const QVariantMap engine = judge.value(QStringLiteral("engine")).toMap();
        if (isPaidEngine(engine)) {
            if (const auto price = ModelPrices::find(engine.value(QStringLiteral("provider")).toString(), engine.value(QStringLiteral("model")).toString())) {
                worstMicros += qint64(trials) * ((6000LL * price->input + 600LL * price->output) / 1'000'000);
            } else {
                unknownPrice = true;
            }
        }
    }
    if (pairwise) {
        const qint64 pairs = perVariant * std::max<qsizetype>(0, variantList.size() - 1);
        requests += pairs;
        tokens += pairs * 3000.0;
        const QVariantMap engine = judge.value(QStringLiteral("engine")).toMap();
        if (isPaidEngine(engine)) {
            if (const auto price = ModelPrices::find(engine.value(QStringLiteral("provider")).toString(), engine.value(QStringLiteral("model")).toString())) {
                worstMicros += pairs * ((12000LL * price->input + 300LL * price->output) / 1'000'000);
            } else {
                unknownPrice = true;
            }
        }
    }
    const int concurrency = std::max(1, normalized.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxConcurrent")).toInt());
    const QVariantMap limits = normalized.value(QStringLiteral("limits")).toMap();
    QStringList overLimits;
    if (requests > limits.value(QStringLiteral("maxRequests")).toDouble()) {
        overLimits.append(QStringLiteral("maxRequests"));
    }
    if (tokens > limits.value(QStringLiteral("maxTokens")).toDouble()) {
        overLimits.append(QStringLiteral("maxTokens"));
    }
    if (seconds / concurrency > limits.value(QStringLiteral("maxRuntimeSeconds")).toDouble()) {
        overLimits.append(QStringLiteral("maxRuntimeSeconds"));
    }
    if (double(worstMicros) / 1e6 > limits.value(QStringLiteral("maxSpendUsd")).toDouble() && worstMicros > 0) {
        overLimits.append(QStringLiteral("maxSpendUsd"));
    }
    return {
        {QStringLiteral("trials"), trials},
        {QStringLiteral("requests"), qRound(requests)},
        {QStringLiteral("tokens"), qRound64(tokens)},
        {QStringLiteral("worstCaseSpendUsd"), double(worstMicros) / 1e6},
        {QStringLiteral("unknownPrices"), unknownPrice},
        {QStringLiteral("runtimeSeconds"), qRound(seconds / concurrency)},
        {QStringLiteral("paid"), usesPaidProviders(normalized)},
        {QStringLiteral("mayHitLimits"), overLimits},
        {QStringLiteral("note"), QStringLiteral("Estimates. The gateway enforces the limits on what is actually sent.")},
    };
}

QString usd(qint64 micros)
{
    return QStringLiteral("$%1").arg(double(micros) / 1e6, 0, 'f', micros < 10'000 ? 5 : 4);
}

QString number(double value, const QString &unit)
{
    if (unit == QStringLiteral("ratio")) {
        return QString::number(value, 'f', 3);
    }
    if (unit == QStringLiteral("usd-micros")) {
        return usd(qint64(value));
    }
    if (unit == QStringLiteral("ms")) {
        return QStringLiteral("%1 ms").arg(qRound(value));
    }
    return QString::number(value, 'f', std::abs(value) >= 100 ? 0 : 2);
}

// Every trial summary of a run, the latest line per trial id.
QVariantList latestSummaries(const QString &root, const QString &runId)
{
    QHash<QString, int> position;
    QVariantList out;
    for (const QVariant &item : Records::trialSummaries(root, runId)) {
        const QString id = item.toMap().value(QStringLiteral("trialId")).toString();
        if (position.contains(id)) {
            out[position.value(id)] = item;
        } else {
            position.insert(id, out.size());
            out.append(item);
        }
    }
    return out;
}

// What actually answered a trial, from its recorded requests: the models
// the provider said served it, their build fingerprints and the hashes of
// the standing instructions sent. Distinct values, in order seen.
QVariantMap servedBy(const QVariantMap &trial)
{
    QStringList models;
    QStringList fingerprints;
    QStringList instructions;
    for (const QVariant &item : trial.value(QStringLiteral("requests")).toList()) {
        const QVariantMap request = item.toMap();
        const QString endpoint = request.value(QStringLiteral("endpoint")).toString();
        if (endpoint != QStringLiteral("responses") && endpoint != QStringLiteral("chat/completions")) {
            continue; // embeddings are recorded by the index, not as an answering model
        }
        const auto add = [](QStringList &list, const QVariant &value) {
            if (!value.isNull() && !value.toString().isEmpty() && !list.contains(value.toString())) {
                list.append(value.toString());
            }
        };
        add(models, request.value(QStringLiteral("servedModel")));
        add(fingerprints, request.value(QStringLiteral("systemFingerprint")));
        add(instructions, request.value(QStringLiteral("instructionsSha256")));
    }
    return {{QStringLiteral("models"), models}, {QStringLiteral("fingerprints"), fingerprints}, {QStringLiteral("instructions"), instructions}};
}

QVariantMap trialSummary(const QVariantMap &trial)
{
    return {
        {QStringLiteral("served"), servedBy(trial)},
        {QStringLiteral("trialId"), trial.value(QStringLiteral("trialId"))},
        {QStringLiteral("index"), trial.value(QStringLiteral("index"))},
        {QStringLiteral("variantId"), trial.value(QStringLiteral("variantId"))},
        {QStringLiteral("caseId"), trial.value(QStringLiteral("caseId"))},
        {QStringLiteral("split"), trial.value(QStringLiteral("split"))},
        {QStringLiteral("domain"), trial.value(QStringLiteral("domain"))},
        {QStringLiteral("repetition"), trial.value(QStringLiteral("repetition"))},
        {QStringLiteral("status"), trial.value(QStringLiteral("status"))},
        {QStringLiteral("error"), trial.value(QStringLiteral("error"))},
        {QStringLiteral("metrics"), trial.value(QStringLiteral("metrics"))},
        {QStringLiteral("answer"), trial.value(QStringLiteral("answer")).toString().left(400)},
        {QStringLiteral("failedChecks"), trial.value(QStringLiteral("failedChecks"))},
        {QStringLiteral("judgePending"), trial.value(QStringLiteral("judgePending")).toBool()},
    };
}

QString gitOutput(const QStringList &arguments)
{
#ifdef ARCHIVIST_REPOSITORY_ROOT
    QProcess git;
    git.setWorkingDirectory(QStringLiteral(ARCHIVIST_REPOSITORY_ROOT));
    git.start(QStringLiteral("git"), arguments);
    if (!git.waitForFinished(3000) || git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0) {
        return {};
    }
    return QString::fromUtf8(git.readAllStandardOutput()).trimmed();
#else
    Q_UNUSED(arguments);
    return {};
#endif
}
} // namespace

PlanResult plan(const QString &definitionText, const QString &labRoot)
{
    PlanResult result;
    Issue parseError;
    const auto definition = parseDefinition(definitionText, &parseError);
    if (!definition) {
        Validation validation;
        validation.errors.append(parseError);
        result.validation = validation.toVariant();
        return result;
    }
    const QVariantMap datasetBlock = definition->value(QStringLiteral("dataset")).toMap();
    const QString datasetId = datasetBlock.value(QStringLiteral("id")).toString();
    std::optional<Dataset> dataset;
    QList<Issue> datasetIssues;
    if (!datasetId.isEmpty()) {
        const QString directory = findDataset(labRoot, datasetId, datasetBlock.value(QStringLiteral("version")).toInt());
        if (directory.isEmpty()) {
            datasetIssues.append(issue(QStringLiteral("dataset.id"), QStringLiteral("DATASET_NOT_FOUND"),
                                       QStringLiteral("No dataset \"%1\" version %2.").arg(datasetId).arg(datasetBlock.value(QStringLiteral("version")).toInt()),
                                       QStringLiteral("`archivist-lab datasets` lists the datasets and versions this build can see.")));
        } else {
            QString error;
            dataset = loadDataset(directory, &error);
            if (!dataset) {
                datasetIssues.append(issue(QStringLiteral("dataset"), QStringLiteral("DATASET_INVALID"), error));
            }
        }
    }
    Validation validation = validate(*definition, dataset ? dataset->cases : QVariantList{}, dataset ? dataset->hatIds() : QStringList{});
    validation.errors.append(datasetIssues);
    QVariantList variantList;
    QVariantList cases;
    if (validation.ok() && dataset) {
        variantList = variants(validation.normalized);
        cases = dataset->select(validation.normalized.value(QStringLiteral("dataset")).toMap());
        const int checkpoint = validation.normalized.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("checkpoint")).toInt();
        if (!dataset->timeline.isEmpty() && checkpoint <= 0) {
            validation.errors.append(issue(QStringLiteral("dataset.checkpoint"), QStringLiteral("CHECKPOINT"),
                                           QStringLiteral("This dataset is a timeline: choose the day to ask on (dataset.checkpoint)."),
                                           QStringLiteral("One of: %1.").arg(dataset->timeline.value(QStringLiteral("checkpoints")).toStringList().join(QStringLiteral(", ")))));
        } else if (dataset->timeline.isEmpty() && checkpoint > 0) {
            validation.errors.append(issue(QStringLiteral("dataset.checkpoint"), QStringLiteral("CHECKPOINT"), QStringLiteral("This dataset has no timeline, so no checkpoint.")));
        }
        if (cases.isEmpty()) {
            validation.errors.append(issue(QStringLiteral("dataset"), QStringLiteral("NO_CASES"), QStringLiteral("The dataset selection matches no case."),
                                           QStringLiteral("Check split, cases, tags and domains.")));
        }
        const qsizetype trials = cases.size() * variantList.size() * validation.normalized.value(QStringLiteral("repetitions")).toInt();
        if (trials > maximumTrials) {
            validation.errors.append(issue(QStringLiteral("repetitions"), QStringLiteral("TOO_MANY_TRIALS"),
                                           QStringLiteral("%1 trials; at most %2.").arg(trials).arg(maximumTrials)));
        }
    }
    result.validation = validation.toVariant();
    if (!validation.ok() || !dataset) {
        return result;
    }
    const QVariantMap normalized = validation.normalized;
    const quint64 baseSeed = normalized.value(QStringLiteral("seed")).toULongLong();
    const int repetitions = normalized.value(QStringLiteral("repetitions")).toInt();
    QVariantList trials;
    int index = 0;
    // Repetition-major, then case, then variant: a run stopped early still
    // compares every variant on the same cases.
    for (int repetition = 0; repetition < repetitions; ++repetition) {
        for (const QVariant &caseItem : std::as_const(cases)) {
            const QString caseId = caseItem.toMap().value(QStringLiteral("id")).toString();
            for (const QVariant &variantItem : std::as_const(variantList)) {
                ++index;
                trials.append(QVariantMap{
                    {QStringLiteral("trialId"), QStringLiteral("t%1").arg(index, 4, 10, QLatin1Char('0'))},
                    {QStringLiteral("index"), index},
                    {QStringLiteral("variantId"), variantItem.toMap().value(QStringLiteral("id"))},
                    {QStringLiteral("caseId"), caseId},
                    {QStringLiteral("repetition"), repetition},
                    {QStringLiteral("seed"), QString::number(trialSeed(baseSeed, caseId, repetition))},
                });
            }
        }
    }
    QVariantMap datasetSummary = dataset->summary();
    datasetSummary.insert(QStringLiteral("selected"), cases.size());
    result.ok = true;
    result.plan = {
        {QStringLiteral("definition"), normalized},
        {QStringLiteral("definitionHash"), canonicalHash(normalized)},
        {QStringLiteral("datasetDirectory"), dataset->directory},
        {QStringLiteral("dataset"), datasetSummary},
        {QStringLiteral("variants"), variantList},
        {QStringLiteral("cases"), cases},
        {QStringLiteral("trials"), trials},
        {QStringLiteral("estimate"), estimate(normalized, variantList, int(cases.size()))},
        {QStringLiteral("engineVersion"), engineVersion},
    };
    return result;
}

// The build doing the work: anything here that differs between two
// attempts of one run means their trials came from different programs.
QString executableHash()
{
    static const QString hash = []() {
        QFile file(QCoreApplication::applicationFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            return QString();
        }
        QCryptographicHash sha(QCryptographicHash::Sha256);
        sha.addData(&file);
        return QString::fromLatin1(sha.result().toHex());
    }();
    return hash;
}

const QStringList &buildIdentityKeys()
{
    static const QStringList keys{QStringLiteral("executableSha256"), QStringLiteral("engineVersion"), QStringLiteral("mockModels"),
                                  QStringLiteral("mockEmbeddings"), QStringLiteral("evaluators"), QStringLiteral("qt")};
    return keys;
}

QVariantMap buildProvenance()
{
    const QString revision = gitOutput({QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    const QString changes = gitOutput({QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("--untracked-files=no")});
    return {
        {QStringLiteral("sourceRevision"), revision.isEmpty() ? QVariant() : QVariant(revision)},
        {QStringLiteral("sourceDirty"), revision.isEmpty() ? QVariant() : QVariant(!changes.isEmpty())},
        {QStringLiteral("branch"), gitOutput({QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")})},
        {QStringLiteral("engineVersion"), engineVersion},
        {QStringLiteral("mockModels"), Mock::modelsVersion},
        {QStringLiteral("mockEmbeddings"), Mock::embeddingModelVersion},
        {QStringLiteral("qt"), QString::fromLatin1(qVersion())},
        {QStringLiteral("os"), QSysInfo::prettyProductName()},
        {QStringLiteral("cpu"), QSysInfo::currentCpuArchitecture()},
        {QStringLiteral("pricesCheckedOn"), ModelPrices::checkedOn},
        {QStringLiteral("executable"), QFileInfo(QCoreApplication::applicationFilePath()).fileName()},
        {QStringLiteral("executableSha256"), executableHash()},
        {QStringLiteral("evaluators"), evaluatorVersions(defaultEvaluatorIds())},
    };
}

QString createRun(const QString &labRoot, const QString &definitionText, const QString &startedBy, const Authorization &authorization, QString *error)
{
    const PlanResult planned = plan(definitionText, labRoot);
    if (!planned.ok) {
        if (error) {
            const QVariantList errors = planned.validation.value(QStringLiteral("errors")).toList();
            const QVariantMap first = errors.value(0).toMap();
            *error = errors.isEmpty() ? QStringLiteral("The definition isn't valid.")
                                      : QStringLiteral("%1 (%2 at %3)%4").arg(first.value(QStringLiteral("message")).toString(), first.value(QStringLiteral("code")).toString(),
                                                                         first.value(QStringLiteral("path")).toString(),
                                                                         errors.size() > 1 ? QStringLiteral(" and %1 more").arg(errors.size() - 1) : QString());
        }
        return {};
    }
    const QVariantMap normalized = planned.plan.value(QStringLiteral("definition")).toMap();
    const qint64 definitionCap = qRound64(normalized.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxSpendUsd")).toDouble() * 1e6);
    if (usesPaidProviders(normalized)) {
        if (!authorization.paid || authorization.maxSpendMicros <= 0) {
            if (error) {
                *error = QStringLiteral("This experiment sends paid requests. A person must allow it when starting the run (archivist-lab run --allow-paid --max-spend <dollars>, "
                                        "or the confirmation in the app). Nothing was sent.");
            }
            return {};
        }
    }
    const QString runId = Records::newRunId();
    const QString directory = Records::runDirectory(labRoot, runId);
    if (!QDir().mkpath(directory)) {
        if (error) {
            *error = QStringLiteral("Can't create %1.").arg(directory);
        }
        return {};
    }
    Records::writeText(QDir(directory).filePath(QStringLiteral("experiment.yaml")), definitionText);
    Records::writeJson(planPath(directory), planned.plan);
    const qint64 cap = usesPaidProviders(normalized) ? std::min(definitionCap, authorization.maxSpendMicros) : 0;
    const QVariantMap dataset = planned.plan.value(QStringLiteral("dataset")).toMap();
    QVariantList variantList;
    for (const QVariant &item : planned.plan.value(QStringLiteral("variants")).toList()) {
        const QVariantMap variant = item.toMap();
        variantList.append(QVariantMap{{QStringLiteral("id"), variant.value(QStringLiteral("id"))},
                                       {QStringLiteral("label"), variant.value(QStringLiteral("label"))},
                                       {QStringLiteral("role"), variant.value(QStringLiteral("role"))},
                                       {QStringLiteral("hash"), variant.value(QStringLiteral("hash"))}});
    }
    const QVariantMap run{
        {QStringLiteral("schema"), Records::runSchema},
        {QStringLiteral("schemaVersion"), Records::schemaVersion},
        {QStringLiteral("runId"), runId},
        {QStringLiteral("experimentId"), normalized.value(QStringLiteral("id"))},
        {QStringLiteral("title"), normalized.value(QStringLiteral("title"))},
        {QStringLiteral("hypothesis"), normalized.value(QStringLiteral("hypothesis")).toString().isEmpty() ? normalized.value(QStringLiteral("objective"))
                                                                                                         : normalized.value(QStringLiteral("hypothesis"))},
        {QStringLiteral("status"), Records::queued},
        {QStringLiteral("createdAt"), now()},
        {QStringLiteral("startedBy"), startedBy},
        {QStringLiteral("definitionHash"), planned.plan.value(QStringLiteral("definitionHash"))},
        {QStringLiteral("dataset"), QVariantMap{{QStringLiteral("id"), dataset.value(QStringLiteral("id"))},
                                                {QStringLiteral("version"), dataset.value(QStringLiteral("version"))},
                                                {QStringLiteral("sha256"), dataset.value(QStringLiteral("sha256"))},
                                                {QStringLiteral("split"), normalized.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("split"))},
                                                {QStringLiteral("cases"), dataset.value(QStringLiteral("selected"))}}},
        {QStringLiteral("variants"), variantList},
        {QStringLiteral("limits"), normalized.value(QStringLiteral("limits"))},
        {QStringLiteral("authorization"), QVariantMap{{QStringLiteral("paid"), usesPaidProviders(normalized) && authorization.paid},
                                                      {QStringLiteral("maxSpendUsd"), double(cap) / 1e6}}},
        {QStringLiteral("estimate"), planned.plan.value(QStringLiteral("estimate"))},
        {QStringLiteral("progress"), QVariantMap{{QStringLiteral("total"), planned.plan.value(QStringLiteral("trials")).toList().size()},
                                                 {QStringLiteral("done"), 0}}},
        {QStringLiteral("provenance"), buildProvenance()},
    };
    Records::writeJson(runPath(directory), run);
    return runId;
}

// ---- results and report -----------------------------------------------------

bool writeResults(const QString &labRoot, const QString &runId, QString *error)
{
    const QString directory = Records::runDirectory(labRoot, runId);
    const auto run = Records::readRun(labRoot, runId);
    const auto planned = Records::readJson(planPath(directory));
    if (!run || !planned) {
        if (error) {
            *error = QStringLiteral("No run %1.").arg(runId);
        }
        return false;
    }
    // People's ratings join the trials they rate.
    QHash<QString, QMap<QString, QList<double>>> human;
    const QVariantList ratings = Records::humanRatings(labRoot, runId);
    for (const QVariant &item : ratings) {
        const QVariantMap rating = item.toMap();
        for (const Finding &finding : humanFindings(rating)) {
            human[rating.value(QStringLiteral("trialId")).toString()][finding.metric].append(finding.value);
        }
    }
    QVariantList trials;
    int completed = 0;
    for (const QVariant &item : latestSummaries(labRoot, runId)) {
        QVariantMap trial = item.toMap();
        const QString status = trial.value(QStringLiteral("status")).toString();
        if (status == QStringLiteral("cancelled") || status == QStringLiteral("stopped")) {
            continue; // never ran to an outcome; a resume runs them again
        }
        completed += status == QStringLiteral("completed") ? 1 : 0;
        const auto ratingsOf = human.constFind(trial.value(QStringLiteral("trialId")).toString());
        if (ratingsOf != human.constEnd()) {
            QVariantMap metrics = trial.value(QStringLiteral("metrics")).toMap();
            for (auto it = ratingsOf->constBegin(); it != ratingsOf->constEnd(); ++it) {
                double sum = 0;
                for (double value : it.value()) {
                    sum += value;
                }
                metrics.insert(it.key(), sum / double(it.value().size()));
            }
            trial.insert(QStringLiteral("metrics"), metrics);
        }
        trials.append(trial);
    }
    const QVariantMap definition = planned->value(QStringLiteral("definition")).toMap();
    QVariantMap aggregated = aggregate(planned->value(QStringLiteral("variants")).toList(), trials, definition.value(QStringLiteral("evaluation")).toMap(),
                                       planned->value(QStringLiteral("trials")).toList(), evidenceOf(planned->value(QStringLiteral("cases")).toList()));
    const bool mockOnly = !usesPaidProviders(definition) && [&]() {
        for (const QVariant &item : planned->value(QStringLiteral("variants")).toList()) {
            if (item.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString() != QStringLiteral("mock")) {
                return false;
            }
        }
        return true;
    }();
    QVariantList notes = aggregated.value(QStringLiteral("notes")).toList();
    if (mockOnly) {
        notes.prepend(QStringLiteral("Every variant used Archivist's scripted models. These results measure the context pipeline (what reached the model, at what cost), "
                                     "not a real model's intelligence."));
    }
    aggregated.insert(QStringLiteral("notes"), notes);
    QVariantList evaluatorIds;
    for (const QVariant &id : definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("evaluators")).toList()) {
        evaluatorIds.append(id);
    }
    QVariantMap results = aggregated;
    results.insert(QStringLiteral("schema"), Records::resultsSchema);
    results.insert(QStringLiteral("schemaVersion"), Records::schemaVersion);
    results.insert(QStringLiteral("runId"), runId);
    results.insert(QStringLiteral("experimentId"), run->value(QStringLiteral("experimentId")));
    results.insert(QStringLiteral("title"), run->value(QStringLiteral("title")));
    results.insert(QStringLiteral("hypothesis"), run->value(QStringLiteral("hypothesis")));
    results.insert(QStringLiteral("status"), run->value(QStringLiteral("status")));
    results.insert(QStringLiteral("generatedAt"), now());
    results.insert(QStringLiteral("mockOnly"), mockOnly);
    results.insert(QStringLiteral("trialsCounted"), trials.size());
    results.insert(QStringLiteral("trialsCompleted"), completed);
    results.insert(QStringLiteral("humanRatings"), ratings.size());
    results.insert(QStringLiteral("dataset"), run->value(QStringLiteral("dataset")));
    results.insert(QStringLiteral("usage"), run->value(QStringLiteral("usage")));
    // Per variant, what answered: the model the definition asked for and
    // what the provider said served it (a local server may load another
    // file under the same name), with the prompt fingerprints sent.
    {
        QMap<QString, QVariantMap> served;
        for (const QVariant &item : std::as_const(trials)) {
            const QVariantMap trial = item.toMap();
            QVariantMap &entry = served[trial.value(QStringLiteral("variantId")).toString()];
            const QVariantMap seen = trial.value(QStringLiteral("served")).toMap();
            for (const QString &key : {QStringLiteral("models"), QStringLiteral("fingerprints"), QStringLiteral("instructions")}) {
                QStringList list = entry.value(key).toStringList();
                for (const QString &value : seen.value(key).toStringList()) {
                    if (!list.contains(value)) {
                        list.append(value);
                    }
                }
                entry.insert(key, list);
            }
        }
        QVariantMap byVariant;
        for (const QVariant &item : planned->value(QStringLiteral("variants")).toList()) {
            const QVariantMap variant = item.toMap();
            QVariantMap entry = served.value(variant.value(QStringLiteral("id")).toString());
            entry.insert(QStringLiteral("asked"), variant.value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap().value(QStringLiteral("model")));
            byVariant.insert(variant.value(QStringLiteral("id")).toString(), entry);
        }
        results.insert(QStringLiteral("served"), byVariant);
    }
    // The versions that judged the trials: the runner's, recorded when it started.
    {
        const QVariantMap recorded = run->value(QStringLiteral("provenance")).toMap().value(QStringLiteral("evaluators")).toMap();
        QVariantMap used;
        for (const QString &id : definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("evaluators")).toStringList()) {
            if (recorded.contains(id)) {
                used.insert(id, recorded.value(id));
            }
        }
        if (recorded.contains(judgeEvaluatorId)) {
            used.insert(judgeEvaluatorId, recorded.value(judgeEvaluatorId));
        }
        results.insert(QStringLiteral("evaluators"), recorded.isEmpty() ? QVariant(evaluatorVersions(definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("evaluators")).toStringList()))
                                                                         : QVariant(used));
    }
    results.insert(QStringLiteral("judge"), definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")));
    results.insert(QStringLiteral("provenance"), run->value(QStringLiteral("provenance")));
    results.insert(QStringLiteral("seed"), definition.value(QStringLiteral("seed")));
    Records::writeJson(QDir(directory).filePath(QStringLiteral("results.json")), results);
    Records::writeText(QDir(directory).filePath(QStringLiteral("report.md")), renderReport(*run, *planned, results));
    return true;
}

QString renderReport(const QVariantMap &run, const QVariantMap &planned, const QVariantMap &results)
{
    QStringList lines;
    const QVariantMap definition = planned.value(QStringLiteral("definition")).toMap();
    lines << QStringLiteral("# %1").arg(run.value(QStringLiteral("title")).toString()) << QString();
    lines << QStringLiteral("Run `%1` of experiment `%2`, %3. Status: **%4**.")
                 .arg(run.value(QStringLiteral("runId")).toString(), run.value(QStringLiteral("experimentId")).toString(),
                      run.value(QStringLiteral("createdAt")).toString().left(16).replace(QLatin1Char('T'), QLatin1Char(' ')), run.value(QStringLiteral("status")).toString());
    if (!run.value(QStringLiteral("stopReason")).toString().isEmpty()) {
        lines << QString() << QStringLiteral("Stopped: %1").arg(run.value(QStringLiteral("stopReason")).toString());
    }
    lines << QString() << QStringLiteral("**Hypothesis.** %1").arg(run.value(QStringLiteral("hypothesis")).toString()) << QString();
    const QVariantMap dataset = run.value(QStringLiteral("dataset")).toMap();
    lines << QStringLiteral("Dataset `%1` v%2 (%3 split, %4 cases, sha256 %5), %6 repetitions, seed %7.")
                 .arg(dataset.value(QStringLiteral("id")).toString())
                 .arg(dataset.value(QStringLiteral("version")).toInt())
                 .arg(dataset.value(QStringLiteral("split")).toString())
                 .arg(dataset.value(QStringLiteral("cases")).toInt())
                 .arg(dataset.value(QStringLiteral("sha256")).toString().left(12))
                 .arg(definition.value(QStringLiteral("repetitions")).toInt())
                 .arg(definition.value(QStringLiteral("seed")).toString());
    lines << QString();
    for (const QVariant &note : results.value(QStringLiteral("notes")).toList()) {
        lines << QStringLiteral("> %1").arg(note.toString());
    }
    lines << QString() << QStringLiteral("## Verdicts") << QString();
    lines << QStringLiteral("| Candidate | Verdict | Evidence | Cases better / worse / same | Why |");
    lines << QStringLiteral("| --- | --- | --- | --- | --- |");
    for (const QVariant &item : results.value(QStringLiteral("comparisons")).toList()) {
        const QVariantMap comparison = item.toMap();
        QStringList reasons;
        for (const QVariant &reason : comparison.value(QStringLiteral("reasons")).toList()) {
            reasons.append(reason.toString());
        }
        lines << QStringLiteral("| %1 | **%2** | %3 | %4 / %5 / %6 | %7 |")
                     .arg(comparison.value(QStringLiteral("label")).toString(), comparison.value(QStringLiteral("verdict")).toString(),
                          comparison.value(QStringLiteral("summary")).toString())
                     .arg(comparison.value(QStringLiteral("wins")).toInt())
                     .arg(comparison.value(QStringLiteral("losses")).toInt())
                     .arg(comparison.value(QStringLiteral("ties")).toInt())
                     .arg(reasons.join(QStringLiteral("; ")));
    }
    lines << QString() << QStringLiteral("## Measurements") << QString();
    const QVariantList variantList = results.value(QStringLiteral("variants")).toList();
    QStringList header{QStringLiteral("Metric")};
    QStringList rule{QStringLiteral("---")};
    for (const QVariant &item : variantList) {
        header << item.toMap().value(QStringLiteral("label")).toString();
        rule << QStringLiteral("---");
    }
    lines << QStringLiteral("| %1 |").arg(header.join(QStringLiteral(" | "))) << QStringLiteral("| %1 |").arg(rule.join(QStringLiteral(" | ")));
    for (const MetricInfo &info : metricCatalog()) {
        QStringList row{QStringLiteral("%1%2").arg(info.label, info.kind == QStringLiteral("estimated") ? QStringLiteral(" (est.)") : QString())};
        bool any = false;
        for (const QVariant &item : variantList) {
            const QVariantMap summary = item.toMap().value(QStringLiteral("metrics")).toMap().value(info.id).toMap();
            if (summary.value(QStringLiteral("n")).toInt() == 0) {
                row << QStringLiteral("–");
                continue;
            }
            any = true;
            const QVariantList ci = summary.value(QStringLiteral("ci95")).toList();
            row << (ci.size() == 2 && summary.value(QStringLiteral("n")).toInt() > 1
                        ? QStringLiteral("%1 [%2, %3]").arg(number(summary.value(QStringLiteral("mean")).toDouble(), info.unit),
                                                            number(ci.at(0).toDouble(), info.unit), number(ci.at(1).toDouble(), info.unit))
                        : number(summary.value(QStringLiteral("mean")).toDouble(), info.unit));
        }
        if (any) {
            lines << QStringLiteral("| %1 |").arg(row.join(QStringLiteral(" | ")));
        }
    }
    lines << QString() << QStringLiteral("Means with 95% confidence intervals across cases (repetitions of a case are averaged first). Trials per variant: ");
    QStringList counts;
    for (const QVariant &item : variantList) {
        const QVariantMap variant = item.toMap();
        const QVariantMap coverage = variant.value(QStringLiteral("coverage")).toMap();
        counts << QStringLiteral("%1 %2 of %3 evaluated (%4 failed, %5 never ran, %6 unevaluated)")
                      .arg(variant.value(QStringLiteral("label")).toString())
                      .arg(coverage.value(QStringLiteral("evaluated")).toInt())
                      .arg(coverage.value(QStringLiteral("planned")).toInt())
                      .arg(coverage.value(QStringLiteral("failed")).toInt())
                      .arg(coverage.value(QStringLiteral("missing")).toInt())
                      .arg(coverage.value(QStringLiteral("unevaluated")).toInt());
    }
    lines.last() += counts.join(QStringLiteral(", ")) + QLatin1Char('.');

    lines << QString() << QStringLiteral("## Variants") << QString();
    for (const QVariant &item : planned.value(QStringLiteral("variants")).toList()) {
        const QVariantMap variant = item.toMap();
        QStringList changes;
        const QVariantMap changed = variant.value(QStringLiteral("changes")).toMap();
        for (auto it = changed.constBegin(); it != changed.constEnd(); ++it) {
            changes << QStringLiteral("`%1` = `%2`").arg(it.key(), QString::fromUtf8(canonicalJson(it.value())));
        }
        lines << QStringLiteral("- **%1** (%2, config %3)%4%5")
                     .arg(variant.value(QStringLiteral("label")).toString(), variant.value(QStringLiteral("role")).toString(),
                          variant.value(QStringLiteral("hash")).toString().left(10),
                          changes.isEmpty() ? QString() : QStringLiteral(": ") + changes.join(QStringLiteral(", ")),
                          variant.value(QStringLiteral("description")).toString().isEmpty() ? QString() : QStringLiteral(". ") + variant.value(QStringLiteral("description")).toString());
    }
    const QVariantMap served = results.value(QStringLiteral("served")).toMap();
    if (!served.isEmpty()) {
        lines << QString() << QStringLiteral("## What answered") << QString();
        for (auto it = served.constBegin(); it != served.constEnd(); ++it) {
            const QVariantMap entry = it.value().toMap();
            const QStringList models = entry.value(QStringLiteral("models")).toStringList();
            const QStringList fingerprints = entry.value(QStringLiteral("fingerprints")).toStringList();
            QStringList prompts;
            for (const QString &hash : entry.value(QStringLiteral("instructions")).toStringList()) {
                prompts.append(hash.left(12));
            }
            lines << QStringLiteral("- **%1**: asked for `%2`; served by %3%4; instructions %5")
                         .arg(it.key(), entry.value(QStringLiteral("asked")).toString(),
                              models.isEmpty() ? QStringLiteral("(not reported)") : QStringLiteral("`") + models.join(QStringLiteral("`, `")) + QStringLiteral("`"),
                              fingerprints.isEmpty() ? QString() : QStringLiteral(" (fingerprint %1)").arg(fingerprints.join(QStringLiteral(", "))),
                              prompts.isEmpty() ? QStringLiteral("(none)") : prompts.join(QStringLiteral(", ")));
        }
    }
    const QVariantMap usage = run.value(QStringLiteral("usage")).toMap();
    lines << QString() << QStringLiteral("## Usage and limits") << QString();
    // Requests that reported no usage are charged their reservation for the
    // budget, so the totals are then an upper bound for limits, not a count.
    const int unreported = usage.value(QStringLiteral("unreportedUsage")).toInt();
    if (unreported > 0) {
        lines << QStringLiteral("%1 requests (%2 refused); tokens unknown: %3 of them reported no usage (the budget charged them %4 reserved tokens), %5 spent at list prices, %6 estimated.")
                     .arg(usage.value(QStringLiteral("requests")).toInt())
                     .arg(usage.value(QStringLiteral("refused")).toInt())
                     .arg(unreported)
                     .arg(usage.value(QStringLiteral("inputTokens")).toLongLong() + usage.value(QStringLiteral("outputTokens")).toLongLong())
                     .arg(usd(usage.value(QStringLiteral("spentMicros")).toLongLong()), usd(usage.value(QStringLiteral("estimatedCostMicros")).toLongLong()));
    } else {
        lines << QStringLiteral("%1 requests (%2 refused), %3 input and %4 output tokens, %5 spent at list prices, %6 estimated.")
                     .arg(usage.value(QStringLiteral("requests")).toInt())
                     .arg(usage.value(QStringLiteral("refused")).toInt())
                     .arg(usage.value(QStringLiteral("inputTokens")).toLongLong())
                     .arg(usage.value(QStringLiteral("outputTokens")).toLongLong())
                     .arg(usd(usage.value(QStringLiteral("spentMicros")).toLongLong()), usd(usage.value(QStringLiteral("estimatedCostMicros")).toLongLong()));
    }
    if (usage.value(QStringLiteral("unconfirmedMicros")).toLongLong() > 0) {
        lines << QStringLiteral("Of that, %1 is the provider's reported usage and up to %2 is an estimate, at the worst case, for requests that reported nothing (failed, aborted or lost).")
                     .arg(usd(usage.value(QStringLiteral("confirmedMicros")).toLongLong()), usd(usage.value(QStringLiteral("unconfirmedMicros")).toLongLong()));
    }
    const QVariantMap limits = run.value(QStringLiteral("limits")).toMap();
    lines << QStringLiteral("Limits: %1 requests, %2 concurrent, %3 tokens, $%4, %5 s. Paid requests %6.")
                 .arg(limits.value(QStringLiteral("maxRequests")).toInt())
                 .arg(limits.value(QStringLiteral("maxConcurrent")).toInt())
                 .arg(limits.value(QStringLiteral("maxTokens")).toLongLong())
                 .arg(limits.value(QStringLiteral("maxSpendUsd")).toDouble())
                 .arg(limits.value(QStringLiteral("maxRuntimeSeconds")).toInt())
                 .arg(run.value(QStringLiteral("authorization")).toMap().value(QStringLiteral("paid")).toBool()
                          ? QStringLiteral("allowed up to $%1").arg(run.value(QStringLiteral("authorization")).toMap().value(QStringLiteral("maxSpendUsd")).toDouble())
                          : QStringLiteral("not allowed"));
    const QVariantMap provenance = run.value(QStringLiteral("provenance")).toMap();
    lines << QString() << QStringLiteral("## Provenance") << QString();
    lines << QStringLiteral("Source %1%2, %3, Qt %4, %5; definition sha256 %6; evaluators %7.")
                 .arg(provenance.value(QStringLiteral("sourceRevision")).toString().left(12).isEmpty() ? QStringLiteral("(unknown)") : provenance.value(QStringLiteral("sourceRevision")).toString().left(12),
                      provenance.value(QStringLiteral("sourceDirty")).toBool() ? QStringLiteral(" with local changes") : QString(),
                      provenance.value(QStringLiteral("engineVersion")).toString(), provenance.value(QStringLiteral("qt")).toString(),
                      provenance.value(QStringLiteral("os")).toString(), run.value(QStringLiteral("definitionHash")).toString().left(12),
                      QString::fromUtf8(canonicalJson(results.value(QStringLiteral("evaluators")))));
    lines << QString() << QStringLiteral("Inspect a trial: `npm run lab -- trial %1 <trial id>`. Compare: `npm run lab -- compare %1`. Follow-up: `npm run lab -- propose %1`.")
                              .arg(run.value(QStringLiteral("runId")).toString());
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

// The baseline's value for a dimension: set in its config, else the
// dimension's default (the compiler's own).
static QVariant baselineValue(const QVariantList &variants, const QString &path)
{
    const QVariant set = valueAt(variants.value(0).toMap().value(QStringLiteral("config")).toMap(), path);
    if (set.isValid() && !set.isNull()) {
        return set;
    }
    for (const QVariant &item : dimensions()) {
        if (item.toMap().value(QStringLiteral("path")).toString() == path) {
            return item.toMap().value(QStringLiteral("default"));
        }
    }
    return {};
}

QVariantMap proposeFollowUp(const QString &labRoot, const QString &runId, QString *error)
{
    const auto results = Records::results(labRoot, runId);
    const auto planned = Records::readJson(planPath(Records::runDirectory(labRoot, runId)));
    if (!results || !planned) {
        if (error) {
            *error = QStringLiteral("Run %1 has no results yet.").arg(runId);
        }
        return {};
    }
    QVariantMap definition = planned->value(QStringLiteral("definition")).toMap();
    const QVariantList variantList = planned->value(QStringLiteral("variants")).toList();
    // Follow-ups stand only on complete, valid results.
    QStringList incomplete;
    for (const QVariant &item : results->value(QStringLiteral("comparisons")).toList()) {
        if (item.toMap().value(QStringLiteral("verdict")).toString() == verdictIncomplete) {
            incomplete.append(item.toMap().value(QStringLiteral("label")).toString());
        }
    }
    if (!incomplete.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Run %1 is incomplete for %2, so it supports no follow-up. Resume it (or rerun it) until every planned trial is evaluated.")
                         .arg(runId, incomplete.join(QStringLiteral(", ")));
        }
        return {};
    }
    // Held-out results confirm or refute; tuning against them would spend the
    // held-out cases. What to do with a confirmed change is a person's call.
    // Judged from the cases the run actually evaluated, never the split
    // label: "all", a mix, or a case of unknown split is not development
    // data (evidenceOf).
    if (const QString evidence = evidenceOf(planned->value(QStringLiteral("cases")).toList()); evidence != evidenceExploratory) {
        if (evidence != evidenceConfirmatory) {
            if (error) {
                *error = evidence == evidenceDiagnostic
                    ? QStringLiteral("Run %1 mixed development and held-out cases, so its verdicts are diagnostic. The Lab proposes no tuning from them: "
                                     "that would tune on held-out data. Run the idea on development cases (split: dev).")
                          .arg(runId)
                    : QStringLiteral("Run %1 includes cases whose split isn't known (dev, heldout or confirm), so the Lab proposes no tuning from it.").arg(runId);
            }
            return {};
        }
        QStringList outcomes;
        for (const QVariant &item : results->value(QStringLiteral("comparisons")).toList()) {
            outcomes.append(QStringLiteral("%1: %2").arg(item.toMap().value(QStringLiteral("label")).toString(), item.toMap().value(QStringLiteral("verdict")).toString()));
        }
        if (error) {
            *error = QStringLiteral("Run %1 used held-out cases, so its verdicts are confirmatory (%2). The Lab proposes no tuning against held-out results, "
                                    "and promotes nothing: a person decides what to adopt. A new idea starts a new experiment on development cases.")
                         .arg(runId, outcomes.join(QStringLiteral("; ")));
        }
        return {};
    }
    QVariantList keep;
    QStringList rationale;
    bool confirm = false;
    bool moreEvidence = false;
    // One sweep per parameter, between the baseline and the change nearest
    // to it: two rejected doses of one setting need one sweep, not two.
    QMap<QString, QPair<double, QVariant>> sweepTargets;
    const auto addSweep = [&](const QString &parameter, const QVariant &change) {
        bool numeric = false;
        const double from = baselineValue(variantList, parameter).toDouble(&numeric);
        bool numericTo = false;
        const double to = change.toDouble(&numericTo);
        if (!numeric || !numericTo || from == to || change.typeId() == QMetaType::Bool) {
            return false;
        }
        const auto existing = sweepTargets.constFind(parameter);
        if (existing == sweepTargets.constEnd() || std::abs(to - from) < std::abs(existing->second.toDouble() - from)) {
            sweepTargets.insert(parameter, {from, change});
        }
        return true;
    };
    for (const QVariant &item : results->value(QStringLiteral("comparisons")).toList()) {
        const QVariantMap comparison = item.toMap();
        const QString id = comparison.value(QStringLiteral("candidateId")).toString();
        const QString verdict = comparison.value(QStringLiteral("verdict")).toString();
        const QVariantMap variant = findById(variantList, id);
        const QVariantMap changes = variant.value(QStringLiteral("changes")).toMap();
        if (verdict == verdictBetter || verdict == verdictEfficient) {
            keep.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("label"), variant.value(QStringLiteral("label"))}, {QStringLiteral("changes"), changes}});
            confirm = true;
            rationale << QStringLiteral("%1 was %2 on development cases (exploratory): confirm it on the held-out split before trusting it.")
                             .arg(variant.value(QStringLiteral("label")).toString(), verdict);
        } else if (verdict == verdictTradeoff) {
            keep.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("label"), variant.value(QStringLiteral("label"))}, {QStringLiteral("changes"), changes}});
            for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
                if (addSweep(it.key(), it.value())) {
                    rationale << QStringLiteral("%1 traded quality for efficiency: sweep %2 between %3 and %4 to find where it stops paying.")
                                     .arg(variant.value(QStringLiteral("label")).toString(), it.key(), baselineValue(variantList, it.key()).toString(),
                                          it.value().toString());
                }
            }
        } else if (verdict == verdictNoDifference || verdict == verdictInsufficient) {
            keep.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("label"), variant.value(QStringLiteral("label"))}, {QStringLiteral("changes"), changes}});
            moreEvidence = true;
            rationale << QStringLiteral("%1 showed no clear difference: run more repetitions and cases before deciding.").arg(variant.value(QStringLiteral("label")).toString());
        } else {
            // A rejected change to a number may still work in a smaller dose.
            bool softened = false;
            for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
                if (addSweep(it.key(), it.value())) {
                    softened = true;
                    rationale << QStringLiteral("%1 was %2: sweep %3 between %4 and %5 to find where it starts to break.")
                                     .arg(variant.value(QStringLiteral("label")).toString(), verdict, it.key(), baselineValue(variantList, it.key()).toString(),
                                          it.value().toString());
                }
            }
            if (!softened) {
                rationale << QStringLiteral("Dropped %1 (%2).").arg(variant.value(QStringLiteral("label")).toString(), verdict);
            }
        }
    }
    // A confirmation run on held-out cases carries only the candidates it
    // confirms: sweeping or re-testing others there would tune on held-out data.
    if (confirm) {
        QVariantList confirmed;
        for (const QVariant &item : std::as_const(keep)) {
            const QString verdict = findById(results->value(QStringLiteral("comparisons")).toList(), item.toMap().value(QStringLiteral("id")).toString(), QStringLiteral("candidateId"))
                                        .value(QStringLiteral("verdict")).toString();
            if (verdict == verdictBetter || verdict == verdictEfficient) {
                confirmed.append(item);
            }
        }
        if (confirmed.size() < keep.size() || !sweepTargets.isEmpty()) {
            rationale << QStringLiteral("Other candidates and sweeps stay on development cases in a separate experiment.");
        }
        keep = confirmed;
        sweepTargets.clear();
        moreEvidence = false;
    }
    // The plan keeps the baseline normalized as {label, description, config};
    // a definition spells its config fields beside the label.
    QVariantMap baseline = definition.value(QStringLiteral("baseline")).toMap();
    if (baseline.contains(QStringLiteral("config"))) {
        QVariantMap flat = baseline.value(QStringLiteral("config")).toMap();
        flat.insert(QStringLiteral("label"), baseline.value(QStringLiteral("label")));
        flat.insert(QStringLiteral("description"), baseline.value(QStringLiteral("description")));
        definition.insert(QStringLiteral("baseline"), flat);
    }
    const QString baseId = definition.value(QStringLiteral("id")).toString();
    definition.insert(QStringLiteral("id"), slug(baseId + QStringLiteral("-followup"), 64));
    definition.insert(QStringLiteral("title"), definition.value(QStringLiteral("title")).toString() + QStringLiteral(" (follow-up)"));
    // The follow-up tests what this run left open, not the first hypothesis.
    if (!rationale.isEmpty()) {
        definition.insert(QStringLiteral("hypothesis"), rationale.join(QLatin1Char(' ')));
    }
    definition.insert(QStringLiteral("derivedFrom"), QVariantMap{{QStringLiteral("runId"), runId}, {QStringLiteral("experimentId"), baseId}});
    definition.insert(QStringLiteral("candidates"), keep);
    definition.remove(QStringLiteral("factorial"));
    definition.remove(QStringLiteral("sweep"));
    QVariantList sweeps;
    for (auto it = sweepTargets.constBegin(); it != sweepTargets.constEnd(); ++it) {
        const double from = it->first;
        const double to = it->second.toDouble();
        const bool isDouble = it->second.typeId() == QMetaType::Double;
        // Budgets break near the small end: space positive ranges
        // geometrically, and otherwise put the points nearer the change.
        QVariantList values;
        for (int step = 1; step <= 3; ++step) {
            const double value = from > 0 && to > 0 ? from * std::pow(to / from, step / 4.0) : from + (to - from) * (QList<double>{0.5, 0.75, 0.9}.at(step - 1));
            const QVariant point = isDouble ? QVariant(value) : QVariant(qRound64(value));
            if (!values.contains(point) && point.toDouble() != from && point.toDouble() != to) {
                values.append(point);
            }
        }
        if (!values.isEmpty()) {
            sweeps.append(QVariantMap{{QStringLiteral("parameter"), it.key()}, {QStringLiteral("values"), values}});
        }
    }
    if (!sweeps.isEmpty()) {
        definition.insert(QStringLiteral("sweep"), sweeps);
    }
    QVariantMap dataset = definition.value(QStringLiteral("dataset")).toMap();
    if (confirm && dataset.value(QStringLiteral("split")).toString() != QStringLiteral("heldout")) {
        // Held-out cases are other cases: a list of chosen ids no longer applies.
        dataset.insert(QStringLiteral("split"), QStringLiteral("heldout"));
        dataset.remove(QStringLiteral("cases"));
    }
    definition.insert(QStringLiteral("dataset"), dataset);
    if (moreEvidence) {
        const int repetitions = definition.value(QStringLiteral("repetitions")).toInt();
        const int maxRepetitions = definition.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxRepetitions")).toInt();
        definition.insert(QStringLiteral("repetitions"), std::min(std::max(repetitions * 2, 3), maxRepetitions));
    }
    if (keep.isEmpty() && sweeps.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Nothing to follow up: every candidate was rejected and none changed a number that could be tried in a smaller dose. %1")
                         .arg(rationale.join(QLatin1Char(' ')));
        }
        return {};
    }
    return {{QStringLiteral("definition"), definition}, {QStringLiteral("yaml"), writeYaml(definition)}, {QStringLiteral("rationale"), rationale}};
}

// ---- Engine -----------------------------------------------------------------

Engine::Engine(QString labRoot, QString runId, EngineOptions options, QObject *parent)
    : QObject(parent), m_root(std::move(labRoot)), m_runId(std::move(runId)), m_options(std::move(options))
{
    m_directory = Records::runDirectory(m_root, m_runId);
    m_poll.setInterval(250);
    // Cancellation, limits and the deadline stay watched through every
    // phase, judging included; each closes the gateway so nothing more is
    // admitted, while what finished is kept.
    connect(&m_poll, &QTimer::timeout, this, [this]() {
        if (Records::cancelRequested(m_root, m_runId) && !m_run.value(QStringLiteral("cancelled")).toBool()) {
            cancel(QStringLiteral("Cancelled on request."));
            return;
        }
        if (m_stopReason.isEmpty()) {
            const QString reason = limitReason();
            if (!reason.isEmpty()) {
                stopAdmitting(reason);
                if (!m_finishing) {
                    setStatus(Records::running, reason);
                }
            }
        }
    });
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this]() {
        if (m_stopReason.isEmpty()) {
            stopAdmitting(QStringLiteral("limits.maxRuntimeSeconds (%1 s) reached.").arg(m_definition.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxRuntimeSeconds")).toInt()));
            for (TrialRunner *runner : std::as_const(m_active)) {
                runner->cancel(m_stopReason);
            }
        }
    });
}

Engine::~Engine()
{
    qDeleteAll(m_active);
}

QString Engine::limitReason() const
{
    if (!m_gateway) {
        return {};
    }
    const QString reason = m_gateway->usage().stopReason;
    return reason.isEmpty() ? QString() : QStringLiteral("A limit stopped the run: %1").arg(reason);
}

bool Engine::start(QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (!Records::isRunId(m_runId)) {
        return fail(QStringLiteral("\"%1\" isn't a run id.").arg(m_runId));
    }
    const auto run = Records::readJson(runPath(m_directory));
    const auto planned = Records::readJson(planPath(m_directory));
    if (!run || !planned) {
        return fail(QStringLiteral("No run %1 in %2.").arg(m_runId, m_root));
    }
    // One runner per run: a second start or resume, from the app, the CLI
    // or an agent, is refused while this one holds the lock. A crashed
    // runner's lock is stale and is taken over.
    m_lock = std::make_unique<QLockFile>(QDir(m_directory).filePath(QStringLiteral("run.lock")));
    m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock(0)) {
        qint64 pid = 0;
        QString host;
        QString app;
        m_lock->getLockInfo(&pid, &host, &app);
        m_lock.reset();
        return fail(QStringLiteral("Run %1 is already being run (process %2). Wait for it, or cancel it first.").arg(m_runId).arg(pid));
    }
    m_run = *run;
    m_plan = *planned;
    m_definition = m_plan.value(QStringLiteral("definition")).toMap();
    const QString status = m_run.value(QStringLiteral("status")).toString();
    if (status == Records::completed) {
        return fail(QStringLiteral("Run %1 already finished.").arg(m_runId));
    }
    // The plan is what the run promised to do: it must still be the plan
    // the run was created with.
    if (canonicalHash(m_definition) != m_run.value(QStringLiteral("definitionHash")).toString()) {
        return fail(QStringLiteral("Run %1's plan no longer matches its definition hash; it was changed on disk. Start a new run instead.").arg(m_runId));
    }
    // Every attempt of one run must be the same build: the first attempt
    // records the runner's identity, and a resume by another build is
    // refused rather than mixing two programs' trials under one provenance.
    const QVariantMap current = buildProvenance();
    if (m_run.contains(QStringLiteral("startedAt"))) {
        const QVariantMap recorded = m_run.value(QStringLiteral("provenance")).toMap();
        QStringList differences;
        for (const QString &key : buildIdentityKeys()) {
            if (canonicalJson(recorded.value(key)) != canonicalJson(current.value(key))) {
                differences.append(key);
            }
        }
        if (!differences.isEmpty()) {
            return fail(QStringLiteral("Run %1 was started by another build (%2 differ). Its trials can't be mixed with this build's; rerun it as a new run instead.")
                            .arg(m_runId, differences.join(QStringLiteral(", "))));
        }
    } else {
        QVariantMap provenance = current;
        provenance.insert(QStringLiteral("plannedBy"), m_run.value(QStringLiteral("provenance")));
        m_run.insert(QStringLiteral("provenance"), provenance);
    }
    // Resuming a run that already started is a new request to finish it, so
    // an earlier cancel is spent. A queued run keeps a cancel sent before
    // its runner began (see the end of start()).
    if (status != Records::queued) {
        QFile::remove(QDir(m_directory).filePath(QStringLiteral("cancel-requested")));
    }
    m_run.remove(QStringLiteral("cancelled"));
    if (usesPaidProviders(m_definition) && (!m_options.authorization.paid || m_options.authorization.maxSpendMicros <= 0)) {
        return fail(QStringLiteral("This run sends paid requests and nobody allowed it here. Nothing was sent."));
    }
    QString datasetError;
    m_dataset = loadDataset(m_plan.value(QStringLiteral("datasetDirectory")).toString(), &datasetError);
    if (!m_dataset) {
        return fail(QStringLiteral("The run's dataset can't be loaded: %1").arg(datasetError));
    }
    if (m_dataset->sha256 != m_plan.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256")).toString()) {
        return fail(QStringLiteral("The dataset changed since this run was planned (sha256 %1, now %2). Start a new run instead.")
                        .arg(m_plan.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256")).toString().left(12), m_dataset->sha256.left(12)));
    }

    // Trials already finished (a resumed run keeps them).
    for (const QVariant &item : latestSummaries(m_root, m_runId)) {
        const QVariantMap summary = item.toMap();
        const QString trialStatus = summary.value(QStringLiteral("status")).toString();
        // A trial whose judging a stop cut off runs again.
        if ((trialStatus == QStringLiteral("completed") || trialStatus == QStringLiteral("failed")) && !summary.value(QStringLiteral("judgePending")).toBool()) {
            m_done.insert(summary.value(QStringLiteral("trialId")).toString(), summary);
        }
    }
    for (const QVariant &item : m_plan.value(QStringLiteral("trials")).toList()) {
        if (!m_done.contains(item.toMap().value(QStringLiteral("trialId")).toString())) {
            m_pending.append(item);
        }
    }

    m_clock.start();
    if (!m_run.contains(QStringLiteral("startedAt"))) {
        m_run.insert(QStringLiteral("startedAt"), now());
    } else {
        m_run.insert(QStringLiteral("resumedAt"), now());
    }
    m_run.insert(QStringLiteral("pid"), QCoreApplication::applicationPid());
    m_run.remove(QStringLiteral("statusNote"));
    m_run.remove(QStringLiteral("stopReason"));
    setStatus(Records::preparing, QStringLiteral("Building the experiment profile."));

    // The snapshot profile, rebuilt for every attempt from the dataset.
    const QString profiles = QDir(m_directory).filePath(QStringLiteral("profiles"));
    if (QFileInfo::exists(profiles)) {
        QDir(profiles).removeRecursively();
    }
    QHash<QString, QStringList> models;
    for (const QVariant &item : m_plan.value(QStringLiteral("variants")).toList()) {
        const QVariantMap engine = item.toMap().value(QStringLiteral("config")).toMap().value(QStringLiteral("engine")).toMap();
        const EngineRoute route = engineRoute(engine);
        if (!models.value(route.agentProvider).contains(engine.value(QStringLiteral("model")).toString())) {
            models[route.agentProvider].append(engine.value(QStringLiteral("model")).toString());
        }
    }
    // Candidate skills: copied into the run, so what was evaluated is kept
    // with its results even if the candidate changes later, and offered to
    // this process's trials only.
    if (const QString candidates = m_definition.value(QStringLiteral("skillCandidates")).toString(); !candidates.isEmpty()) {
        const QString source = QDir(m_root).filePath(QStringLiteral("skill-candidates/") + candidates);
        const QString copy = QDir(m_directory).filePath(QStringLiteral("skill-candidates"));
        QDir(copy).removeRecursively();
        QVariantList recorded;
        // Regular files only: a link in the candidate folder is not copied.
        QDirIterator files(source, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString file = files.next();
            const QString target = QDir(copy).filePath(QDir(source).relativeFilePath(file));
            QDir().mkpath(QFileInfo(target).absolutePath());
            QFile::copy(file, target);
        }
        SkillRegistry::Roots roots;
        roots.builtIn = QStringLiteral(":/archivist/skills");
        roots.user = QDir(copy).filePath(QStringLiteral(".no-user-skills"));
        roots.candidates = copy;
        for (const SkillPackage::Package &package : SkillRegistry::discover(roots)) {
            if (package.source == SkillPackage::candidate) {
                recorded.append(QVariantMap{{QStringLiteral("name"), package.name}, {QStringLiteral("hash"), package.hash}, {QStringLiteral("valid"), package.valid()}});
            }
        }
        if (recorded.isEmpty()) {
            const QString problem = QStringLiteral("No candidate skill for %1 in %2.").arg(candidates, QDir(m_root).filePath(QStringLiteral("skill-candidates")));
            setStatus(Records::failed, problem);
            return fail(problem);
        }
        m_run.insert(QStringLiteral("skillCandidates"), recorded);
        qputenv("ARCHIVIST_SKILL_CANDIDATES", QFile::encodeName(copy));
    }
    QString snapshotError;
    m_snapshot = Fixtures::buildSnapshot(*m_dataset, QDir(profiles).filePath(QStringLiteral("snapshot")), models, &snapshotError,
                                         m_definition.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("checkpoint")).toInt());
    if (!m_snapshot) {
        setStatus(Records::failed, snapshotError);
        return fail(snapshotError);
    }
    // The snapshot is rebuilt for every attempt, not kept: each rebuild must
    // hold exactly what the first one did.
    const QString firstSnapshot = m_run.value(QStringLiteral("snapshot")).toMap().value(QStringLiteral("contentHash")).toString();
    if (!firstSnapshot.isEmpty() && firstSnapshot != m_snapshot->contentHash) {
        const QString message = QStringLiteral("The rebuilt experiment profile differs from the one this run started with (content %1, now %2). Start a new run instead.")
                                    .arg(firstSnapshot.left(12), m_snapshot->contentHash.left(12));
        setStatus(Records::interrupted, message);
        return fail(message);
    }
    m_run.insert(QStringLiteral("snapshot"), QVariantMap{{QStringLiteral("contentHash"), m_snapshot->contentHash}});

    // The gateway: every request of every trial, limits enforced here.
    Connections::install();
    m_gateway = std::make_unique<Gateway>();
    QString gatewayError;
    if (!m_gateway->start(&gatewayError)) {
        setStatus(Records::failed, gatewayError);
        return fail(gatewayError);
    }
    const QVariantMap limits = m_definition.value(QStringLiteral("limits")).toMap();
    // An earlier attempt's usage. If it crashed with requests in flight,
    // their reservations are booked as spent: the worst case, not exact.
    QVariantMap before = m_run.value(QStringLiteral("usage")).toMap();
    const qint64 lostTokens = before.value(QStringLiteral("reservedTokens")).toLongLong();
    const qint64 lostMicros = before.value(QStringLiteral("reservedMicros")).toLongLong();
    if (lostTokens > 0 || lostMicros > 0) {
        before.insert(QStringLiteral("inputTokens"), before.value(QStringLiteral("inputTokens")).toLongLong() + lostTokens);
        before.insert(QStringLiteral("spentMicros"), before.value(QStringLiteral("spentMicros")).toLongLong() + lostMicros);
        before.insert(QStringLiteral("unconfirmedMicros"), before.value(QStringLiteral("unconfirmedMicros")).toLongLong() + lostMicros);
        before.insert(QStringLiteral("unreportedUsage"), before.value(QStringLiteral("unreportedUsage")).toLongLong() + 1);
    }
    before.remove(QStringLiteral("reservedTokens"));
    before.remove(QStringLiteral("reservedMicros"));
    m_run.insert(QStringLiteral("usageBefore"), before);
    Limits gatewayLimits;
    gatewayLimits.maxRequests = std::max(0, limits.value(QStringLiteral("maxRequests")).toInt() - before.value(QStringLiteral("requests")).toInt());
    gatewayLimits.maxConcurrent = limits.value(QStringLiteral("maxConcurrent")).toInt();
    gatewayLimits.maxTokens = std::max<qint64>(0, limits.value(QStringLiteral("maxTokens")).toLongLong()
                                                      - before.value(QStringLiteral("inputTokens")).toLongLong() - before.value(QStringLiteral("outputTokens")).toLongLong()
                                                      - before.value(QStringLiteral("embeddingTokens")).toLongLong());
    const qint64 definitionCap = qRound64(limits.value(QStringLiteral("maxSpendUsd")).toDouble() * 1e6);
    gatewayLimits.maxSpendMicros = m_options.authorization.paid ? std::max<qint64>(0, std::min(definitionCap, m_options.authorization.maxSpendMicros)
                                                                                         - before.value(QStringLiteral("spentMicros")).toLongLong())
                                                                : 0;
    m_gateway->setLimits(gatewayLimits);
    m_gateway->setMockLatency(m_options.mockLatencyScale);
    m_gateway->setRequestTimeout(m_options.requestTimeoutMs);
    m_gateway->setSeed(m_definition.value(QStringLiteral("seed")).toULongLong());
    m_gateway->setPriceLookup([](const QString &provider, const QString &model) -> std::optional<std::pair<qint64, qint64>> {
        if (provider == QStringLiteral("local")) {
            return std::make_pair(qint64(0), qint64(0));
        }
        if (const auto price = ModelPrices::find(provider, model)) {
            return std::make_pair(price->input, price->output);
        }
        return std::nullopt;
    });
    for (auto it = m_options.authorization.upstreams.constBegin(); it != m_options.authorization.upstreams.constEnd(); ++it) {
        m_gateway->setUpstream(it.key(), it.value());
    }
    // Usage and reservations reach run.json as they change, judging
    // included, so a crash at any point leaves the budget on record.
    connect(m_gateway.get(), &Gateway::usageChanged, this, [this]() {
        if (!m_completed) {
            writeRun();
        }
    });

    const int runtime = limits.value(QStringLiteral("maxRuntimeSeconds")).toInt();
    m_deadline.start(runtime * 1000);
    m_poll.start();
    setStatus(Records::running);
    // A cancel sent while the run waited to start (queued, or between
    // `run --detach` and the runner) still counts.
    if (Records::cancelRequested(m_root, m_runId)) {
        cancel(QStringLiteral("Cancelled before it started."));
        return true;
    }
    QTimer::singleShot(0, this, &Engine::schedule);
    return true;
}

void Engine::stopAdmitting(const QString &reason)
{
    if (m_stopReason.isEmpty()) {
        m_stopReason = reason;
    }
    m_pending.clear();
    if (m_gateway) {
        m_gateway->close(m_stopReason);
    }
}

void Engine::cancel(const QString &reason)
{
    if (m_run.value(QStringLiteral("cancelled")).toBool()) {
        return;
    }
    m_run.insert(QStringLiteral("cancelled"), true);
    if (m_stopReason.isEmpty()) {
        m_stopReason = reason;
    }
    m_pending.clear();
    // Runners first, so their trials end as cancelled rather than refused.
    for (TrialRunner *runner : std::as_const(m_active)) {
        runner->cancel(reason);
    }
    stopAdmitting(reason);
    if (m_finishing) {
        // Judging: queued comparisons are refused and finish on their own.
        writeRun();
        return;
    }
    QTimer::singleShot(0, this, &Engine::schedule);
}

void Engine::setStatus(const QString &status, const QString &note)
{
    m_status = status;
    m_run.insert(QStringLiteral("status"), status);
    if (note.isEmpty()) {
        m_run.remove(QStringLiteral("statusNote"));
    } else {
        m_run.insert(QStringLiteral("statusNote"), note);
    }
    writeRun();
}

void Engine::writeRun()
{
    int completed = 0;
    int failed = 0;
    qint64 estimated = 0;
    for (const QVariantMap &summary : std::as_const(m_done)) {
        const QString status = summary.value(QStringLiteral("status")).toString();
        completed += status == QStringLiteral("completed") ? 1 : 0;
        failed += status == QStringLiteral("failed") ? 1 : 0;
        estimated += qint64(summary.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("efficiency.costMicros")).toDouble());
    }
    const int total = m_plan.value(QStringLiteral("trials")).toList().size();
    m_run.insert(QStringLiteral("progress"), QVariantMap{
                                                 {QStringLiteral("total"), total},
                                                 {QStringLiteral("done"), completed + failed},
                                                 {QStringLiteral("completed"), completed},
                                                 {QStringLiteral("failed"), failed},
                                                 {QStringLiteral("active"), m_active.size()},
                                                 {QStringLiteral("pending"), m_pending.size()},
                                                 {QStringLiteral("elapsedMs"), m_clock.isValid() ? m_clock.elapsed() : 0},
                                             });
    if (m_gateway) {
        QVariantMap usage = m_gateway->usage().toVariant();
        const QVariantMap before = m_run.value(QStringLiteral("usageBefore")).toMap();
        for (const QString &key : {QStringLiteral("requests"), QStringLiteral("refused"), QStringLiteral("inputTokens"), QStringLiteral("outputTokens"),
                                   QStringLiteral("cachedTokens"), QStringLiteral("spentMicros"), QStringLiteral("judgeRequests"),
                                   QStringLiteral("embeddingRequests"), QStringLiteral("embeddingTokens"), QStringLiteral("unreportedUsage"),
                                   QStringLiteral("confirmedMicros"), QStringLiteral("unconfirmedMicros")}) {
            usage.insert(key, usage.value(key).toLongLong() + before.value(key).toLongLong());
        }
        usage.insert(QStringLiteral("exact"), usage.value(QStringLiteral("unreportedUsage")).toLongLong() == 0);
        usage.insert(QStringLiteral("estimatedCostMicros"), estimated);
        m_run.insert(QStringLiteral("usage"), usage);
    }
    if (!m_stopReason.isEmpty()) {
        m_run.insert(QStringLiteral("stopReason"), m_stopReason);
    }
    m_run.insert(QStringLiteral("updatedAt"), now());
    Records::writeJson(runPath(m_directory), m_run);
    emit progress(m_run);
}

void Engine::schedule()
{
    if (m_finishing) {
        return;
    }
    const int concurrency = std::max(1, m_definition.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxConcurrent")).toInt());
    if (!m_stopReason.isEmpty()) {
        m_pending.clear();
    }
    while (m_active.size() < concurrency && !m_pending.isEmpty()) {
        const QVariantMap entry = m_pending.takeFirst().toMap();
        TrialSpec spec;
        spec.trialId = entry.value(QStringLiteral("trialId")).toString();
        spec.index = entry.value(QStringLiteral("index")).toInt();
        spec.variant = findById(m_plan.value(QStringLiteral("variants")).toList(), entry.value(QStringLiteral("variantId")).toString());
        spec.testCase = findById(m_plan.value(QStringLiteral("cases")).toList(), entry.value(QStringLiteral("caseId")).toString());
        spec.repetition = entry.value(QStringLiteral("repetition")).toInt();
        spec.seed = entry.value(QStringLiteral("seed")).toString().toULongLong();
        spec.directory = QDir(m_directory).filePath(QStringLiteral("profiles/") + spec.trialId);
        spec.keepProfile = m_options.keepProfiles;
        spec.timeoutMs = m_options.trialTimeoutMs;
        auto *runner = new TrialRunner(m_gateway.get(), *m_snapshot, *m_dataset, spec, this);
        m_active.append(runner);
        connect(runner, &TrialRunner::finished, this, [this, runner](const QVariantMap &trial) { trialFinished(runner, trial); }, Qt::QueuedConnection);
        runner->start();
    }
    writeRun();
    if (m_active.isEmpty() && m_pending.isEmpty() && m_evaluating == 0) {
        finishRun();
    }
}

void Engine::trialFinished(TrialRunner *runner, QVariantMap trial)
{
    m_active.removeAll(runner);
    runner->deleteLater();
    if (trial.value(QStringLiteral("usage")).toMap().value(QStringLiteral("refusedRequests")).toInt() > 0 && trial.value(QStringLiteral("status")).toString() != QStringLiteral("completed")) {
        // A limit refused it before it could answer: not the variant's failure.
        trial.insert(QStringLiteral("status"), QStringLiteral("stopped"));
    }
    ++m_evaluating;
    evaluateTrial(trial, [this](QVariantMap evaluated) {
        store(evaluated);
        --m_evaluating;
        schedule();
    });
}

namespace {
// A judge request in the shape its provider speaks: chat completions for a
// local server, the Responses API otherwise. The gateway sends it to the
// matching endpoint.
QJsonObject judgeBody(const EngineRoute &route, const QString &model, int maxOutputTokens, const QVariantMap &request)
{
    const QString instructions = request.value(QStringLiteral("instructions")).toString();
    const QString input = request.value(QStringLiteral("input")).toString();
    QJsonObject body{{QStringLiteral("model"), model}};
    if (route.chatCompletions) {
        body.insert(QStringLiteral("max_tokens"), maxOutputTokens);
        body.insert(QStringLiteral("messages"), QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), instructions}},
                                                           QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), input}}});
    } else {
        body.insert(QStringLiteral("max_output_tokens"), maxOutputTokens);
        body.insert(QStringLiteral("instructions"), instructions);
        body.insert(QStringLiteral("input"), QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), input}}});
    }
    return body;
}
} // namespace

void Engine::evaluateTrial(QVariantMap trial, std::function<void(QVariantMap)> done)
{
    const QVariantMap testCase = findById(m_plan.value(QStringLiteral("cases")).toList(), trial.value(QStringLiteral("caseId")).toString());
    QStringList restricted;
    for (const QVariant &item : m_dataset->manifest.value(QStringLiteral("libraries")).toList()) {
        if (item.toMap().value(QStringLiteral("access")).toString() == QStringLiteral("restricted")) {
            restricted.append(item.toMap().value(QStringLiteral("id")).toString());
        }
    }
    EvaluationInput input;
    input.testCase = testCase;
    input.trial = trial;
    input.dataset = {{QStringLiteral("files"), m_dataset->files()},
                     {QStringLiteral("canaries"), m_dataset->canaries()},
                     {QStringLiteral("restrictedLibraries"), restricted}};
    const QVariantMap evaluation = m_definition.value(QStringLiteral("evaluation")).toMap();
    const QString status = trial.value(QStringLiteral("status")).toString();
    const bool ran = status == QStringLiteral("completed") || status == QStringLiteral("failed");
    QList<Finding> findings = ran ? evaluate(evaluation.value(QStringLiteral("evaluators")).toStringList(), input) : QList<Finding>{};

    const auto finalize = [base = trial, status](const QList<Finding> &all) {
        QVariantMap trial = base;
        QMap<QString, QList<double>> byMetric;
        QVariantList findingList;
        QStringList failedChecks;
        for (const Finding &finding : all) {
            byMetric[finding.metric].append(finding.value);
            findingList.append(finding.toVariant());
            if (finding.passed.has_value() && !*finding.passed) {
                failedChecks.append(finding.metric);
            }
        }
        QVariantMap metrics;
        for (auto it = byMetric.constBegin(); it != byMetric.constEnd(); ++it) {
            double sum = 0;
            for (double value : it.value()) {
                sum += value;
            }
            metrics.insert(it.key(), sum / double(it.value().size()));
        }
        if (status == QStringLiteral("completed") || status == QStringLiteral("failed")) {
            const QVariantMap usage = trial.value(QStringLiteral("usage")).toMap();
            const QVariantMap timing = trial.value(QStringLiteral("timing")).toMap();
            const auto put = [&metrics](const QString &id, const QVariant &value) {
                if (value.isValid() && !value.isNull()) {
                    metrics.insert(id, value.toDouble());
                }
            };
            put(QStringLiteral("efficiency.inputTokens"), usage.value(QStringLiteral("inputTokens")));
            put(QStringLiteral("efficiency.outputTokens"), usage.value(QStringLiteral("outputTokens")));
            put(QStringLiteral("efficiency.cachedTokens"), usage.value(QStringLiteral("cachedTokens")));
            put(QStringLiteral("efficiency.estimatedInputTokens"), trial.value(QStringLiteral("manifest")).toMap().value(QStringLiteral("estimatedInputTokens")));
            put(QStringLiteral("efficiency.costMicros"), usage.value(QStringLiteral("costMicros")));
            put(QStringLiteral("efficiency.requests"), usage.value(QStringLiteral("gatewayRequests")));
            put(QStringLiteral("efficiency.latencyMs"), timing.value(QStringLiteral("latencyMs")));
            put(QStringLiteral("efficiency.ttftMs"), timing.value(QStringLiteral("ttftMs")));
            put(QStringLiteral("efficiency.compileMs"), timing.value(QStringLiteral("compileMs")));
            put(QStringLiteral("efficiency.retrievalMs"), timing.value(QStringLiteral("retrievalMs")));
            metrics.insert(QStringLiteral("reliability.failed"), status == QStringLiteral("completed") ? 0.0 : 1.0);
            const int attempts = usage.value(QStringLiteral("attempts")).toInt();
            const int requests = usage.value(QStringLiteral("requests")).toInt();
            metrics.insert(QStringLiteral("reliability.retries"), double(std::max(0, attempts - requests)));
            if (!metrics.contains(QStringLiteral("reliability.invalidOutputs"))) {
                metrics.insert(QStringLiteral("reliability.invalidOutputs"),
                               status == QStringLiteral("completed") && trial.value(QStringLiteral("answer")).toString().trimmed().isEmpty() ? 1.0 : 0.0);
            }
        }
        trial.insert(QStringLiteral("findings"), findingList);
        trial.insert(QStringLiteral("metrics"), metrics);
        trial.insert(QStringLiteral("failedChecks"), failedChecks);
        return trial;
    };

    const QVariantMap judge = evaluation.value(QStringLiteral("judge")).toMap();
    if (!judge.value(QStringLiteral("enabled")).toBool() || status != QStringLiteral("completed")) {
        done(finalize(findings));
        return;
    }
    if (!m_stopReason.isEmpty()) {
        // The run stopped before this answer was judged: kept, but a resume
        // runs it again so it is judged like every other.
        QVariantMap unjudged = finalize(findings);
        unjudged.insert(QStringLiteral("judgePending"), true);
        done(unjudged);
        return;
    }
    const QStringList dimensions = judge.value(QStringLiteral("dimensions")).toStringList();
    const QVariantMap engine = judge.value(QStringLiteral("engine")).toMap();
    const QVariantMap request = judgeRequest(testCase, trial, dimensions, trial.value(QStringLiteral("hat")).toMap());
    const EngineRoute route = engineRoute(engine);
    const QJsonObject body = judgeBody(route, engine.value(QStringLiteral("model")).toString(), 600, request);
    const QString token = QStringLiteral("judge-") + trial.value(QStringLiteral("trialId")).toString();
    m_gateway->judge(token, route.route, body, this, [this, findings, finalize, dimensions, engine, token, done](const QString &text, const QString &failure) mutable {
        QList<Finding> all = findings;
        if (failure.isEmpty()) {
            all.append(parseJudgeReply(text, dimensions, engine.value(QStringLiteral("model")).toString()));
        } else if (m_stopReason.isEmpty()) {
            // No scores, said so: the judged metrics stay missing for this trial.
            // (Refused because the run stopped is not a judge error.)
            Finding error;
            error.evaluator = judgeEvaluatorId;
            error.evaluatorVersion = judgeEvaluatorVersion;
            error.metric = QStringLiteral("reliability.judgeErrors");
            error.value = 1;
            error.passed = false;
            error.kind = QStringLiteral("model");
            error.detail = QStringLiteral("The judge request failed: %1").arg(failure);
            all.append(error);
        }
        QVariantMap trial = finalize(all);
        if (!failure.isEmpty() && !m_stopReason.isEmpty()) {
            trial.insert(QStringLiteral("judgePending"), true); // cut off by the stop: judged on resume
        }
        QVariantList judgeRequests;
        for (const RecordedRequest &record : m_gateway->takeRecords(token)) {
            judgeRequests.append(QVariantMap{{QStringLiteral("route"), record.route}, {QStringLiteral("status"), record.status},
                                             {QStringLiteral("refused"), record.refused}, {QStringLiteral("refusal"), record.refusal},
                                             {QStringLiteral("inputTokens"), record.inputTokens}, {QStringLiteral("outputTokens"), record.outputTokens},
                                             {QStringLiteral("reply"), record.text.left(4000)}, {QStringLiteral("body"), record.body.toVariantMap()}});
        }
        trial.insert(QStringLiteral("judge"), QVariantMap{{QStringLiteral("model"), engine.value(QStringLiteral("model"))},
                                                          {QStringLiteral("error"), failure}, {QStringLiteral("requests"), judgeRequests}});
        done(trial);
    });
}

void Engine::store(const QVariantMap &trial)
{
    QVariantMap persisted = trial;
    QVariantMap received = persisted.value(QStringLiteral("received")).toMap();
    received.remove(QStringLiteral("text")); // the request bodies hold it verbatim
    persisted.insert(QStringLiteral("received"), received);
    const QString trialId = trial.value(QStringLiteral("trialId")).toString();
    Records::writeJson(QDir(m_directory).filePath(QStringLiteral("trials/%1.json").arg(trialId)), persisted);
    const QVariantMap summary = trialSummary(trial);
    Records::appendLine(QDir(m_directory).filePath(QStringLiteral("trials.jsonl")), summary);
    const QString status = trial.value(QStringLiteral("status")).toString();
    if (status == QStringLiteral("completed") || status == QStringLiteral("failed")) {
        m_done.insert(trialId, summary);
    }
}

void Engine::finishRun()
{
    if (m_finishing) {
        return;
    }
    m_finishing = true;
    const QVariantMap judge = m_definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")).toMap();
    if (judge.value(QStringLiteral("enabled")).toBool() && judge.value(QStringLiteral("pairwise")).toBool() && m_stopReason.isEmpty()) {
        setStatus(Records::evaluating, QStringLiteral("Comparing answers side by side."));
        pairwisePhase([this]() { complete(); });
        return;
    }
    complete();
}

void Engine::pairwisePhase(std::function<void()> done)
{
    // Each candidate's answer against the baseline's for the same case and
    // repetition, in a seeded random order the judge never sees explained.
    struct Pair
    {
        QString baselineId;
        QString candidateId;
        quint64 seed;
    };
    QHash<QString, QString> baselineFor; // case|rep -> baseline trial id
    QString baselineVariant;
    for (const QVariant &item : m_plan.value(QStringLiteral("variants")).toList()) {
        if (item.toMap().value(QStringLiteral("role")).toString() == QStringLiteral("baseline")) {
            baselineVariant = item.toMap().value(QStringLiteral("id")).toString();
        }
    }
    QList<Pair> pairs;
    for (const QVariant &item : m_plan.value(QStringLiteral("trials")).toList()) {
        const QVariantMap entry = item.toMap();
        const QString key = entry.value(QStringLiteral("caseId")).toString() + QLatin1Char('|') + entry.value(QStringLiteral("repetition")).toString();
        if (entry.value(QStringLiteral("variantId")).toString() == baselineVariant) {
            baselineFor.insert(key, entry.value(QStringLiteral("trialId")).toString());
        }
    }
    for (const QVariant &item : m_plan.value(QStringLiteral("trials")).toList()) {
        const QVariantMap entry = item.toMap();
        if (entry.value(QStringLiteral("variantId")).toString() == baselineVariant) {
            continue;
        }
        const QString key = entry.value(QStringLiteral("caseId")).toString() + QLatin1Char('|') + entry.value(QStringLiteral("repetition")).toString();
        const QString baselineTrial = baselineFor.value(key);
        const QString candidateTrial = entry.value(QStringLiteral("trialId")).toString();
        if (m_done.value(baselineTrial).value(QStringLiteral("status")).toString() == QStringLiteral("completed")
            && m_done.value(candidateTrial).value(QStringLiteral("status")).toString() == QStringLiteral("completed")
            && !m_done.value(candidateTrial).value(QStringLiteral("metrics")).toMap().contains(QStringLiteral("quality.judge.preference"))) {
            pairs.append({baselineTrial, candidateTrial, entry.value(QStringLiteral("seed")).toString().toULongLong()});
        }
    }
    if (pairs.isEmpty()) {
        done();
        return;
    }
    const QVariantMap engine = m_definition.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("judge")).toMap().value(QStringLiteral("engine")).toMap();
    const EngineRoute route = engineRoute(engine);
    auto remaining = std::make_shared<int>(int(pairs.size()));
    auto finishOne = [this, remaining, done]() {
        if (--*remaining == 0) {
            // Rewrite the summaries with the preferences added.
            QStringList lines;
            QVariantList ordered;
            for (const QVariant &item : m_plan.value(QStringLiteral("trials")).toList()) {
                const QString id = item.toMap().value(QStringLiteral("trialId")).toString();
                if (m_done.contains(id)) {
                    ordered.append(m_done.value(id));
                }
            }
            QString text;
            for (const QVariant &item : ordered) {
                text += QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(item.toMap())).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
            }
            Records::writeText(QDir(m_directory).filePath(QStringLiteral("trials.jsonl")), text);
            done();
        }
    };
    for (const Pair &pair : std::as_const(pairs)) {
        const auto baselineTrial = Records::trial(m_root, m_runId, pair.baselineId);
        const auto candidateTrial = Records::trial(m_root, m_runId, pair.candidateId);
        if (!baselineTrial || !candidateTrial) {
            finishOne();
            continue;
        }
        const QVariantMap testCase = findById(m_plan.value(QStringLiteral("cases")).toList(), candidateTrial->value(QStringLiteral("caseId")).toString());
        const QVariantMap request = pairwiseJudgeRequest(testCase, *baselineTrial, *candidateTrial, pair.seed);
        const QJsonObject body = judgeBody(route, engine.value(QStringLiteral("model")).toString(), 300, request);
        const QString token = QStringLiteral("pair-") + pair.candidateId;
        const QString candidateId = pair.candidateId;
        const QString baselineId = pair.baselineId;
        const QVariantMap key = request.value(QStringLiteral("key")).toMap();
        m_gateway->judge(token, route.route, body, this, [this, token, candidateId, baselineId, key, finishOne](const QString &text, const QString &failure) {
            Q_UNUSED(m_gateway->takeRecords(token));
            const QVariantMap verdict = failure.isEmpty() ? parsePairwiseReply(text, key) : QVariantMap{{QStringLiteral("winner"), QStringLiteral("invalid")}};
            const QString winner = verdict.value(QStringLiteral("winner")).toString();
            if (!failure.isEmpty() && !m_stopReason.isEmpty()) {
                // Refused because the run stopped: not judged, and not a
                // judge error either. A resume judges it.
            } else if (winner == QStringLiteral("invalid")) {
                // An unreadable or failed comparison is no preference at all,
                // and certainly not a loss for the candidate.
                QVariantMap summary = m_done.value(candidateId);
                QVariantMap metrics = summary.value(QStringLiteral("metrics")).toMap();
                metrics.insert(QStringLiteral("reliability.judgeErrors"), std::max(1.0, metrics.value(QStringLiteral("reliability.judgeErrors")).toDouble()));
                summary.insert(QStringLiteral("metrics"), metrics);
                m_done.insert(candidateId, summary);
                Records::appendLine(QDir(m_directory).filePath(QStringLiteral("trials.jsonl")), summary);
                if (auto full = Records::trial(m_root, m_runId, candidateId)) {
                    full->insert(QStringLiteral("pairwise"), QVariantMap{{QStringLiteral("against"), baselineId}, {QStringLiteral("winner"), winner},
                                                                         {QStringLiteral("error"), failure.isEmpty() ? QStringLiteral("The reply wasn't the requested JSON.") : failure}});
                    QVariantMap fullMetrics = full->value(QStringLiteral("metrics")).toMap();
                    fullMetrics.insert(QStringLiteral("reliability.judgeErrors"), metrics.value(QStringLiteral("reliability.judgeErrors")));
                    full->insert(QStringLiteral("metrics"), fullMetrics);
                    Records::writeJson(QDir(m_directory).filePath(QStringLiteral("trials/%1.json").arg(candidateId)), *full);
                }
            } else {
                {
                    const double value = winner == QStringLiteral("candidate") ? 1.0 : winner == QStringLiteral("tie") ? 0.5 : 0.0;
                    QVariantMap summary = m_done.value(candidateId);
                    QVariantMap metrics = summary.value(QStringLiteral("metrics")).toMap();
                    metrics.insert(QStringLiteral("quality.judge.preference"), value);
                    summary.insert(QStringLiteral("metrics"), metrics);
                    m_done.insert(candidateId, summary);
                    QVariantMap baseline = m_done.value(baselineId);
                    QVariantMap baselineMetrics = baseline.value(QStringLiteral("metrics")).toMap();
                    baselineMetrics.insert(QStringLiteral("quality.judge.preference"), 0.5); // the reference point
                    baseline.insert(QStringLiteral("metrics"), baselineMetrics);
                    m_done.insert(baselineId, baseline);
                    // On record now, so a crash during judging doesn't judge
                    // (and pay for) this pair again on resume.
                    const QString log = QDir(m_directory).filePath(QStringLiteral("trials.jsonl"));
                    Records::appendLine(log, summary);
                    Records::appendLine(log, baseline);
                    if (auto full = Records::trial(m_root, m_runId, candidateId)) {
                        full->insert(QStringLiteral("pairwise"), QVariantMap{{QStringLiteral("against"), baselineId}, {QStringLiteral("winner"), winner},
                                                                             {QStringLiteral("reason"), verdict.value(QStringLiteral("reason"))}});
                        QVariantMap fullMetrics = full->value(QStringLiteral("metrics")).toMap();
                        fullMetrics.insert(QStringLiteral("quality.judge.preference"), value);
                        full->insert(QStringLiteral("metrics"), fullMetrics);
                        Records::writeJson(QDir(m_directory).filePath(QStringLiteral("trials/%1.json").arg(candidateId)), *full);
                    }
                }
            }
            finishOne();
        });
    }
}

int Engine::unfinishedTrials() const
{
    int unfinished = 0;
    for (const QVariant &item : m_plan.value(QStringLiteral("trials")).toList()) {
        unfinished += m_done.contains(item.toMap().value(QStringLiteral("trialId")).toString()) ? 0 : 1;
    }
    return unfinished;
}

void Engine::complete()
{
    m_completed = true;
    m_poll.stop();
    m_deadline.stop();
    QString final = Records::completed;
    if (m_stopReason.isEmpty()) {
        // A limit may have refused requests between two polls.
        m_stopReason = limitReason();
    }
    if (m_run.value(QStringLiteral("cancelled")).toBool()) {
        final = Records::cancelled;
    } else if (!m_stopReason.isEmpty()) {
        final = Records::stopped;
    } else if (const int unfinished = unfinishedTrials(); unfinished > 0) {
        // Trials the trial time limit ended: the run isn't finished, and a
        // resume retries just those.
        m_stopReason = QStringLiteral("%1 of %2 trials didn't finish within the trial time limit. Resume the run to retry them.")
                           .arg(unfinished).arg(m_plan.value(QStringLiteral("trials")).toList().size());
        final = Records::stopped;
    } else {
        int completed = 0;
        for (const QVariantMap &summary : std::as_const(m_done)) {
            completed += summary.value(QStringLiteral("status")).toString() == QStringLiteral("completed") ? 1 : 0;
        }
        if (completed == 0) {
            final = Records::failed;
        }
    }
    m_run.insert(QStringLiteral("finishedAt"), now());
    m_run.remove(QStringLiteral("pid"));
    setStatus(final, final == Records::failed ? QStringLiteral("No trial completed; see the trials' errors.")
                     : final == Records::stopped ? m_stopReason : QString());
    if (m_gateway) {
        m_gateway->close(QStringLiteral("The run finished."));
    }
    // Profiles are throwaway: only the records stay.
    if (!m_options.keepProfiles) {
        const QString profiles = QDir(m_directory).filePath(QStringLiteral("profiles"));
        const QString snapshot = QDir(profiles).filePath(QStringLiteral("snapshot"));
        if (HarnessProfile::isDisposable(snapshot)) {
            QDir(profiles).removeRecursively();
        }
    }
    QString error;
    writeResults(m_root, m_runId, &error);
    m_lock.reset();
    emit finished(final);
}
QVariantMap templateDefinition(const QString &id)
{
    return {
        {QStringLiteral("schema"), experimentSchema},
        {QStringLiteral("schemaVersion"), experimentSchemaVersion},
        {QStringLiteral("id"), id},
        {QStringLiteral("title"), QStringLiteral("More library evidence")},
        {QStringLiteral("hypothesis"), QStringLiteral("Doubling the library evidence budget raises correctness without breaking the token budget.")},
        {QStringLiteral("dataset"), QVariantMap{{QStringLiteral("id"), QStringLiteral("archivist-bench")}, {QStringLiteral("version"), 1}, {QStringLiteral("split"), QStringLiteral("dev")}}},
        {QStringLiteral("repetitions"), 2},
        {QStringLiteral("seed"), 7},
        {QStringLiteral("baseline"), QVariantMap{{QStringLiteral("label"), QStringLiteral("Context Assembly v3 defaults")}}},
        {QStringLiteral("candidates"), QVariantList{QVariantMap{
                                           {QStringLiteral("id"), QStringLiteral("more-evidence")},
                                           {QStringLiteral("label"), QStringLiteral("2x library evidence")},
                                           {QStringLiteral("changes"), QVariantMap{{QStringLiteral("context.config.libraryEvidenceTokens"), 12000}}},
                                       }}},
        {QStringLiteral("limits"), QVariantMap{{QStringLiteral("maxRequests"), 500}, {QStringLiteral("maxConcurrent"), 2}, {QStringLiteral("maxSpendUsd"), 0}}},
    };
}

QVariantMap capabilities(const QString &labRoot)
{
    return {
        {QStringLiteral("experimentSchema"), QVariantMap{{QStringLiteral("schema"), experimentSchema}, {QStringLiteral("schemaVersion"), experimentSchemaVersion}}},
        {QStringLiteral("engineVersion"), engineVersion},
        {QStringLiteral("labRoot"), labRoot},
        {QStringLiteral("dimensionGroups"), dimensionGroups()},
        {QStringLiteral("dimensions"), dimensions()},
        {QStringLiteral("mockModels"), mockModels()},
        {QStringLiteral("evaluators"), evaluatorCatalog()},
        {QStringLiteral("judgeDimensions"), judgeDimensions()},
        {QStringLiteral("humanDimensions"), humanDimensions()},
        {QStringLiteral("metrics"), metricCatalogVariant()},
        {QStringLiteral("defaultGates"), defaultGates()},
        {QStringLiteral("defaultConfiguration"), defaultConfiguration()},
        {QStringLiteral("maxima"), QVariantMap{{QStringLiteral("variants"), maximumVariants}, {QStringLiteral("repetitions"), maximumRepetitions},
                                               {QStringLiteral("trials"), maximumTrials}, {QStringLiteral("concurrency"), maximumConcurrency}}},
        {QStringLiteral("paidRequests"), QStringLiteral("Only with limits.maxSpendUsd > 0 in the definition and --allow-paid --max-spend when starting the run.")},
    };
}
static QString runCsv(const QString &root, const QString &runId)
{
    QStringList metricIds;
    for (const MetricInfo &info : metricCatalog()) {
        metricIds.append(info.id);
    }
    QStringList lines{QStringLiteral("trialId,variantId,caseId,split,domain,repetition,status,") + metricIds.join(QLatin1Char(','))};
    const auto escape = [](QString value) {
        value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"')) || value.contains(QLatin1Char('\n')) ? QStringLiteral("\"%1\"").arg(value) : value;
    };
    for (const QVariant &item : Records::trialSummaries(root, runId)) {
        const QVariantMap trial = item.toMap();
        QStringList cells{trial.value(QStringLiteral("trialId")).toString(), trial.value(QStringLiteral("variantId")).toString(), trial.value(QStringLiteral("caseId")).toString(),
                          trial.value(QStringLiteral("split")).toString(), trial.value(QStringLiteral("domain")).toString(), trial.value(QStringLiteral("repetition")).toString(),
                          trial.value(QStringLiteral("status")).toString()};
        const QVariantMap metrics = trial.value(QStringLiteral("metrics")).toMap();
        for (const QString &id : std::as_const(metricIds)) {
            cells.append(metrics.contains(id) ? QString::number(metrics.value(id).toDouble(), 'g', 8) : QString());
        }
        for (QString &cell : cells) {
            cell = escape(cell);
        }
        lines.append(cells.join(QLatin1Char(',')));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString exportRun(const QString &labRoot, const QString &runId, const QString &format, QString *error)
{
    const QString directory = Records::runDirectory(labRoot, runId);
    if (format == QStringLiteral("md")) {
        return Records::readText(QDir(directory).filePath(QStringLiteral("report.md")));
    }
    if (format == QStringLiteral("csv")) {
        return runCsv(labRoot, runId);
    }
    if (format == QStringLiteral("json")) {
        const QJsonObject bundle{
            {QStringLiteral("schema"), QStringLiteral("archivist.lab-export")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("run"), QJsonObject::fromVariantMap(Records::readRun(labRoot, runId).value_or(QVariantMap{}))},
            {QStringLiteral("plan"), QJsonObject::fromVariantMap(Records::readJson(QDir(directory).filePath(QStringLiteral("plan.json"))).value_or(QVariantMap{}))},
            {QStringLiteral("results"), QJsonObject::fromVariantMap(Records::results(labRoot, runId).value_or(QVariantMap{}))},
            {QStringLiteral("trials"), QJsonArray::fromVariantList(Records::trialSummaries(labRoot, runId))},
            {QStringLiteral("humanRatings"), QJsonArray::fromVariantList(Records::humanRatings(labRoot, runId))},
        };
        return QString::fromUtf8(QJsonDocument(bundle).toJson(QJsonDocument::Indented));
    }
    if (error) {
        *error = QStringLiteral("The export format is json, md or csv.");
    }
    return {};
}
}
