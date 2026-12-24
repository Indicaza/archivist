#include "Core/Domains/Lab/lab_metrics.h"

#include <QHash>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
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
        r("reliability.failed", "Failed runs", "The run failed, was cancelled, or timed out."),
        r("reliability.retries", "Retries", "Requests the provider client sent again."),
        r("reliability.invalidOutputs", "Invalid outputs", "Empty answers, or judge replies that weren't the requested JSON."),
        r("reliability.toolFailures", "Tool failures", "Tool calls that returned an error."),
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

QVariantMap checkGate(const QVariantMap &gate, const QVariantMap &observed, const QVariantMap &baseline)
{
    const QString id = gate.value(QStringLiteral("metric")).toString();
    const QString op = gate.value(QStringLiteral("op")).toString();
    const double value = gate.value(QStringLiteral("value")).toDouble();
    QVariantMap result{{QStringLiteral("metric"), id}, {QStringLiteral("op"), op}, {QStringLiteral("value"), value},
                       {QStringLiteral("label"), gate.value(QStringLiteral("label"))}};
    const MetricInfo *info = metric(id);
    if (observed.value(QStringLiteral("n")).toInt() == 0) {
        result.insert(QStringLiteral("passed"), QVariant());
        result.insert(QStringLiteral("reason"), QStringLiteral("No trial reported %1.").arg(id));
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
    const QString name = info ? info->label : id;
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
        const double base = baseline.value(QStringLiteral("mean")).toDouble();
        const bool higher = !info || info->higherIsBetter;
        const double regression = higher ? base - candidate : candidate - base;
        result.insert(QStringLiteral("baseline"), base);
        passed = baseline.value(QStringLiteral("n")).toInt() == 0 || regression <= value + 1e-12;
        reason = passed ? QString() : QStringLiteral("%1 fell %2 (allowed %3).").arg(name, show(round6(regression)), show(value));
    }
    result.insert(QStringLiteral("passed"), passed);
    result.insert(QStringLiteral("reason"), reason);
    return result;
}

