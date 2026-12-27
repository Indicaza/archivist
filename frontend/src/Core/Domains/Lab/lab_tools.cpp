#include "lab_tools.h"

#include "lab_dataset.h"
#include "lab_engine.h"
#include "lab_records.h"
#include "lab_schema.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

using namespace AITools::Input;
using AITools::Context;
using AITools::ToolError;

namespace
{
constexpr int maximumDefinition = 60000;
constexpr int maximumListed = 12;

struct Installed
{
    LabTools::Launcher launcher;
    QString root;
};

Installed &installed()
{
    static Installed value;
    return value;
}

QString root()
{
    return installed().root.isEmpty() ? Lab::Records::defaultRoot() : installed().root;
}

// Who started a run, as its record says: one conversation's agent.
QString starter(const Context &context)
{
    return QStringLiteral("agent in chat %1").arg(context.chatId);
}

// Experiments one conversation's agents may start in all.
constexpr int maxRunsPerChat = 20;

// The most an agent may ask for. A person raises a limit, never an agent:
// these are the schema's own defaults.
const QList<QPair<QString, double>> &agentCeilings()
{
    static const QList<QPair<QString, double>> ceilings{
        {QStringLiteral("maxRequests"), 1000},
        {QStringLiteral("maxConcurrent"), 2},
        {QStringLiteral("maxTokens"), 5000000},
        {QStringLiteral("maxRuntimeSeconds"), 1800},
        {QStringLiteral("maxSpendUsd"), 0},
    };
    return ceilings;
}

QString definitionFrom(const QVariantMap &input)
{
    const QString experiment = input.value(QStringLiteral("experiment")).toString();
    if (experiment.isEmpty()) {
        return input.value(QStringLiteral("definition")).toString();
    }
    // Only a saved experiment, by the id lab_overview lists: never a path.
    for (const QVariant &item : Lab::Records::listExperiments(root())) {
        const QVariantMap entry = item.toMap();
        if (entry.value(QStringLiteral("id")).toString() == experiment) {
            return Lab::Records::readText(entry.value(QStringLiteral("path")).toString());
        }
    }
    throw ToolError(QStringLiteral("not_found"), QStringLiteral("No saved experiment \"%1\"; lab_overview lists them.").arg(experiment));
}

QVariantMap definitionInput(const QVariant &value)
{
    const QVariantMap map = strictObject(value, {QStringLiteral("definition"), QStringLiteral("experiment")});
    const QString definition = stringField(map, QStringLiteral("definition"), 0, maximumDefinition, false, QString());
    const QString experiment = stringField(map, QStringLiteral("experiment"), 0, 64, true, QString());
    if (definition.isEmpty() == experiment.isEmpty()) {
        invalid(QStringLiteral("definition"), QStringLiteral("Give exactly one of definition (YAML or JSON) or experiment (a saved id)."));
    }
    return {{QStringLiteral("definition"), definition}, {QStringLiteral("experiment"), experiment}};
}

QVariantMap runInput(const QVariant &value)
{
    const QVariantMap map = strictObject(value, {QStringLiteral("runId")});
    const QString runId = stringField(map, QStringLiteral("runId"), 1, 64, true);
    if (!Lab::Records::isRunId(runId)) {
        invalid(QStringLiteral("runId"), QStringLiteral("A run id looks like lab-YYYYMMDDTHHMMSS-xxxxxx."));
    }
    return {{QStringLiteral("runId"), runId}};
}

QVariantMap trialInput(const QVariant &value)
{
    const QVariantMap map = strictObject(value, {QStringLiteral("runId"), QStringLiteral("trialId")});
    const QVariantMap run = runInput(QVariantMap{{QStringLiteral("runId"), map.value(QStringLiteral("runId"))}});
    const QString trialId = stringField(map, QStringLiteral("trialId"), 1, 16, true);
    static const QRegularExpression shape(QStringLiteral("^t[0-9]{4,6}$"));
    if (!shape.match(trialId).hasMatch()) {
        invalid(QStringLiteral("trialId"), QStringLiteral("A trial id looks like t0001; lab_status lists the trials behind each regression."));
    }
    return {{QStringLiteral("runId"), run.value(QStringLiteral("runId"))}, {QStringLiteral("trialId"), trialId}};
}

// How long a running experiment probably has left, from its pace so far;
// -1 when there isn't enough to go on yet.
int secondsRemaining(const QVariantMap &run)
{
    const QVariantMap progress = run.value(QStringLiteral("progress")).toMap();
    const int done = progress.value(QStringLiteral("done")).toInt();
    const int total = progress.value(QStringLiteral("total")).toInt();
    const qint64 elapsedMs = progress.value(QStringLiteral("elapsedMs")).toLongLong();
    if (done <= 0 || total <= done || elapsedMs <= 0) {
        return total > 0 && done >= total ? 0 : -1;
    }
    return int(std::ceil(double(elapsedMs) / done * (total - done) / 1000.0));
}

QVariantMap requireRun(const QString &runId)
{
    const auto run = Lab::Records::readRun(root(), runId);
    if (!run) {
        throw ToolError(QStringLiteral("not_found"), QStringLiteral("No run %1.").arg(runId));
    }
    return *run;
}

// ---- handlers ----

QVariantMap overview(const QVariantMap &, Context &)
{
    const QVariantMap capabilities = Lab::capabilities(root());
    QVariantList dimensions;
    for (const QVariant &item : capabilities.value(QStringLiteral("dimensions")).toList()) {
        const QVariantMap dimension = item.toMap();
        dimensions.append(QVariantMap{
            {QStringLiteral("path"), dimension.value(QStringLiteral("path"))},
            {QStringLiteral("type"), dimension.value(QStringLiteral("type"))},
            {QStringLiteral("description"), dimension.value(QStringLiteral("description"))},
        });
    }
    QVariantList models;
    for (const QVariant &item : capabilities.value(QStringLiteral("mockModels")).toList()) {
        models.append(item.toMap().value(QStringLiteral("id")));
    }
    QVariantList datasets;
    for (const QVariant &item : Lab::listDatasets(root())) {
        QVariantMap dataset = item.toMap();
        dataset.remove(QStringLiteral("directory"));
        datasets.append(dataset);
    }
    QVariantList experiments;
    for (const QVariant &item : Lab::Records::listExperiments(root())) {
        const QVariantMap entry = item.toMap();
        experiments.append(QVariantMap{
            {QStringLiteral("id"), entry.value(QStringLiteral("id"))},
            {QStringLiteral("title"), entry.value(QStringLiteral("title"))},
            {QStringLiteral("hypothesis"), entry.value(QStringLiteral("hypothesis"))},
        });
    }
    return {
        {QStringLiteral("template"), Lab::writeYaml(Lab::templateDefinition(QStringLiteral("my-experiment")))},
        {QStringLiteral("dimensions"), dimensions},
        {QStringLiteral("scriptedModels"), models},
        {QStringLiteral("datasets"), datasets},
        {QStringLiteral("experiments"), experiments},
        {QStringLiteral("runs"), Lab::Records::listRuns(root(), maximumListed)},
        {QStringLiteral("rules"),
         QStringLiteral("Agents run scripted models only, within the default limits (1000 requests, 5M tokens, 30 minutes, 2 at once, no spending). "
                        "A person starts paid runs and raises limits. Scripted results measure the context pipeline, not a model's intelligence.")},
    };
}

QVariantMap planOf(const QString &text, bool forAgent)
{
    const Lab::PlanResult planned = Lab::plan(text, root());
    const QVariantMap plan = planned.plan;
    const QVariantMap normalized = plan.value(QStringLiteral("definition")).toMap();
    QVariantList refusals;
    if (forAgent && planned.ok) {
        if (Lab::usesPaidProviders(normalized)) {
            refusals.append(QStringLiteral("A variant or the judge uses a paid provider. Only a person can start a paid run, from the Lab panel."));
        }
        const QVariantMap limits = normalized.value(QStringLiteral("limits")).toMap();
        for (const auto &ceiling : agentCeilings()) {
            if (limits.value(ceiling.first).toDouble() > ceiling.second) {
                refusals.append(QStringLiteral("limits.%1 is %2; an agent may use at most %3. Only a person raises a limit.")
                                    .arg(ceiling.first, limits.value(ceiling.first).toString(), QString::number(ceiling.second)));
            }
        }
    }
    QVariantList variants;
    for (const QVariant &item : plan.value(QStringLiteral("variants")).toList()) {
        const QVariantMap variant = item.toMap();
        variants.append(QVariantMap{{QStringLiteral("id"), variant.value(QStringLiteral("id"))},
                                    {QStringLiteral("label"), variant.value(QStringLiteral("label"))},
                                    {QStringLiteral("changes"), variant.value(QStringLiteral("changes"))}});
    }
    return {
        {QStringLiteral("ok"), planned.ok && refusals.isEmpty()},
        {QStringLiteral("errors"), planned.validation.value(QStringLiteral("errors"))},
        {QStringLiteral("warnings"), planned.validation.value(QStringLiteral("warnings"))},
        {QStringLiteral("refusals"), refusals},
        {QStringLiteral("variants"), variants},
        {QStringLiteral("trials"), plan.value(QStringLiteral("trials")).toList().size()},
        {QStringLiteral("estimate"), plan.value(QStringLiteral("estimate"))},
    };
}

QVariantMap check(const QVariantMap &input, Context &)
{
    return planOf(definitionFrom(input), true);
}

QVariantMap start(const QVariantMap &input, Context &context)
{
    const QString text = definitionFrom(input);
    const QVariantMap checked = planOf(text, true);
    if (!checked.value(QStringLiteral("ok")).toBool()) {
        throw ToolError(QStringLiteral("refused"),
                        QStringLiteral("The experiment can't start from a conversation; lab_check explains why."),
                        {{QStringLiteral("errors"), checked.value(QStringLiteral("errors"))}, {QStringLiteral("refusals"), checked.value(QStringLiteral("refusals"))}});
    }
    if (!installed().launcher) {
        throw ToolError(QStringLiteral("unavailable"), QStringLiteral("The Lab runner isn't available in this build."));
    }
    // One run at a time per conversation, and a bounded number in all, so a
    // looping agent can't flood the machine or the records.
    int active = 0;
    int started = 0;
    for (const QVariant &item : Lab::Records::listRuns(root(), 1000)) {
        const QVariantMap run = item.toMap();
        if (run.value(QStringLiteral("startedBy")).toString() != starter(context)) {
            continue;
        }
        ++started;
        active += Lab::Records::isActive(run.value(QStringLiteral("status")).toString()) ? 1 : 0;
    }
    if (active > 0) {
        throw ToolError(QStringLiteral("busy"), QStringLiteral("This conversation already has an experiment running. Wait for it to finish (lab_status says when to check) or cancel it first."));
    }
    if (started >= maxRunsPerChat) {
        throw ToolError(QStringLiteral("refused"),
                        QStringLiteral("This conversation has started %1 experiments, the most an agent may. The person can start more from the Intelligence Lab.").arg(started));
    }
    QString error;
    // No authorization: the gateway refuses any paid request in this run.
    const QString runId = Lab::createRun(root(), text, starter(context), Lab::Authorization{}, &error);
    if (runId.isEmpty()) {
        throw ToolError(QStringLiteral("refused"), error);
    }
    if (!installed().launcher(root(), runId, &error)) {
        throw ToolError(QStringLiteral("unavailable"), error);
    }
    return {
        {QStringLiteral("runId"), runId},
        {QStringLiteral("trials"), checked.value(QStringLiteral("trials"))},
        {QStringLiteral("estimate"), checked.value(QStringLiteral("estimate"))},
        {QStringLiteral("note"), QStringLiteral("Running in the background; the person can watch it in the Intelligence Lab. Check it with lab_status.")},
    };
}

QVariantMap status(const QVariantMap &input, Context &)
{
    const QString runId = input.value(QStringLiteral("runId")).toString();
    const QVariantMap run = requireRun(runId);
    QVariantMap output{
        {QStringLiteral("runId"), runId},
        {QStringLiteral("title"), run.value(QStringLiteral("title"))},
        {QStringLiteral("status"), run.value(QStringLiteral("status"))},
        {QStringLiteral("statusNote"), run.value(QStringLiteral("statusNote"))},
        {QStringLiteral("progress"), run.value(QStringLiteral("progress"))},
        {QStringLiteral("usage"), run.value(QStringLiteral("usage"))},
        {QStringLiteral("startedBy"), run.value(QStringLiteral("startedBy"))},
    };
    // Waiting, not polling: a running experiment says when a check is worth
    // making, so the model reports and stops instead of calling again.
    const bool active = Lab::Records::isActive(run.value(QStringLiteral("status")).toString());
    output.insert(QStringLiteral("finished"), !active);
    if (active) {
        const int remaining = secondsRemaining(run);
        output.insert(QStringLiteral("estimatedSecondsRemaining"), remaining >= 0 ? QVariant(remaining) : QVariant());
        output.insert(QStringLiteral("checkAgainAfterSeconds"), std::clamp(remaining < 0 ? 30 : remaining, 10, 600));
        output.insert(QStringLiteral("note"), QStringLiteral("Still running. Tell the person it is running and end your turn; check once after checkAgainAfterSeconds or when "
                                                             "they ask. The person can watch it in the Intelligence Lab."));
    }
    if (const auto results = Lab::Records::results(root(), runId)) {
        QVariantList verdicts;
        for (const QVariant &item : results->value(QStringLiteral("comparisons")).toList()) {
            const QVariantMap comparison = item.toMap();
            QVariantList failedGates;
            QVariantList unevaluatedGates;
            for (const QVariant &gate : comparison.value(QStringLiteral("gates")).toList()) {
                const QVariant passed = gate.toMap().value(QStringLiteral("passed"));
                if (!passed.isValid() || passed.isNull()) {
                    unevaluatedGates.append(gate.toMap().value(QStringLiteral("reason")));
                } else if (!passed.toBool()) {
                    failedGates.append(gate.toMap().value(QStringLiteral("reason")));
                }
            }
            const QString primary = results->value(QStringLiteral("primaryMetric")).toString();
            const QVariantMap effect = comparison.value(QStringLiteral("metrics")).toMap().value(primary).toMap();
            verdicts.append(QVariantMap{
                {QStringLiteral("candidate"), comparison.value(QStringLiteral("label"))},
                {QStringLiteral("candidateId"), comparison.value(QStringLiteral("candidateId"))},
                {QStringLiteral("verdict"), comparison.value(QStringLiteral("verdict"))},
                {QStringLiteral("summary"), comparison.value(QStringLiteral("summary"))},
                {QStringLiteral("evidence"), comparison.value(QStringLiteral("evidence"))},
                {QStringLiteral("complete"), comparison.value(QStringLiteral("complete"))},
                {QStringLiteral("coverage"), comparison.value(QStringLiteral("coverage"))},
                {QStringLiteral("matchedCases"), comparison.value(QStringLiteral("matchedCases"))},
                {QStringLiteral("primary"), QVariantMap{{QStringLiteral("metric"), primary},
                                                        {QStringLiteral("delta"), effect.value(QStringLiteral("delta"))},
                                                        {QStringLiteral("ci95"), effect.value(QStringLiteral("deltaCi95"))},
                                                        {QStringLiteral("significant"), effect.value(QStringLiteral("significant"))},
                                                        {QStringLiteral("practical"), effect.value(QStringLiteral("practical"))}}},
                {QStringLiteral("reasons"), comparison.value(QStringLiteral("reasons"))},
                {QStringLiteral("failedGates"), failedGates},
                {QStringLiteral("unevaluatedGates"), unevaluatedGates},
                {QStringLiteral("worseCases"), comparison.value(QStringLiteral("lossCases"))},
                {QStringLiteral("regressions"), comparison.value(QStringLiteral("regressions"))},
                {QStringLiteral("winsLossesTies"), QStringLiteral("%1/%2/%3").arg(comparison.value(QStringLiteral("wins")).toInt())
                                                       .arg(comparison.value(QStringLiteral("losses")).toInt())
                                                       .arg(comparison.value(QStringLiteral("ties")).toInt())},
            });
        }
        output.insert(QStringLiteral("verdicts"), verdicts);
        output.insert(QStringLiteral("notes"), results->value(QStringLiteral("notes")));
    }
    return output;
}

QVariantMap trial(const QVariantMap &input, Context &)
{
    const QString runId = input.value(QStringLiteral("runId")).toString();
    requireRun(runId);
    const QString trialId = input.value(QStringLiteral("trialId")).toString();
    const auto record = Lab::Records::trial(root(), runId, trialId);
    if (!record) {
        throw ToolError(QStringLiteral("not_found"), QStringLiteral("Run %1 has no trial %2 (yet).").arg(runId, trialId));
    }
    const auto clip = [](const QString &text, int limit) { return text.size() > limit ? text.left(limit) + QStringLiteral(" [cut]") : text; };
    QVariantList sources;
    for (const QVariant &item : record->value(QStringLiteral("contextSources")).toList()) {
        const QVariantMap source = item.toMap();
        sources.append(QVariantMap{{QStringLiteral("label"), source.value(QStringLiteral("label"))},
                                   {QStringLiteral("includedTokens"), source.value(QStringLiteral("includedTokens"))}});
        if (sources.size() >= 24) {
            break;
        }
    }
    QVariantList checks;
    for (const QVariant &item : record->value(QStringLiteral("findings")).toList()) {
        const QVariantMap finding = item.toMap();
        checks.append(QVariantMap{{QStringLiteral("metric"), finding.value(QStringLiteral("metric"))},
                                  {QStringLiteral("passed"), finding.value(QStringLiteral("passed"))},
                                  {QStringLiteral("value"), finding.value(QStringLiteral("value"))},
                                  {QStringLiteral("detail"), clip(finding.value(QStringLiteral("detail")).toString(), 400)}});
    }
    QVariantList tools;
    for (const QVariant &item : record->value(QStringLiteral("toolCalls")).toList()) {
        tools.append(item.toMap().value(QStringLiteral("name")));
    }
    return {
        {QStringLiteral("runId"), runId},
        {QStringLiteral("trialId"), trialId},
        {QStringLiteral("variantId"), record->value(QStringLiteral("variantId"))},
        {QStringLiteral("caseId"), record->value(QStringLiteral("caseId"))},
        {QStringLiteral("repetition"), record->value(QStringLiteral("repetition"))},
        {QStringLiteral("status"), record->value(QStringLiteral("status"))},
        {QStringLiteral("question"), clip(record->value(QStringLiteral("question")).toString(), 2000)},
        {QStringLiteral("answer"), clip(record->value(QStringLiteral("answer")).toString(), 4000)},
        {QStringLiteral("contextSources"), sources},
        {QStringLiteral("toolCalls"), tools},
        {QStringLiteral("checks"), checks},
        {QStringLiteral("failedChecks"), record->value(QStringLiteral("failedChecks"))},
        {QStringLiteral("warnings"), record->value(QStringLiteral("warnings"))},
        {QStringLiteral("usage"), record->value(QStringLiteral("usage"))},
        {QStringLiteral("timing"), record->value(QStringLiteral("timing"))},
    };
}

QVariantMap cancel(const QVariantMap &input, Context &context)
{
    const QString runId = input.value(QStringLiteral("runId")).toString();
    const QVariantMap run = requireRun(runId);
    if (run.value(QStringLiteral("startedBy")).toString() != starter(context)) {
        throw ToolError(QStringLiteral("refused"), QStringLiteral("This conversation didn't start run %1; the person can stop it in the Lab.").arg(runId));
    }
    if (!Lab::Records::isActive(run.value(QStringLiteral("status")).toString())) {
        return {{QStringLiteral("runId"), runId}, {QStringLiteral("status"), run.value(QStringLiteral("status"))}, {QStringLiteral("cancelled"), false}};
    }
    Lab::Records::requestCancel(root(), runId);
    return {{QStringLiteral("runId"), runId}, {QStringLiteral("status"), run.value(QStringLiteral("status"))}, {QStringLiteral("cancelled"), true}};
}

QVariantMap propose(const QVariantMap &input, Context &)
{
    const QString runId = input.value(QStringLiteral("runId")).toString();
    requireRun(runId);
    QString error;
    const QVariantMap proposal = Lab::proposeFollowUp(root(), runId, &error);
    if (proposal.isEmpty()) {
        throw ToolError(QStringLiteral("refused"), error);
    }
    return {
        {QStringLiteral("rationale"), proposal.value(QStringLiteral("rationale"))},
        {QStringLiteral("definition"), Lab::writeYaml(proposal.value(QStringLiteral("definition")).toMap())},
    };
}

QVariantMap countOf(const QVariantMap &output, const QString &key)
{
    return {{key + QStringLiteral("Count"), output.value(key).toList().size()}};
}

QList<AITools::Definition> labTools()
{
    using AITools::labMode;
    using AITools::readOnlyPermission;
    using AITools::safeLocalMutationPermission;

    const QVariantMap definitionSchema = objectSchema(
        {
            {QStringLiteral("definition"), stringSchema(0, maximumDefinition, QStringLiteral("An experiment in YAML or JSON (lab_overview has a template). Empty when experiment is set."))},
            {QStringLiteral("experiment"), stringSchema(0, 64, QStringLiteral("A saved experiment's id from lab_overview. Empty when definition is set."))},
        },
        {QStringLiteral("definition"), QStringLiteral("experiment")}
    );
    const QVariantMap runSchema = objectSchema({{QStringLiteral("runId"), stringSchema(1, 64, QStringLiteral("A run id from lab_start or lab_overview."))}}, {QStringLiteral("runId")});

    QList<AITools::Definition> tools;
    tools.append({
        QStringLiteral("lab_overview"),
        QStringLiteral("Intelligence Lab Overview"),
        QStringLiteral(
            "What an Intelligence Lab experiment can vary (dimension paths for candidates' changes), the scripted models, the datasets, "
            "saved experiments, recent runs, a template definition and the rules for agents. Read-only."
        ),
        readOnlyPermission, labMode,
        objectSchema({}, {}),
        [](const QVariant &input) { return strictObject(input, {}); },
        overview,
        [](const QVariantMap &) { return QVariantMap{}; },
        [](const QVariantMap &output) {
            QVariantMap summary = countOf(output, QStringLiteral("experiments"));
            summary.insert(countOf(output, QStringLiteral("runs")));
            return summary;
        },
    });
    tools.append({
        QStringLiteral("lab_check"),
        QStringLiteral("Check Lab Experiment"),
        QStringLiteral(
            "Validate and plan an experiment without running it: errors with paths and hints, the variants, the trial count and the estimate. "
            "refusals lists what an agent may not start (paid models, limits above the defaults). Read-only."
        ),
        readOnlyPermission, labMode, definitionSchema, definitionInput, check,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("experiment")}); },
        [](const QVariantMap &output) {
            return QVariantMap{{QStringLiteral("ok"), output.value(QStringLiteral("ok"))}, {QStringLiteral("trials"), output.value(QStringLiteral("trials"))}};
        },
    });
    tools.append({
        QStringLiteral("lab_start"),
        QStringLiteral("Start Lab Experiment"),
        QStringLiteral(
            "Start an experiment in the background with scripted models; it returns a run id at once. It refuses paid providers and limits above "
            "the defaults: tell the person to start those from the Intelligence Lab. Check the experiment with lab_check first."
        ),
        safeLocalMutationPermission, labMode, definitionSchema, definitionInput, start,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("experiment")}); },
        [](const QVariantMap &output) {
            return pick(output, {QStringLiteral("runId"), QStringLiteral("trials")});
        },
    });
    tools.append({
        QStringLiteral("lab_status"),
        QStringLiteral("Lab Run Status"),
        QStringLiteral(
            "A run's status, progress and usage, and once it finishes each candidate's verdict against the baseline: the evidence summary, the "
            "primary effect with its interval, coverage, failed and unevaluated gates, and the trials behind each regression (open them with "
            "lab_trial). While it runs, it says when to check again: don't call it repeatedly. Never call an incomplete run's candidate a winner. "
            "Scripted results measure the context pipeline, not a model's intelligence: say so. Read-only."
        ),
        readOnlyPermission, labMode, runSchema, runInput, status,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("runId")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("runId"), QStringLiteral("status")}); },
    });
    tools.append({
        QStringLiteral("lab_trial"),
        QStringLiteral("Lab Trial"),
        QStringLiteral(
            "One trial of a run: the question, the answer, which sources reached the model, tool calls and each check with its reason. Use the "
            "trial ids lab_status lists under a regression to see why a candidate did worse. Read-only."
        ),
        readOnlyPermission, labMode,
        objectSchema({{QStringLiteral("runId"), stringSchema(1, 64, QStringLiteral("A run id from lab_start or lab_overview."))},
                      {QStringLiteral("trialId"), stringSchema(1, 16, QStringLiteral("A trial id such as t0001, from lab_status."))}},
                     {QStringLiteral("runId"), QStringLiteral("trialId")}),
        trialInput, trial,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("runId"), QStringLiteral("trialId")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("trialId"), QStringLiteral("status")}); },
    });
    tools.append({
        QStringLiteral("lab_cancel"),
        QStringLiteral("Cancel Lab Run"),
        QStringLiteral("Stop a run this conversation started. Finished trials are kept, and the person can resume it in the Intelligence Lab."),
        safeLocalMutationPermission, labMode, runSchema, runInput, cancel,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("runId")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("runId"), QStringLiteral("cancelled")}); },
    });
    tools.append({
        QStringLiteral("lab_propose"),
        QStringLiteral("Propose Lab Follow-up"),
        QStringLiteral(
            "The follow-up experiment a finished run suggests (confirm a win on held-out cases, sweep a rejected setting), as a definition you "
            "can check and start, with the reasons. Saves nothing. Read-only."
        ),
        readOnlyPermission, labMode, runSchema, runInput, propose,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("runId")}); },
        [](const QVariantMap &output) { return countOf(output, QStringLiteral("rationale")); },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("lab_overview"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("See experiments, datasets and recent runs."), .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_check"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Validate and estimate an experiment before starting it."), .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_start"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Start an experiment run with scripted models."), .sideEffects = QStringLiteral("process"), .latency = QStringLiteral("background"), .idempotent = false, .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_status"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Check or wait for a run."), .latency = QStringLiteral("slow"), .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_trial"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Inspect one trial of a run."), .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_cancel"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Stop a run."), .sideEffects = QStringLiteral("process"), .idempotent = true, .provenance = QStringLiteral("lab")}},
        {QStringLiteral("lab_propose"), AITools::Traits{.family = QStringLiteral("lab"), .useWhen = QStringLiteral("Turn findings into a follow-up experiment."), .sideEffects = QStringLiteral("records"), .idempotent = false, .provenance = QStringLiteral("lab")}},
    });
    return tools;
}
} // namespace

namespace LabTools
{
void registerLabTools(Launcher launcher, const QString &labRoot)
{
    installed() = {std::move(launcher), labRoot};
    AITools::registerToolFamily(labTools);
}

Launcher launcher()
{
    return installed().launcher;
}

QString labRoot()
{
    return root();
}
}
