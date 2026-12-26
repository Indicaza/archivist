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

// Records a finished Lab run's results (results.json) as the evaluation of
// the candidate it ran. Refuses results of another candidate or request.
QVariantMap recordEvaluation(CoreDatabase &database, const QString &requestId, const QVariantMap &results, const QVariantMap &run);

// A person's promotion. Refuses without an evaluation, or when the
// evaluation broke a mandatory gate (privacy, budgets). Returns the request.
QVariantMap promote(CoreDatabase &database, const QString &requestId, const QString &exportDirectory = {});
}