QVariantMap aggregate(const QVariantList &variants, const QVariantList &trials, const QVariantMap &evaluation)
{
    const QString primary = evaluation.value(QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")).toString();
    const QVariantList gates = evaluation.contains(QStringLiteral("gates")) ? evaluation.value(QStringLiteral("gates")).toList() : defaultGates();

    // variant -> metric -> values; variant -> case -> primary values.
    QHash<QString, QMap<QString, QList<double>>> values;
    QHash<QString, QHash<QString, QList<double>>> perCase;
    QHash<QString, int> counts;
    QHash<QString, int> completed;
    QHash<QString, int> failed;
    for (const QVariant &item : trials) {
        const QVariantMap trial = item.toMap();
        const QString variantId = trial.value(QStringLiteral("variantId")).toString();
        counts[variantId] += 1;
        const QString status = trial.value(QStringLiteral("status")).toString();
        if (status == QStringLiteral("completed")) {
            completed[variantId] += 1;
        } else if (status != QStringLiteral("skipped")) {
            failed[variantId] += 1;
        }
        const QVariantMap metrics = trial.value(QStringLiteral("metrics")).toMap();
        for (auto it = metrics.constBegin(); it != metrics.constEnd(); ++it) {
            if (it.value().isValid() && !it.value().isNull()) {
                values[variantId][it.key()].append(it.value().toDouble());
            }
        }
        if (metrics.contains(primary)) {
            perCase[variantId][trial.value(QStringLiteral("caseId")).toString()].append(metrics.value(primary).toDouble());
        }
    }

    QVariantList variantSummaries;
    QHash<QString, QVariantMap> summaries;
    QString baselineId;
    for (const QVariant &item : variants) {
        const QVariantMap variant = item.toMap();
        const QString id = variant.value(QStringLiteral("id")).toString();
        if (variant.value(QStringLiteral("role")).toString() == QStringLiteral("baseline")) {
            baselineId = id;
        }
        QVariantMap metricSummaries;
        const QMap<QString, QList<double>> &byMetric = values[id];
        for (auto it = byMetric.constBegin(); it != byMetric.constEnd(); ++it) {
            QVariantMap summary = summarize(it.value());
            // A share can't leave [0, 1], whatever a small sample's interval says.
            const MetricInfo *info = metric(it.key());
            if (info && info->unit == QStringLiteral("ratio") && summary.contains(QStringLiteral("ci95"))) {
                const QVariantList ci = summary.value(QStringLiteral("ci95")).toList();
                summary.insert(QStringLiteral("ci95"), QVariantList{std::clamp(ci.value(0).toDouble(), 0.0, 1.0), std::clamp(ci.value(1).toDouble(), 0.0, 1.0)});
            }
            metricSummaries.insert(it.key(), summary);
        }
        summaries.insert(id, metricSummaries);
        variantSummaries.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("label"), variant.value(QStringLiteral("label"))},
            {QStringLiteral("role"), variant.value(QStringLiteral("role"))},
            {QStringLiteral("hash"), variant.value(QStringLiteral("hash"))},
            {QStringLiteral("trials"), counts.value(id)},
            {QStringLiteral("completed"), completed.value(id)},
            {QStringLiteral("failed"), failed.value(id)},
            {QStringLiteral("metrics"), metricSummaries},
        });
    }

    QVariantList comparisons;
    const QVariantMap baseSummaries = summaries.value(baselineId);
    for (const QVariant &item : variants) {
        const QVariantMap variant = item.toMap();
        const QString id = variant.value(QStringLiteral("id")).toString();
        if (id == baselineId) {
            continue;
        }
        const QVariantMap candidate = summaries.value(id);
        QVariantMap metricDeltas;
        QStringList improved;
        QStringList regressed;
        QStringList efficiencyImproved;
        QStringList efficiencyRegressed;
        for (const MetricInfo &info : metricCatalog()) {
            const QVariantMap a = baseSummaries.value(info.id).toMap();
            const QVariantMap b = candidate.value(info.id).toMap();
            const int na = a.value(QStringLiteral("n")).toInt();
            const int nb = b.value(QStringLiteral("n")).toInt();
            if (na == 0 || nb == 0) {
                continue;
            }
            const double ma = a.value(QStringLiteral("mean")).toDouble();
            const double mb = b.value(QStringLiteral("mean")).toDouble();
            const double sa = a.value(QStringLiteral("sd")).toDouble();
            const double sb = b.value(QStringLiteral("sd")).toDouble();
            const double delta = mb - ma;
            // Welch's interval for the difference of means.
            const double va = sa * sa / na;
            const double vb = sb * sb / nb;
            const double se = std::sqrt(va + vb);
            double degrees = 1e9;
            if (se > 0) {
                const double denominator = (na > 1 ? va * va / (na - 1) : 0) + (nb > 1 ? vb * vb / (nb - 1) : 0);
                degrees = denominator > 0 ? (va + vb) * (va + vb) / denominator : 1e9;
            }
            const double half = se > 0 ? tCritical(degrees) * se : 0.0;
            const double low = delta - half;
            const double high = delta + half;
            const double effect = minimumEffect(info, ma);
            QString direction = QStringLiteral("same");
            const bool clear = (low > 0 || high < 0) && std::abs(delta) >= effect;
            if (clear) {
                const bool up = delta > 0;
                direction = up == info.higherIsBetter ? QStringLiteral("better") : QStringLiteral("worse");
            }
            if (direction != QStringLiteral("same")) {
                QStringList &bucket = info.group == QStringLiteral("efficiency")
                    ? (direction == QStringLiteral("better") ? efficiencyImproved : efficiencyRegressed)
                    : (direction == QStringLiteral("better") ? improved : regressed);
                bucket.append(info.id);
            }
            metricDeltas.insert(info.id, QVariantMap{
                                             {QStringLiteral("baseline"), round6(ma)},
                                             {QStringLiteral("candidate"), round6(mb)},
                                             {QStringLiteral("delta"), round6(delta)},
                                             {QStringLiteral("deltaCi95"), QVariantList{round6(low), round6(high)}},
                                             {QStringLiteral("relative"), ma != 0 ? QVariant(round6(delta / std::abs(ma))) : QVariant()},
                                             {QStringLiteral("direction"), direction},
                                             {QStringLiteral("n"), QVariantList{na, nb}},
                                         });
        }

        QVariantList gateResults;
        QStringList reasons;
        bool gateFailed = false;
        for (const QVariant &gate : gates) {
            const QString metricId = gate.toMap().value(QStringLiteral("metric")).toString();
            const QVariantMap result = checkGate(gate.toMap(), candidate.value(metricId).toMap(), baseSummaries.value(metricId).toMap());
            gateResults.append(result);
            if (result.value(QStringLiteral("passed")).isValid() && !result.value(QStringLiteral("passed")).toBool()) {
                gateFailed = true;
                reasons.append(result.value(QStringLiteral("reason")).toString());
            }
        }

        // Paired per case on the primary metric (mean over repetitions).
        int wins = 0;
        int losses = 0;
        int ties = 0;
        const MetricInfo *primaryInfo = metric(primary);
        const bool higher = !primaryInfo || primaryInfo->higherIsBetter;
        const QHash<QString, QList<double>> &baseCases = perCase[baselineId];
        const QHash<QString, QList<double>> &candidateCases = perCase[id];
        for (auto it = candidateCases.constBegin(); it != candidateCases.constEnd(); ++it) {
            if (!baseCases.contains(it.key())) {
                continue;
            }
            const auto meanOf = [](const QList<double> &list) { return std::accumulate(list.begin(), list.end(), 0.0) / std::max<qsizetype>(1, list.size()); };
            const double diff = meanOf(it.value()) - meanOf(baseCases.value(it.key()));
            if (std::abs(diff) < 1e-9) {
                ++ties;
            } else if ((diff > 0) == higher) {
                ++wins;
            } else {
                ++losses;
            }
        }

        // Reasons are for people: name metrics by their labels, in lower case.
        const auto labelsOf = [](const QStringList &ids) {
            QStringList labels;
            for (const QString &metricId : ids) {
                const MetricInfo *info = metric(metricId);
                labels.append(info ? info->label.toLower() : metricId);
            }
            return labels.join(QStringLiteral(", "));
        };
        QString verdict;
        const int candidateCompleted = completed.value(id);
        const int baseCompleted = completed.value(baselineId);
        if (gateFailed) {
            verdict = verdictRejected;
        } else if (candidateCompleted < 3 || baseCompleted < 3) {
            verdict = verdictInsufficient;
            reasons.append(QStringLiteral("Fewer than 3 completed trials on one side."));
        } else if (!regressed.isEmpty() && improved.isEmpty()) {
            verdict = verdictWorse;
            reasons.append(QStringLiteral("Quality regressed: %1.").arg(labelsOf(regressed)));
        } else if (!regressed.isEmpty() && !improved.isEmpty()) {
            verdict = verdictTradeoff;
            reasons.append(QStringLiteral("Better on %1; worse on %2.").arg(labelsOf(improved), labelsOf(regressed)));
        } else if (!improved.isEmpty()) {
            verdict = verdictBetter;
            reasons.append(QStringLiteral("Quality improved: %1.").arg(labelsOf(improved)));
            if (!efficiencyRegressed.isEmpty()) {
                reasons.append(QStringLiteral("At a cost: %1.").arg(labelsOf(efficiencyRegressed)));
            }
        } else if (!efficiencyImproved.isEmpty() && efficiencyRegressed.isEmpty()) {
            verdict = verdictBetter;
            reasons.append(QStringLiteral("Same quality, more efficient: %1.").arg(labelsOf(efficiencyImproved)));
        } else if (!efficiencyImproved.isEmpty() || !efficiencyRegressed.isEmpty()) {
            verdict = efficiencyImproved.isEmpty() ? verdictWorse : verdictTradeoff;
            reasons.append(efficiencyImproved.isEmpty()
                               ? QStringLiteral("Same quality, less efficient: %1.").arg(labelsOf(efficiencyRegressed))
                               : QStringLiteral("Same quality; efficiency mixed (better: %1; worse: %2).")
                                     .arg(labelsOf(efficiencyImproved), labelsOf(efficiencyRegressed)));
        } else {
            verdict = verdictNoDifference;
        }

        comparisons.append(QVariantMap{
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
        });
    }

    return {
        {QStringLiteral("variants"), variantSummaries},
        {QStringLiteral("comparisons"), comparisons},
        {QStringLiteral("baselineId"), baselineId},
        {QStringLiteral("primaryMetric"), primary},
        {QStringLiteral("notes"), QStringList{
                                      QStringLiteral("Intervals are 95% t intervals over trials (Welch for differences); repetitions of one case are not independent of each other, so treat them as a lower bound on uncertainty."),
                                      QStringLiteral("A difference counts only when its interval excludes zero and it is at least 1 point (ratios) or 2% (efficiency; timings also need 5 ms)."),
                                  }},
    };
}
}
