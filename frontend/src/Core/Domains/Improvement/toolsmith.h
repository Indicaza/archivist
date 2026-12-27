#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

class CoreDatabase;

// The Toolsmith workflow for skills (IMPROVEMENT.md, "Toolsmith"):
//
//   approved request -> candidate SKILL.md (inactive: under the Lab folder,
//   never in the person's skills) -> Lab experiment without and with it ->
//   evaluation recorded on the request -> a person promotes it.
//
// Nothing here makes a candidate active. Promotion is a person's step and
// is not offered to agents: a new skill or an improved one of the person's
// own becomes the person's skill; an improved built-in skill is exported as
// files for a pull request, because built-in skills are trusted code.
namespace Toolsmith
{
// Where candidates live: <labRoot>/skill-candidates/<request id>/<name>.
[[nodiscard]] QString candidatesDirectory(const QString &labRoot, const QString &requestId);

// Writes and validates the candidate for an approved new-skill or
// improve-skill request and attaches it. The name must not be a skill that
// already exists (an improvement is named like "<skill>-v2"), so the
// candidate can't shadow what it competes with. Throws CoreError.
QVariantMap proposeSkill(CoreDatabase &database, const QString &labRoot, const QString &requestId, const QString &name, const QString &description,
                         const QString &instructions);

struct Evaluation
{
    QString datasetId = QStringLiteral("archivist-tools");
    int datasetVersion = 1;
    QString split = QStringLiteral("dev");
    QString provider = QStringLiteral("mock"); // mock or local: never a paid engine
    QString model = QStringLiteral("mock-agentic");
    QString toolProfile;                        // empty: from the model's name
    QStringList permissions{QStringLiteral("library.read")};
    int repetitions = 1;
    QString primaryMetric = QStringLiteral("quality.correctness");
};

// The experiment that evaluates the request's candidate: the baseline has
// the skill it would improve (or none), the candidate variant has the
// candidate instead. Only free engines. Throws CoreError.
[[nodiscard]] QVariantMap experimentFor(const QVariantMap &request, const Evaluation &evaluation);

// Starts the evaluation of the request's current candidate: freezes the
// experiment as a Lab run (Lab::createRun) and records it on the request.
// The caller launches the run the way every Lab run is launched (the app's
// `archivist-lab execute`, or Lab::Engine). Refuses while one is running.
// Returns the run id. Throws CoreError.
QString startEvaluation(CoreDatabase &database, const QString &labRoot, const QString &requestId, const Evaluation &evaluation = {});

// Brings each candidate's evaluation up to date with the Lab's own records,
// whoever started the run (the Toolbox, an Agent's lab tools, archivist-lab).
// A run belongs to a request by the definition's skillCandidates (the
// request id) and to a candidate by the name and hash the run loaded. The
// newest run of the current candidate is the evaluation; runs of an earlier
// candidate are history and never validate the new one. Withdrawn, declined
// and promoted requests aren't touched. Idempotent: returns the requests it
// changed. Call it when the Lab view or the Toolbox refreshes and when a
// run finishes.
QStringList reconcile(CoreDatabase &database, const QString &labRoot);

// Whether a person may promote the request's candidate, decided here and
// only here (promote() enforces it; the Toolbox shows it).
//   blockers   never overridable: no finished run, an incomplete or
//              interrupted or cancelled one, missing or unevaluated trials,
//              a missing, unevaluated or failed mandatory gate (privacy,
//              budgets), a candidate changed since or a run of another one,
//              a run that isn't this request's experiment or whose variants
//              don't compare without and with the candidate, a withdrawn
//              request
//   decisions  limits a person may accept explicitly: the Lab found no
//              improvement (its verdict is kept as is), or the evidence is
//              from scripted models only
struct Eligibility
{
    bool eligible = false;      // no blockers
    bool needsDecision = false; // decisions to accept
    QVariantList blockers;      // [{code, message}]
    QVariantList decisions;     // [{code, message}]
    QString verdict;
    QString evidence;           // exploratory | confirmatory | diagnostic | incomplete | unknown
    bool scripted = false;
    [[nodiscard]] QVariantMap toMap() const;
};
[[nodiscard]] Eligibility eligibility(CoreDatabase &database, const QString &labRoot, const QString &requestId);

// A person's promotion. Refused while eligibility() has blockers, and while
// it has decisions unless `decision` is {accept: true, note}; the original
// verdict, the evidence and the accepted limits are kept with the promotion.
// Returns the request.
QVariantMap promote(CoreDatabase &database, const QString &labRoot, const QString &requestId, const QString &exportDirectory = {},
                    const QVariantMap &decision = {});
}
