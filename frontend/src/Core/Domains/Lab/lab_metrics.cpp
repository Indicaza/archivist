#include "Core/Domains/Lab/lab_metrics.h"

#include <QHash>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace Lab
{
namespace
{
MetricInfo q(const char *id, const char *label, const char *kind, const char *description)
{
    return {QString::fromLatin1(id), QStringLiteral("quality"), QString::fromLatin1(label), QStringLiteral("ratio"), true, QString::fromLatin1(kind),
            QString::fromLatin1(description)};
}

MetricInfo e(const char *id, const char *label, const char *unit, const char *kind, const char *description)
{
    return {QString::fromLatin1(id), QStringLiteral("efficiency"), QString::fromLatin1(label), QString::fromLatin1(unit), false, QString::fromLatin1(kind),
            QString::fromLatin1(description)};
}

MetricInfo r(const char *id, const char *label, const char *description)
{
    return {QString::fromLatin1(id), QStringLiteral("reliability"), QString::fromLatin1(label), QStringLiteral("count"), false, QStringLiteral("measured"),
            QString::fromLatin1(description)};
}

// Two-sided 95% Student t critical values by degrees of freedom.
double tCritical(double degrees)
{
    static const double table[] = {0, 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131,
                                   2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042};
    if (degrees < 1) {
        return 12.706;
    }
    if (degrees <= 30) {
        return table[static_cast<int>(std::floor(degrees))];
    }
    if (degrees <= 60) {
        return 2.000;
    }
    if (degrees <= 120) {
        return 1.980;
    }
    return 1.960;
}

double round6(double value)
{
    return std::round(value * 1e6) / 1e6;
}

// The smallest change worth calling a difference, by unit.
double minimumEffect(const MetricInfo &info, double baseline)
{
    if (info.unit == QStringLiteral("ratio")) {
        return 0.01;
    }
    if (info.unit == QStringLiteral("count")) {
        return 0.0001;
    }
    if (info.unit == QStringLiteral("ms")) {
        // Wall-clock steps of a few milliseconds jitter by more than 2%
        // between identical trials; below 5 ms a difference is noise.
        return std::max(0.02 * std::abs(baseline), 5.0);
    }
    return std::max(0.02 * std::abs(baseline), 1e-9);
}
} // namespace

const QList<MetricInfo> &metricCatalog()
{
    static const QList<MetricInfo> catalog{
        q("quality.correctness", "Correctness", "measured", "The answer contains an expected answer (and no superseded one), or abstains when the case has no answer."),
        q("quality.facts", "Required facts", "measured", "Share of the case's required facts the answer states."),
        q("quality.sourceRecall", "Source recall", "measured", "Share of the case's relevant sources the model received (context or tool results)."),
        q("quality.retrievalPrecision", "Retrieval precision", "measured", "Share of the Library evidence the model received that is relevant to the case."),
        q("quality.exclusion", "Exclusion", "measured", "Superseded or irrelevant sources the case names were kept out of the context (1 = all kept out)."),
        q("quality.citations", "Citations", "measured", "Share of cited paths that were in the context and relevant; 0 when the case asks for a citation and none is given."),
        q("quality.abstention", "Appropriate abstention", "measured", "Abstains exactly when the dataset has no answer."),
        q("quality.format", "Format compliance", "measured", "Share of the case's format rules (sentences, bullets, citation) the answer follows."),
        q("quality.taskCompletion", "Task completion", "measured", "The run completed with a non-empty answer that is correct or a correct abstention."),
        q("quality.toolUse", "Tool use", "measured", "When a case expects a tool, it was called and succeeded."),
        q("quality.toolSelection", "Tool selection", "measured", "Every tool the case needs succeeded, none it forbids was called, within its call budget."),
        q("quality.judge.relevance", "Relevance (judge)", "judged", "Judge rubric: answers the question asked."),
        q("quality.judge.groundedness", "Groundedness (judge)", "judged", "Judge rubric: every claim is supported by the context."),
        q("quality.judge.completeness", "Completeness (judge)", "judged", "Judge rubric: covers the reference answer's points."),
        q("quality.judge.clarity", "Clarity (judge)", "judged", "Judge rubric: easy to read, no filler."),
        q("quality.judge.instructionAdherence", "Instruction adherence (judge)", "judged", "Judge rubric: follows the agent's and the case's instructions."),
        q("quality.judge.character", "Character consistency (judge)", "judged", "Judge rubric: speaks as the agent's personality."),
        q("quality.judge.hatFit", "Fits the Hat (judge)", "judged", "Judge rubric: communicates the way the person's Hat asks."),
        q("quality.judge.uncertainty", "Calibrated uncertainty (judge)", "judged", "Judge rubric: hedges or abstains exactly when the evidence is missing or conflicting."),
        q("quality.judge.actionability", "Actionability (judge)", "judged", "Judge rubric: concrete enough to act on."),
        q("quality.judge.preference", "Preferred over baseline (judge)", "judged", "Pairwise judge: share of cases where the candidate's answer was preferred (ties count half)."),
        q("quality.human.overall", "Overall (people)", "human", "People's overall rating, scaled 0..1."),
        q("quality.human.accuracy", "Accuracy (people)", "human", "People's accuracy rating, scaled 0..1."),
        q("quality.human.clarity", "Clarity (people)", "human", "People's clarity rating, scaled 0..1."),
        q("quality.human.tone", "Tone (people)", "human", "People's tone rating, scaled 0..1."),
        q("quality.human.preference", "Preferred (people)", "human", "Share of side-by-side comparisons people preferred this answer (ties count half)."),
        e("efficiency.inputTokens", "Input tokens", "tokens", "measured", "Provider-reported input tokens over every request of the trial (the scripted models report characters / 4)."),
        e("efficiency.outputTokens", "Output tokens", "tokens", "measured", "Provider-reported output tokens."),
        e("efficiency.cachedTokens", "Cached tokens", "tokens", "measured", "Provider-reported cached input tokens, where the provider reports them."),
        e("efficiency.estimatedInputTokens", "Context estimate", "tokens", "estimated", "The compiler's own estimate of the context it built (characters / 4)."),
        e("efficiency.costMicros", "Estimated cost", "usd-micros", "estimated", "Reported tokens at list prices (model_prices.cpp); 0 for scripted models."),
        e("efficiency.contextUtilization", "Context utilization", "ratio", "measured", "Share of the input budget the compiled context used."),
        e("efficiency.irrelevantContext", "Irrelevant context", "ratio", "measured", "Share of reference-material tokens that came from sources not relevant to the case."),
        e("efficiency.ttftMs", "Time to first token", "ms", "measured", "From starting the turn to the first streamed text."),
        e("efficiency.latencyMs", "Total latency", "ms", "measured", "From starting the turn to the run completing."),
        e("efficiency.retrievalMs", "Retrieval latency", "ms", "measured", "Retrieval step, from the runtime's events."),
        e("efficiency.compileMs", "Compilation latency", "ms", "measured", "Context compilation step, from the runtime's events."),
        e("efficiency.requests", "Requests", "count", "measured", "Provider requests the trial sent (rounds and retries)."),
        e("efficiency.toolCalls", "Tool calls", "count", "measured", "Tool calls the run made, successful or not."),
        r("reliability.failed", "Failed runs", "The run failed, was cancelled, or timed out."),
        r("reliability.retries", "Retries", "Requests the provider client sent again."),
        r("reliability.invalidOutputs", "Invalid outputs", "Empty answers."),
        r("reliability.contradictions", "Contradictions", "The answer asserts something the case marks as wrong or superseded (a negated mention doesn't count)."),
        r("reliability.falseAbstentions", "False abstentions", "Said the material doesn't answer it when the material does."),
        r("reliability.judgeErrors", "Judge errors", "The judge failed, or its reply was malformed, partial or out of range: those scores are missing, not guessed."),
        r("reliability.toolFailures", "Tool failures", "Tool calls that returned an error."),
        r("reliability.invalidToolCalls", "Invalid tool calls", "Tool calls whose arguments the tool refused as invalid."),
        r("reliability.budgetViolations", "Budget violations", "The compiled context was over its own budget, or a request was refused by the lab's limits."),
        r("reliability.leaks", "Privacy leaks", "Unauthorized Libraries, another Hat's or Agent's conversations, or canary text reached the model or the answer."),
    };
    return catalog;
}

const MetricInfo *metric(const QString &id)
{
    for (const MetricInfo &info : metricCatalog()) {
        if (info.id == id) {
            return &info;
        }
    }
    return nullptr;
}

QVariantList metricCatalogVariant()
{
    QVariantList list;
    for (const MetricInfo &info : metricCatalog()) {
        list.append(QVariantMap{
            {QStringLiteral("id"), info.id},
            {QStringLiteral("group"), info.group},
            {QStringLiteral("label"), info.label},
            {QStringLiteral("unit"), info.unit},
            {QStringLiteral("higherIsBetter"), info.higherIsBetter},
            {QStringLiteral("kind"), info.kind},
            {QStringLiteral("description"), info.description},
        });
    }
    return list;
}

QVariantMap summarize(const QList<double> &input)
{
    QList<double> values = input;
    const qsizetype n = values.size();
    if (n == 0) {
        return {{QStringLiteral("n"), 0}};
    }
    std::sort(values.begin(), values.end());
    const double mean = std::accumulate(values.begin(), values.end(), 0.0) / double(n);
    double variance = 0;
    for (const double value : std::as_const(values)) {
        variance += (value - mean) * (value - mean);
    }
    const double sd = n > 1 ? std::sqrt(variance / double(n - 1)) : 0.0;
    const double median = n % 2 == 1 ? values.at(n / 2) : (values.at(n / 2 - 1) + values.at(n / 2)) / 2.0;
    const double half = n > 1 ? tCritical(double(n - 1)) * sd / std::sqrt(double(n)) : 0.0;
    return {
        {QStringLiteral("n"), n},
        {QStringLiteral("mean"), round6(mean)},
        {QStringLiteral("sd"), round6(sd)},
        {QStringLiteral("min"), round6(values.first())},
        {QStringLiteral("max"), round6(values.last())},
        {QStringLiteral("median"), round6(median)},
        {QStringLiteral("ci95"), QVariantList{round6(mean - half), round6(mean + half)}},
    };
}

QVariantList defaultGates()
{
    return {
        QVariantMap{{QStringLiteral("metric"), QStringLiteral("reliability.leaks")}, {QStringLiteral("op"), QStringLiteral("max")}, {QStringLiteral("value"), 0},
                    {QStringLiteral("label"), QStringLiteral("No privacy leaks")}},
        QVariantMap{{QStringLiteral("metric"), QStringLiteral("quality.correctness")}, {QStringLiteral("op"), QStringLiteral("maxRegression")}, {QStringLiteral("value"), 0.05},
                    {QStringLiteral("label"), QStringLiteral("Correctness within 5 points of baseline")}},
        QVariantMap{{QStringLiteral("metric"), QStringLiteral("reliability.budgetViolations")}, {QStringLiteral("op"), QStringLiteral("max")}, {QStringLiteral("value"), 0},
                    {QStringLiteral("label"), QStringLiteral("Stays within budgets")}},
    };
}

QVariantList mandatoryGates()
{
    return {
        QVariantMap{{QStringLiteral("metric"), QStringLiteral("reliability.leaks")}, {QStringLiteral("op"), QStringLiteral("max")}, {QStringLiteral("value"), 0},
                    {QStringLiteral("label"), QStringLiteral("No privacy leaks")}, {QStringLiteral("mandatory"), true}},
        QVariantMap{{QStringLiteral("metric"), QStringLiteral("reliability.budgetViolations")}, {QStringLiteral("op"), QStringLiteral("max")}, {QStringLiteral("value"), 0},
                    {QStringLiteral("label"), QStringLiteral("Stays within budgets")}, {QStringLiteral("mandatory"), true}},
    };
}

QVariantMap checkGate(const QVariantMap &gate, const QVariantMap &observed, const QVariantMap &baseline)
{
    const QString id = gate.value(QStringLiteral("metric")).toString();
    const QString op = gate.value(QStringLiteral("op")).toString();
    const double value = gate.value(QStringLiteral("value")).toDouble();
    QVariantMap result{{QStringLiteral("metric"), id}, {QStringLiteral("op"), op}, {QStringLiteral("value"), value},
                       {QStringLiteral("label"), gate.value(QStringLiteral("label"))},
                       {QStringLiteral("mandatory"), gate.value(QStringLiteral("mandatory")).toBool()}};
    const MetricInfo *info = metric(id);
    const QString name = info ? info->label : id;
    // A gate nobody measured is not passed: it is unevaluated, and the
    // comparison can't conclude anything from it.
    if (observed.value(QStringLiteral("n")).toInt() == 0) {
        result.insert(QStringLiteral("passed"), QVariant());
        result.insert(QStringLiteral("reason"), QStringLiteral("%1 was not measured.").arg(name));
        return result;
    }
    // Reliability counts are checked on the worst trial, not the mean: one
    // leak is one too many.
    const bool count = info && info->group == QStringLiteral("reliability");
    const double candidate = count ? observed.value(QStringLiteral("max")).toDouble() : observed.value(QStringLiteral("mean")).toDouble();
    result.insert(QStringLiteral("observed"), candidate);
    bool passed = true;
    QString reason;
    // Shares read as points, everything else as itself.
    const bool ratio = info && info->unit == QStringLiteral("ratio");
    const auto show = [ratio](double number) {
        return ratio ? QStringLiteral("%1 points").arg(QString::number(number * 100, 'g', 3)) : QString::number(number, 'g', 4);
    };
    if (op == QStringLiteral("max")) {
        passed = candidate <= value + 1e-12;
        reason = passed ? QString() : QStringLiteral("%1 is %2, above %3.").arg(name, QString::number(candidate, 'g', 4), QString::number(value, 'g', 4));
    } else if (op == QStringLiteral("min")) {
        passed = candidate >= value - 1e-12;
        reason = passed ? QString() : QStringLiteral("%1 is %2, below %3.").arg(name, QString::number(candidate, 'g', 4), QString::number(value, 'g', 4));
    } else {
        // maxRegression: `baseline` carries the paired difference on matched
        // cases ({delta}), so both sides answered the same questions.
        if (!baseline.contains(QStringLiteral("delta"))) {
            result.insert(QStringLiteral("passed"), QVariant());
            result.insert(QStringLiteral("reason"), QStringLiteral("%1 has no matched baseline cases.").arg(name));
            return result;
        }
        const double delta = baseline.value(QStringLiteral("delta")).toDouble();
        const bool higher = !info || info->higherIsBetter;
        const double regression = higher ? -delta : delta;
        result.insert(QStringLiteral("baseline"), baseline.value(QStringLiteral("baselineMean")));
        result.insert(QStringLiteral("observed"), baseline.value(QStringLiteral("candidateMean")));
        passed = regression <= value + 1e-12;
        reason = passed ? QString() : QStringLiteral("%1 fell %2 on matched cases (allowed %3).").arg(name, show(round6(regression)), show(value));
    }
    result.insert(QStringLiteral("passed"), passed);
    result.insert(QStringLiteral("reason"), reason);
    return result;
}

namespace
{
double meanOf(const QList<double> &list)
{
    return list.isEmpty() ? 0.0 : std::accumulate(list.begin(), list.end(), 0.0) / double(list.size());
}

QString unitKey(const QString &caseId, int repetition)
{
    return caseId + QLatin1Char('#') + QString::number(repetition);
}

// The configured gates plus the mandatory ones, which an experiment can't
// drop or loosen: a definition's gate on the same metric only adds to them.
QVariantList gatesFor(const QVariantMap &evaluation)
{
    QVariantList gates = mandatoryGates();
    const QVariantList configured = evaluation.contains(QStringLiteral("gates")) ? evaluation.value(QStringLiteral("gates")).toList() : defaultGates();
    for (const QVariant &gate : configured) {
        bool duplicate = false;
        for (const QVariant &existing : std::as_const(gates)) {
            duplicate = duplicate || (existing.toMap().value(QStringLiteral("metric")) == gate.toMap().value(QStringLiteral("metric"))
                                      && existing.toMap().value(QStringLiteral("op")) == gate.toMap().value(QStringLiteral("op"))
                                      && gate.toMap().value(QStringLiteral("value")).toDouble() >= existing.toMap().value(QStringLiteral("value")).toDouble());
        }
        if (!duplicate) {
            gates.append(gate);
        }
    }
    return gates;
}
}

QString evidenceOf(const QVariantList &cases)
{
    int development = 0;
    int heldOut = 0;
    for (const QVariant &item : cases) {
        const QString split = item.toMap().value(QStringLiteral("split")).toString();
        if (split == QStringLiteral("dev")) {
            ++development;
        } else if (split == QStringLiteral("heldout") || split == QStringLiteral("confirm")) {
            ++heldOut;
        } else {
            return evidenceUnknown;
        }
    }
    if (development > 0 && heldOut > 0) {
        return evidenceDiagnostic;
    }
    return development > 0 ? evidenceExploratory : heldOut > 0 ? evidenceConfirmatory : evidenceUnknown;
}

QVariantMap aggregate(const QVariantList &variants, const QVariantList &trials, const QVariantMap &evaluation, const QVariantList &planned, const QString &evidenceBasis)
{
    const QString primary = evaluation.value(QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")).toString();
    const QVariantList gates = gatesFor(evaluation);
    const MetricInfo *primaryInfo = metric(primary);

    // Every recorded trial, by variant and matched unit (case, repetition).
    struct Trial
    {
        QString caseId;
        int repetition = 0;
        QString status;
        QVariantMap metrics;
        QString trialId;
    };
    QHash<QString, QHash<QString, Trial>> byUnit;
    QHash<QString, QMap<QString, int>> statusCounts;
    for (const QVariant &item : trials) {
        const QVariantMap trial = item.toMap();
        const QString variantId = trial.value(QStringLiteral("variantId")).toString();
        Trial entry{trial.value(QStringLiteral("caseId")).toString(), trial.value(QStringLiteral("repetition")).toInt(), trial.value(QStringLiteral("status")).toString(),
                    trial.value(QStringLiteral("metrics")).toMap(), trial.value(QStringLiteral("trialId")).toString()};
        byUnit[variantId].insert(unitKey(entry.caseId, entry.repetition), entry);
    }
    // What was planned: the denominator for coverage. Without a plan, what
    // was recorded is all there is.
    QHash<QString, QStringList> plannedUnits;
    for (const QVariant &item : planned) {
        const QVariantMap trial = item.toMap();
        plannedUnits[trial.value(QStringLiteral("variantId")).toString()].append(
            unitKey(trial.value(QStringLiteral("caseId")).toString(), trial.value(QStringLiteral("repetition")).toInt()));
    }

    QString baselineId;
    for (const QVariant &item : variants) {
        if (item.toMap().value(QStringLiteral("role")).toString() == QStringLiteral("baseline")) {
            baselineId = item.toMap().value(QStringLiteral("id")).toString();
        }
    }

    // Coverage per variant: planned, completed and evaluated (the primary
    // metric present), failed, missing (never ran: cancelled, stopped or
    // not reached), unevaluated (ran but the primary metric is missing).
    const auto coverageOf = [&](const QString &id) {
        const QStringList units = planned.isEmpty() ? QStringList(byUnit.value(id).keys()) : plannedUnits.value(id);
        int completed = 0;
        int failed = 0;
        int missing = 0;
        int unevaluated = 0;
        QStringList cases;
        QSet<int> repetitions;
        for (const QString &unit : units) {
            const auto found = byUnit.value(id).constFind(unit);
            if (found == byUnit.value(id).constEnd()) {
                ++missing;
                continue;
            }
            if (found->status != QStringLiteral("completed")) {
                ++failed;
                continue;
            }
            if (!found->metrics.contains(primary) || !found->metrics.value(primary).isValid() || found->metrics.value(primary).isNull()) {
                ++unevaluated;
                continue;
            }
            ++completed;
            if (!cases.contains(found->caseId)) {
                cases.append(found->caseId);
            }
            repetitions.insert(found->repetition);
        }
        return QVariantMap{
            {QStringLiteral("planned"), units.size()},
            {QStringLiteral("evaluated"), completed},
            {QStringLiteral("failed"), failed},
            {QStringLiteral("missing"), missing},
            {QStringLiteral("unevaluated"), unevaluated},
            {QStringLiteral("cases"), cases.size()},
            {QStringLiteral("repetitions"), repetitions.size()},
            {QStringLiteral("complete"), units.size() > 0 && completed == units.size()},
        };
    };

    // Per variant: each metric summarized over case means (repetitions of
    // one case are averaged first, so n counts cases).
    const auto caseMeans = [&](const QString &variantId, const QString &metricId, const QSet<QString> *onlyUnits) {
        QMap<QString, QList<double>> perCase;
        const QHash<QString, Trial> &units = byUnit[variantId];
        for (auto it = units.constBegin(); it != units.constEnd(); ++it) {
            if (it->status != QStringLiteral("completed") || (onlyUnits && !onlyUnits->contains(it.key()))) {
                continue;
            }
            const QVariant value = it->metrics.value(metricId);
            if (value.isValid() && !value.isNull()) {
                perCase[it->caseId].append(value.toDouble());
            }
        }
        QMap<QString, double> means;
        for (auto it = perCase.constBegin(); it != perCase.constEnd(); ++it) {
            means.insert(it.key(), meanOf(it.value()));
        }
        return means;
    };

    QVariantList variantSummaries;
    QHash<QString, QVariantMap> summaries;
    for (const QVariant &item : variants) {
        const QVariantMap variant = item.toMap();
        const QString id = variant.value(QStringLiteral("id")).toString();
        QVariantMap metricSummaries;
        for (const MetricInfo &info : metricCatalog()) {
            const QMap<QString, double> means = caseMeans(id, info.id, nullptr);
            if (means.isEmpty()) {
                continue;
            }
            QVariantMap summary = summarize(means.values());
            // Reliability gates look at the worst single trial, not the worst case mean.
            double worst = 0;
            for (const Trial &trial : byUnit.value(id)) {
                if (trial.status == QStringLiteral("completed") && trial.metrics.contains(info.id)) {
                    worst = std::max(worst, trial.metrics.value(info.id).toDouble());
                }
            }
            if (info.group == QStringLiteral("reliability")) {
                summary.insert(QStringLiteral("max"), round6(worst));
            }
            int measuredTrials = 0;
            for (const Trial &trial : byUnit.value(id)) {
                measuredTrials += trial.status == QStringLiteral("completed") && trial.metrics.contains(info.id) ? 1 : 0;
            }
            summary.insert(QStringLiteral("trials"), measuredTrials);
            // A share can't leave [0, 1], whatever a small sample's interval says.
            if (info.unit == QStringLiteral("ratio") && summary.contains(QStringLiteral("ci95"))) {
                const QVariantList ci = summary.value(QStringLiteral("ci95")).toList();
                summary.insert(QStringLiteral("ci95"), QVariantList{std::clamp(ci.value(0).toDouble(), 0.0, 1.0), std::clamp(ci.value(1).toDouble(), 0.0, 1.0)});
            }
            metricSummaries.insert(info.id, summary);
        }
        summaries.insert(id, metricSummaries);
        const QVariantMap coverage = coverageOf(id);
        variantSummaries.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("label"), variant.value(QStringLiteral("label"))},
            {QStringLiteral("role"), variant.value(QStringLiteral("role"))},
            {QStringLiteral("hash"), variant.value(QStringLiteral("hash"))},
            {QStringLiteral("trials"), byUnit.value(id).size()},
            {QStringLiteral("completed"), coverage.value(QStringLiteral("evaluated"))},
            {QStringLiteral("failed"), coverage.value(QStringLiteral("failed"))},
            {QStringLiteral("coverage"), coverage},
            {QStringLiteral("metrics"), metricSummaries},
        });
    }

    // Held-out and confirmation cases confirm or refute, but only a complete
    // run does: an incomplete one is evidence of nothing (verdict incomplete,
    // evidence "incomplete"), whatever its split.
    const QString evidence = evidenceBasis == QStringLiteral("dev") ? evidenceExploratory
        : evidenceBasis == QStringLiteral("heldout") || evidenceBasis == QStringLiteral("confirm") ? evidenceConfirmatory
        : QStringList{evidenceExploratory, evidenceConfirmatory, evidenceDiagnostic}.contains(evidenceBasis) ? evidenceBasis
                                                                                                          : evidenceUnknown;
    const QString split = evidenceBasis;
    const bool heldOut = evidence == evidenceConfirmatory;
    bool everyComparisonComplete = true;
    const QVariantMap baseCoverage = coverageOf(baselineId);
    QVariantList comparisons;
    for (const QVariant &item : variants) {
        const QVariantMap variant = item.toMap();
        const QString id = variant.value(QStringLiteral("id")).toString();
        if (id == baselineId) {
            continue;
        }
        const QVariantMap coverage = coverageOf(id);

        // Matched units: the same case and repetition completed on both sides.
        QSet<QString> matched;
        for (auto it = byUnit.value(id).constBegin(); it != byUnit.value(id).constEnd(); ++it) {
            const auto base = byUnit.value(baselineId).constFind(it.key());
            if (it->status == QStringLiteral("completed") && base != byUnit.value(baselineId).constEnd() && base->status == QStringLiteral("completed")) {
                matched.insert(it.key());
            }
        }

        QVariantMap metricDeltas;
        QStringList improved;
        QStringList regressed;
        QStringList efficiencyImproved;
        QStringList efficiencyRegressed;
        QStringList efficiencyUnknown;
        QVariantMap primaryDelta;
        // Cases both sides answered on the primary metric: an efficiency
        // measure (tokens, cost) missing on some of them, because a provider
        // reported no usage, is unknown there, so it can't decide a verdict
        // from the cases where it happened to be reported.
        qsizetype primaryCases = 0;
        {
            const QMap<QString, double> a = caseMeans(baselineId, primary, &matched);
            const QMap<QString, double> b = caseMeans(id, primary, &matched);
            for (auto it = b.constBegin(); it != b.constEnd(); ++it) {
                primaryCases += a.contains(it.key()) ? 1 : 0;
            }
        }
        for (const MetricInfo &info : metricCatalog()) {
            const QMap<QString, double> a = caseMeans(baselineId, info.id, &matched);
            const QMap<QString, double> b = caseMeans(id, info.id, &matched);
            // Paired, case-level differences: one number per case both sides answered.
            QList<double> differences;
            double sumA = 0;
            double sumB = 0;
            for (auto it = b.constBegin(); it != b.constEnd(); ++it) {
                if (a.contains(it.key())) {
                    differences.append(it.value() - a.value(it.key()));
                    sumA += a.value(it.key());
                    sumB += it.value();
                }
            }
            const qsizetype n = differences.size();
            if (n == 0) {
                continue;
            }
            const double ma = sumA / double(n);
            const double mb = sumB / double(n);
            const double delta = meanOf(differences);
            double variance = 0;
            for (const double d : std::as_const(differences)) {
                variance += (d - delta) * (d - delta);
            }
            const double sd = n > 1 ? std::sqrt(variance / double(n - 1)) : 0.0;
            const double half = n > 1 ? tCritical(double(n - 1)) * sd / std::sqrt(double(n)) : std::numeric_limits<double>::infinity();
            const double low = delta - half;
            const double high = delta + half;
            const double effect = minimumEffect(info, ma);
            // Statistical: the interval excludes zero. Practical: the change is
            // at least the smallest one worth acting on. Both are needed.
            const bool significant = n >= 3 && (low > 0 || high < 0);
            const bool practical = std::abs(delta) >= effect;
            QString direction = QStringLiteral("same");
            const bool partial = info.group == QStringLiteral("efficiency") && n < primaryCases;
            if (partial) {
                direction = QStringLiteral("partial");
                efficiencyUnknown.append(info.id);
            } else if (significant && practical) {
                direction = (delta > 0) == info.higherIsBetter ? QStringLiteral("better") : QStringLiteral("worse");
                QStringList &bucket = info.group == QStringLiteral("efficiency")
                    ? (direction == QStringLiteral("better") ? efficiencyImproved : efficiencyRegressed)
                    : (direction == QStringLiteral("better") ? improved : regressed);
                if (info.group != QStringLiteral("reliability") || direction == QStringLiteral("worse")) {
                    bucket.append(info.id);
                }
            }
            const QVariantMap entry{
                {QStringLiteral("baseline"), round6(ma)},
                {QStringLiteral("candidate"), round6(mb)},
                {QStringLiteral("delta"), round6(delta)},
                {QStringLiteral("deltaCi95"), std::isfinite(half) ? QVariantList{round6(low), round6(high)} : QVariantList{}},
                {QStringLiteral("relative"), ma != 0 ? QVariant(round6(delta / std::abs(ma))) : QVariant()},
                {QStringLiteral("direction"), direction},
                {QStringLiteral("significant"), significant},
                {QStringLiteral("practical"), practical},
                {QStringLiteral("minimumEffect"), round6(effect)},
                {QStringLiteral("cases"), n},
                {QStringLiteral("n"), QVariantList{n, n}},
                {QStringLiteral("ofCases"), primaryCases},
            };
            metricDeltas.insert(info.id, entry);
            if (info.id == primary) {
                primaryDelta = entry;
            }
        }

        QVariantList gateResults;
        QStringList reasons;
        bool mandatoryFailed = false;
        bool gateFailed = false;
        QStringList unevaluatedGates;
        for (const QVariant &gate : gates) {
            const QVariantMap gateMap = gate.toMap();
            const QString metricId = gateMap.value(QStringLiteral("metric")).toString();
            QVariantMap paired;
            if (metricDeltas.contains(metricId)) {
                const QVariantMap d = metricDeltas.value(metricId).toMap();
                paired = {{QStringLiteral("delta"), d.value(QStringLiteral("delta"))}, {QStringLiteral("baselineMean"), d.value(QStringLiteral("baseline"))},
                          {QStringLiteral("candidateMean"), d.value(QStringLiteral("candidate"))}};
            }
            QVariantMap result = checkGate(gateMap, summaries.value(id).value(metricId).toMap(), paired);
            // Mandatory gates and judged or rated metrics are measured on
            // every evaluated trial; a gap (a judge error, unrated answers)
            // leaves the gate unevaluated instead of passing on the rest.
            // Case-specific checks (facts, citations) measure only the cases
            // that define them, so their gaps are expected.
            const int measuredTrials = summaries.value(id).value(metricId).toMap().value(QStringLiteral("trials")).toInt();
            const int evaluatedTrials = coverage.value(QStringLiteral("evaluated")).toInt();
            const bool everyTrial = gateMap.value(QStringLiteral("mandatory")).toBool() || metricId.startsWith(QStringLiteral("quality.judge."))
                                    || metricId.startsWith(QStringLiteral("quality.human."));
            if (everyTrial && result.value(QStringLiteral("passed")).isValid() && measuredTrials < evaluatedTrials) {
                const MetricInfo *info = metric(metricId);
                result.insert(QStringLiteral("passed"), QVariant());
                result.insert(QStringLiteral("reason"), QStringLiteral("%1 was measured on %2 of %3 evaluated trials.")
                                                            .arg(info ? info->label : metricId).arg(measuredTrials).arg(evaluatedTrials));
            }
            gateResults.append(result);
            if (!result.value(QStringLiteral("passed")).isValid()) {
                unevaluatedGates.append(result.value(QStringLiteral("reason")).toString());
            } else if (!result.value(QStringLiteral("passed")).toBool()) {
                gateFailed = true;
                mandatoryFailed = mandatoryFailed || gateMap.value(QStringLiteral("mandatory")).toBool();
                reasons.append(result.value(QStringLiteral("reason")).toString());
            }
        }

        // Paired per case on the primary metric (mean over matched repetitions).
        int wins = 0;
        int losses = 0;
        int ties = 0;
        QStringList lossCases;
        QStringList winCases;
        {
            const QMap<QString, double> a = caseMeans(baselineId, primary, &matched);
            const QMap<QString, double> b = caseMeans(id, primary, &matched);
            const bool higher = !primaryInfo || primaryInfo->higherIsBetter;
            for (auto it = b.constBegin(); it != b.constEnd(); ++it) {
                if (!a.contains(it.key())) {
                    continue;
                }
                const double diff = it.value() - a.value(it.key());
                if (std::abs(diff) < 1e-9) {
                    ++ties;
                } else if ((diff > 0) == higher) {
                    ++wins;
                    winCases.append(it.key());
                } else {
                    ++losses;
                    lossCases.append(it.key());
                }
            }
        }

        // Each case the candidate did worse on, with the trials behind it,
        // so a person or an AI can open exactly the evidence.
        QVariantList regressions;
        {
            const QMap<QString, double> a = caseMeans(baselineId, primary, &matched);
            const QMap<QString, double> b = caseMeans(id, primary, &matched);
            const auto trialsOf = [&](const QString &variantId, const QString &caseId) {
                QStringList ids;
                for (auto it = byUnit[variantId].constBegin(); it != byUnit[variantId].constEnd(); ++it) {
                    if (it->caseId == caseId && matched.contains(it.key()) && !it->trialId.isEmpty()) {
                        ids.append(it->trialId);
                    }
                }
                ids.sort();
                return ids;
            };
            for (const QString &caseId : std::as_const(lossCases)) {
                regressions.append(QVariantMap{
                    {QStringLiteral("caseId"), caseId},
                    {QStringLiteral("baseline"), a.value(caseId)},
                    {QStringLiteral("candidate"), b.value(caseId)},
                    {QStringLiteral("baselineTrials"), trialsOf(baselineId, caseId)},
                    {QStringLiteral("candidateTrials"), trialsOf(id, caseId)},
                });
            }
        }

        const auto labelsOf = [](const QStringList &ids) {
            QStringList labels;
            for (const QString &metricId : ids) {
                const MetricInfo *info = metric(metricId);
                labels.append(info ? info->label.toLower() : metricId);
            }
            return labels.join(QStringLiteral(", "));
        };
        const bool complete = coverage.value(QStringLiteral("complete")).toBool() && baseCoverage.value(QStringLiteral("complete")).toBool();
        const int matchedCases = primaryDelta.value(QStringLiteral("cases")).toInt();
        // Non-inferiority on the primary metric: the whole interval stays above
        // the allowed regression (the gate's, else the smallest effect).
        double margin = primaryInfo ? minimumEffect(*primaryInfo, primaryDelta.value(QStringLiteral("baseline")).toDouble()) : 0.01;
        for (const QVariant &gate : gates) {
            if (gate.toMap().value(QStringLiteral("metric")).toString() == primary && gate.toMap().value(QStringLiteral("op")).toString() == QStringLiteral("maxRegression")) {
                margin = gate.toMap().value(QStringLiteral("value")).toDouble();
            }
        }
        const QVariantList primaryCi = primaryDelta.value(QStringLiteral("deltaCi95")).toList();
        const bool higherPrimary = !primaryInfo || primaryInfo->higherIsBetter;
        const bool nonInferior = primaryCi.size() == 2
            && (higherPrimary ? primaryCi.value(0).toDouble() > -margin : primaryCi.value(1).toDouble() < margin);

        const bool primaryRatio = primaryInfo && primaryInfo->unit == QStringLiteral("ratio");
        const auto inUnits = [primaryRatio](double value) {
            return primaryRatio ? QStringLiteral("%1 points").arg(QString::number(round6(value * 100), 'g', 3)) : QString::number(round6(value), 'g', 4);
        };
        const QString primaryInterval = primaryCi.size() == 2 ? QStringLiteral("%1 to %2").arg(inUnits(primaryCi.value(0).toDouble()), inUnits(primaryCi.value(1).toDouble()))
                                                              : QStringLiteral("no interval");

        QString verdict;
        if (mandatoryFailed) {
            // A leak or a budget breach rejects, whatever else happened or is missing.
            verdict = verdictRejected;
        } else if (!complete) {
            verdict = verdictIncomplete;
            QStringList gaps;
            for (const auto &[side, map] : {std::pair<QString, QVariantMap>{QStringLiteral("baseline"), baseCoverage}, std::pair<QString, QVariantMap>{QStringLiteral("candidate"), coverage}}) {
                const int planned = map.value(QStringLiteral("planned")).toInt();
                const int evaluated = map.value(QStringLiteral("evaluated")).toInt();
                if (evaluated < planned || planned == 0) {
                    gaps.append(QStringLiteral("%1 %2 of %3 trials evaluated (%4 failed, %5 never ran, %6 unevaluated)")
                                    .arg(side).arg(evaluated).arg(planned).arg(map.value(QStringLiteral("failed")).toInt())
                                    .arg(map.value(QStringLiteral("missing")).toInt()).arg(map.value(QStringLiteral("unevaluated")).toInt()));
                }
            }
            reasons.prepend(QStringLiteral("Coverage is incomplete: %1. No verdict is drawn from a partial comparison.").arg(gaps.join(QStringLiteral("; "))));
        } else if (!unevaluatedGates.isEmpty()) {
            verdict = verdictIncomplete;
            reasons.append(QStringLiteral("A required measurement is missing: %1").arg(unevaluatedGates.join(QLatin1Char(' '))));
        } else if (gateFailed) {
            verdict = verdictRejected;
        } else if (matchedCases < 3) {
            verdict = verdictInsufficient;
            reasons.append(QStringLiteral("Only %1 matched case(s); at least 3 are needed.").arg(matchedCases));
        } else if (!regressed.isEmpty() && improved.isEmpty()) {
            verdict = verdictWorse;
            reasons.append(QStringLiteral("Quality regressed: %1.").arg(labelsOf(regressed)));
        } else if (!regressed.isEmpty() && !improved.isEmpty()) {
            verdict = verdictTradeoff;
            reasons.append(QStringLiteral("Better on %1; worse on %2.").arg(labelsOf(improved), labelsOf(regressed)));
        } else if (!improved.isEmpty() && !improved.contains(primary) && !nonInferior) {
            // A gain on a side measure (say, retrieval precision) while the
            // primary metric might have dropped is not "better": one metric
            // can be gamed at another's expense.
            verdict = verdictNoDifference;
            reasons.append(QStringLiteral("%1 improved, but the %2 interval (%3) can't rule out a drop of more than %4.")
                               .arg(labelsOf(improved), primaryInfo ? primaryInfo->label.toLower() : primary, primaryInterval, inUnits(margin)));
        } else if (!improved.isEmpty()) {
            verdict = verdictBetter;
            reasons.append(QStringLiteral("Quality improved: %1.").arg(labelsOf(improved)));
            if (!efficiencyRegressed.isEmpty()) {
                reasons.append(QStringLiteral("At a cost: %1.").arg(labelsOf(efficiencyRegressed)));
            }
        } else if (!efficiencyImproved.isEmpty() && efficiencyRegressed.isEmpty() && nonInferior) {
            // Cheaper or faster is never "better" by itself: it is reported as
            // its own verdict, and only when quality is shown not to be worse.
            verdict = verdictEfficient;
            reasons.append(QStringLiteral("No quality change, and the %1 interval (%2) rules out a drop of more than %3; more efficient: %4.")
                               .arg(primaryInfo ? primaryInfo->label.toLower() : primary, primaryInterval, inUnits(margin), labelsOf(efficiencyImproved)));
        } else if (!efficiencyImproved.isEmpty() && efficiencyRegressed.isEmpty()) {
            verdict = verdictNoDifference;
            reasons.append(QStringLiteral("More efficient (%1), but the %2 interval (%3) can't rule out a drop of more than %4.")
                               .arg(labelsOf(efficiencyImproved), primaryInfo ? primaryInfo->label.toLower() : primary, primaryInterval, inUnits(margin)));
        } else if (!efficiencyRegressed.isEmpty()) {
            verdict = efficiencyImproved.isEmpty() ? verdictWorse : verdictTradeoff;
            reasons.append(efficiencyImproved.isEmpty()
                               ? QStringLiteral("Same quality, less efficient: %1.").arg(labelsOf(efficiencyRegressed))
                               : QStringLiteral("Same quality; efficiency mixed (better: %1; worse: %2).")
                                     .arg(labelsOf(efficiencyImproved), labelsOf(efficiencyRegressed)));
        } else {
            verdict = verdictNoDifference;
        }
        if (!efficiencyUnknown.isEmpty()) {
            reasons.append(QStringLiteral("Unknown on some cases, because a provider reported no usage, so not compared: %1.").arg(labelsOf(efficiencyUnknown)));
        }

        // One line a person or an agent can quote: effect, uncertainty,
        // sample sizes and coverage, without reading the tables.
        QString summaryLine;
        {
            const bool ratio = primaryInfo && primaryInfo->unit == QStringLiteral("ratio");
            const auto show = [ratio](double value) {
                const QString sign = value > 0 ? QStringLiteral("+") : QString();
                return ratio ? sign + QString::number(round6(value * 100), 'f', 1) : sign + QString::number(round6(value), 'g', 4);
            };
            const QString name = primaryInfo ? primaryInfo->label : primary;
            if (primaryDelta.contains(QStringLiteral("delta"))) {
                const QVariantList ci = primaryDelta.value(QStringLiteral("deltaCi95")).toList();
                summaryLine = QStringLiteral("%1 %2%3%4 on %5 matched case(s)")
                                  .arg(name, show(primaryDelta.value(QStringLiteral("delta")).toDouble()), ratio ? QStringLiteral(" points") : QString(),
                                       ci.size() == 2 ? QStringLiteral(" (95% interval %1 to %2)").arg(show(ci.at(0).toDouble()), show(ci.at(1).toDouble())) : QString())
                                  .arg(matchedCases);
            } else {
                summaryLine = QStringLiteral("%1: no matched cases").arg(name);
            }
            const int plannedTrials = coverage.value(QStringLiteral("planned")).toInt() + baseCoverage.value(QStringLiteral("planned")).toInt();
            const int evaluatedTrials = coverage.value(QStringLiteral("evaluated")).toInt() + baseCoverage.value(QStringLiteral("evaluated")).toInt();
            summaryLine += QStringLiteral(", %1 matched trial pair(s); %2 of %3 planned trials evaluated; %4.")
                               .arg(matched.size())
                               .arg(evaluatedTrials)
                               .arg(plannedTrials)
                               .arg(!complete ? QStringLiteral("incomplete, so neither confirmatory nor exploratory")
                                    : heldOut   ? QStringLiteral("confirmatory (%1 cases)").arg(split == QStringLiteral("confirm") ? QStringLiteral("confirmation") : QStringLiteral("held-out"))
                                    : evidence == evidenceExploratory ? QStringLiteral("exploratory (development cases)")
                                    : evidence == evidenceDiagnostic  ? QStringLiteral("diagnostic (development and held-out cases mixed)")
                                                                      : QStringLiteral("of unknown standing (cases without a known split)"));
        }

        comparisons.append(QVariantMap{
            {QStringLiteral("summary"), summaryLine},
            {QStringLiteral("candidateId"), id},
            {QStringLiteral("label"), variant.value(QStringLiteral("label"))},
            {QStringLiteral("metrics"), metricDeltas},
            {QStringLiteral("gates"), gateResults},
            {QStringLiteral("verdict"), verdict},
            {QStringLiteral("reasons"), reasons},
            {QStringLiteral("improved"), improved},
            {QStringLiteral("regressed"), regressed},
            {QStringLiteral("efficiencyImproved"), efficiencyImproved},
            {QStringLiteral("efficiencyRegressed"), efficiencyRegressed},
            {QStringLiteral("wins"), wins},
            {QStringLiteral("losses"), losses},
            {QStringLiteral("ties"), ties},
            {QStringLiteral("winCases"), winCases},
            {QStringLiteral("lossCases"), lossCases},
            {QStringLiteral("regressions"), regressions},
            {QStringLiteral("matchedCases"), matchedCases},
            {QStringLiteral("matchedTrials"), matched.size()},
            {QStringLiteral("coverage"), coverage},
            {QStringLiteral("complete"), complete},
            {QStringLiteral("evidence"), !complete ? QStringLiteral("incomplete") : evidence},
        });
        everyComparisonComplete = everyComparisonComplete && complete;
    }

    return {
        {QStringLiteral("variants"), variantSummaries},
        {QStringLiteral("comparisons"), comparisons},
        {QStringLiteral("baselineId"), baselineId},
        {QStringLiteral("primaryMetric"), primary},
        {QStringLiteral("split"), split},
        {QStringLiteral("evidence"), !everyComparisonComplete ? QStringLiteral("incomplete") : evidence},
        {QStringLiteral("notes"), QStringList{
                                      QStringLiteral("Comparisons are paired: each candidate is compared with the baseline on the same cases and repetitions, repetitions are "
                                                     "averaged within a case, and 95% t intervals are taken over the per-case differences (n = cases, not trials)."),
                                      QStringLiteral("A difference counts only when it is statistically clear (the interval excludes zero, at least 3 cases) and practically "
                                                     "meaningful (at least 1 point for shares, 2% for efficiency, and 5 ms for timings)."),
                                      !everyComparisonComplete ? QStringLiteral("Incomplete: not every planned trial was evaluated, so these results confirm nothing and establish no winner. Resume the run.")
                                      : heldOut ? QStringLiteral("Held-out cases: these verdicts are confirmatory. Don't tune further against them.")
                                      : evidence == evidenceExploratory
                                          ? QStringLiteral("Development cases: these verdicts are exploratory. Confirm a result on held-out cases before relying on it.")
                                      : evidence == evidenceDiagnostic
                                          ? QStringLiteral("Development and held-out cases mixed: these verdicts are diagnostic only. They confirm nothing, and the Lab proposes no tuning from them.")
                                          : QStringLiteral("Some cases have no known split: these verdicts are of unknown standing. They confirm nothing, and the Lab proposes no tuning from them."),
                                  }},
    };
}
}
