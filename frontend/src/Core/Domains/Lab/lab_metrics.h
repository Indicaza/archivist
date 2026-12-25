#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// What the lab measures, and how variants are compared (LAB.md).
//
// Every trial yields a flat map of metric id -> number. Quality metrics are
// 0..1 (higher is better) and stay separate: nothing is folded into one
// score. Efficiency metrics carry units and say whether they were measured
// or estimated. Reliability metrics count failures, and the privacy ones
// (leaks, forbidden sources) are acceptance gates of their own: a cheaper
// or faster candidate never wins by leaking or by being wrong.
namespace Lab
{
struct MetricInfo
{
    QString id;
    QString group;     // quality | efficiency | reliability
    QString label;
    QString unit;      // "ratio", "tokens", "ms", "usd-micros", "count"
    bool higherIsBetter = true;
    // measured: observed by the lab or reported by a provider. estimated:
    // computed from list prices or character counts. judged: a model's (or
    // the scripted judge's) rubric score. human: a person's rating.
    QString kind;
    QString description;
};

[[nodiscard]] const QList<MetricInfo> &metricCatalog();
[[nodiscard]] const MetricInfo *metric(const QString &id);
[[nodiscard]] QVariantList metricCatalogVariant();

// Summary statistics of one metric over the trials that report it:
// {n, mean, sd, min, max, median, ci95 [low, high]}. Empty input: {n: 0}.
[[nodiscard]] QVariantMap summarize(const QList<double> &values);

// One gate: {metric, op: "max"|"min"|"maxRegression", value}. `observed` is
// the candidate's summary, `baseline` the baseline's. Returns {metric, op,
// value, observed, passed, reason}.
[[nodiscard]] QVariantMap checkGate(const QVariantMap &gate, const QVariantMap &observed, const QVariantMap &baseline);
[[nodiscard]] QVariantList defaultGates();
// Gates no experiment can drop or loosen: no privacy leaks, no budget breach.
[[nodiscard]] QVariantList mandatoryGates();

// Aggregates trial records (lab_trial.h shape, with `metrics` and
// `variantId`, `caseId`, `status`) per variant, compares each candidate with
// the baseline and applies the gates:
// {variants: [{id, label, role, trials, completed, failed, metrics {id: summary}}],
//  comparisons: [{candidateId, metrics {id: {baseline, candidate, delta,
//     deltaCi95, relative, betterOrWorse}}, gates [], verdict, reasons[],
//     wins, losses, ties (paired per case on the primary metric)}],
//  primaryMetric, notes[]}
// `planned` ([{variantId, caseId, repetition}]) is the coverage denominator;
// `split` marks the verdicts exploratory (dev) or confirmatory (heldout,
// confirm); an incomplete run is evidence "incomplete" whatever its split.
[[nodiscard]] QVariantMap aggregate(const QVariantList &variants, const QVariantList &trials, const QVariantMap &evaluation,
                                    const QVariantList &planned = {}, const QString &split = {});

// Verdicts, strongest first.
inline const QString verdictBetter = QStringLiteral("better");
inline const QString verdictWorse = QStringLiteral("worse");
inline const QString verdictTradeoff = QStringLiteral("trade-off");
inline const QString verdictNoDifference = QStringLiteral("no clear difference");
inline const QString verdictRejected = QStringLiteral("rejected");
inline const QString verdictInsufficient = QStringLiteral("not enough evidence");
// Coverage is incomplete or a required measurement is missing: no verdict.
inline const QString verdictIncomplete = QStringLiteral("incomplete");
// Quality shown not to be worse, and cheaper or faster. Never "better".
inline const QString verdictEfficient = QStringLiteral("more efficient");
}
