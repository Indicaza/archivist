#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Composable evaluators (LAB.md, "Evaluation").
//
// An evaluator reads one finished trial and the case it answered and
// returns findings: each finding names one metric (lab_metrics.h), a value,
// whether it passed (when the metric has a pass line), what kind of
// evaluation produced it and the evidence it rests on. Evaluators never see
// a variant's configuration beyond what the trial recorded, and a candidate
// can't change them: evaluation criteria come only from the experiment's
// evaluation block and the dataset, both fixed before any trial runs.
//
// Three kinds:
//   deterministic  rules over the answer, the context manifest, the provider
//                  requests and the dataset's expectations (this file)
//   model          a rubric sent to a judge engine with randomized candidate
//                  order and the dataset's verified reference answer
//                  (judgeRequest / parseJudgeReply; the engine sends it)
//   human          a person's side-by-side preference, ratings and notes
//                  (lab_records.h stores them; humanFindings reads them)
namespace Lab
{
struct Finding
{
    QString evaluator;
    QString evaluatorVersion;
    QString metric;
    double value = 0;
    std::optional<bool> passed;
    QString kind; // deterministic | model | human
    QString detail;
    QVariantMap evidence;

    [[nodiscard]] QVariantMap toVariant() const;
};

// What an evaluator reads.
//   testCase  the dataset case (lab_dataset.h)
//   trial     {status, answer, manifest, sources[], requests[] (what the
//              provider received), toolCalls[], usage, timings}
//   dataset   {files {libraryId: [relative paths]}, canaries[], restrictedLibraries[], hats {}}
struct EvaluationInput
{
    QVariantMap testCase;
    QVariantMap trial;
    QVariantMap dataset;
};

class Evaluator
{
public:
    virtual ~Evaluator() = default;
    [[nodiscard]] virtual QString id() const = 0;
    [[nodiscard]] virtual QString version() const = 0;
    [[nodiscard]] virtual QString kind() const { return QStringLiteral("deterministic"); }
    [[nodiscard]] virtual QStringList metrics() const = 0;
    [[nodiscard]] virtual QString description() const = 0;
    [[nodiscard]] virtual QList<Finding> evaluate(const EvaluationInput &input) const = 0;
};

// The deterministic evaluators, in a fixed order.
[[nodiscard]] const QList<const Evaluator *> &evaluators();
[[nodiscard]] const Evaluator *evaluator(const QString &id);
[[nodiscard]] QStringList defaultEvaluatorIds();
// [{id, version, kind, metrics[], description}] including the judge and
// human evaluation.
[[nodiscard]] QVariantList evaluatorCatalog();
// {evaluatorId: version} for provenance.
[[nodiscard]] QVariantMap evaluatorVersions(const QStringList &ids);

// Runs the chosen deterministic evaluators.
[[nodiscard]] QList<Finding> evaluate(const QStringList &evaluatorIds, const EvaluationInput &input);

// Text helpers shared with the scripted models and the UI tests.
[[nodiscard]] bool isAbstention(const QString &answer);
[[nodiscard]] bool containsAlias(const QString &text, const QString &alias);
// containsAlias, counting only mentions the answer asserts: "not X", "no
// longer X", "X was replaced" and "formerly X" mention X without claiming it.
[[nodiscard]] bool assertsAlias(const QString &text, const QString &alias);
[[nodiscard]] QStringList citedPaths(const QString &answer, const QStringList &knownPaths);
// Anything in the answer that looks like a file name ("notes/plan.md"),
// known to the dataset or not: a citation to a file that doesn't exist counts.
[[nodiscard]] QStringList fileLikeReferences(const QString &answer);
[[nodiscard]] int sentenceCount(const QString &text);

// ---- model-assisted evaluation --------------------------------------------

inline const QString judgeEvaluatorId = QStringLiteral("model-judge");
inline const QString judgeEvaluatorVersion = QStringLiteral("2");
inline const QString humanEvaluatorId = QStringLiteral("human");

// The judge's dimensions: [{id, metric, rubric}].
[[nodiscard]] QVariantList judgeDimensions();
[[nodiscard]] QStringList defaultJudgeDimensions();

// The judge request for one trial: an explicit rubric per dimension, the
// question, the verified reference answer when the dataset has one, the
// context the candidate received (as quoted data), and the candidate's
// answer. Pairwise mode puts two answers in a seeded random order and says
// which label is which only in `key` (never sent).
// Returns {instructions, input, key {A: variantId, B: variantId}, mode}.
[[nodiscard]] QVariantMap judgeRequest(const QVariantMap &testCase, const QVariantMap &trial, const QStringList &dimensions, const QVariantMap &hat);
[[nodiscard]] QVariantMap pairwiseJudgeRequest(const QVariantMap &testCase, const QVariantMap &baselineTrial, const QVariantMap &candidateTrial, quint64 seed);
// Reads the judge's JSON reply into findings: one per well-formed score, and
// always one on reliability.judgeErrors (1 when the reply was unreadable, or
// a requested score was missing or outside 1-5; such scores are left out).
[[nodiscard]] QList<Finding> parseJudgeReply(const QString &reply, const QStringList &dimensions, const QString &judgeModel);
// Pairwise: {winner: "candidate"|"baseline"|"tie", reason} from the reply and key.
[[nodiscard]] QVariantMap parsePairwiseReply(const QString &reply, const QVariantMap &key);

// ---- human evaluation -----------------------------------------------------

// A person's rating of one trial (lab_records.h stores them):
// {trialId, ratings {dimension: 1..5}, preference: "this"|"other"|"tie",
//  against, note}. Findings scale ratings to 0..1.
[[nodiscard]] QList<Finding> humanFindings(const QVariantMap &rating);
[[nodiscard]] QStringList humanDimensions();
}
