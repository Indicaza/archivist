#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

class CoreDatabase;

// Durable records of capability maintenance (IMPROVEMENT.md): the
// Quartermaster's findings and the Toolsmith's improvement requests.
//
// A finding is one row per fingerprint; a review refreshes its evidence and
// last-seen time but never reopens one a person dismissed.
//
// A request moves open -> approved | declined | withdrawn; an approved one
// gets a candidate (candidate), an evaluation (evaluated) and, only by a
// person, promotion (promoted). Filing the same request again while it is
// still undecided or in progress adds an occurrence and its evidence instead
// of a second row.
namespace ImprovementStore
{
struct Finding
{
    QString kind;     // failing-tool | invalid-arguments | repeated-calls | ...
    QString subject;  // a tool id, skill name or sequence
    QString severity; // info | warning | problem
    QString title;
    QString detail;
    QVariantMap evidence;
    QString fingerprint;
};

// -> the stored finding (toMap shape below).
QVariantMap upsertFinding(CoreDatabase &database, const Finding &finding);
// [{id, kind, subject, severity, status, title, detail, evidence, fingerprint,
//   requestId, firstSeenAt, lastSeenAt}], newest first; "" = every status.
[[nodiscard]] QVariantList findings(CoreDatabase &database, const QString &status = {});
[[nodiscard]] std::optional<QVariantMap> finding(CoreDatabase &database, const QString &id);
// dismissed | open | resolved. Throws CoreError for an unknown id or status.
QVariantMap setFindingStatus(CoreDatabase &database, const QString &id, const QString &status);

inline const QStringList requestKinds{QStringLiteral("new-skill"), QStringLiteral("improve-skill"), QStringLiteral("new-tool"),
                                      QStringLiteral("improve-tool"), QStringLiteral("new-integration")};

// input: {kind, subject, title, outcome, limitation, alternatives, suggestion,
//         benefit, evidence [..], requestedBy, findingId}
// -> {request, duplicate}. Throws CoreError on invalid input.
QVariantMap fileRequest(CoreDatabase &database, const QVariantMap &input);
// [{id, kind, subject, status, title, outcome, limitation, alternatives,
//   suggestion, benefit, evidence, occurrences, requestedBy, findingId,
//   candidate, evaluation, decidedAt, createdAt, updatedAt}]
[[nodiscard]] QVariantList requests(CoreDatabase &database, const QString &status = {});
[[nodiscard]] std::optional<QVariantMap> request(CoreDatabase &database, const QString &id);
// A person's decision: approve | decline | withdraw (open requests only).
QVariantMap decide(CoreDatabase &database, const QString &id, const QString &decision);
// Toolsmith steps; each checks the request's current status.
QVariantMap attachCandidate(CoreDatabase &database, const QString &id, const QVariantMap &candidate);
// The evaluation as the Lab's records show it (Toolsmith::reconcile writes
// it): status evaluated when `evaluated` (a completed run with results),
// else candidate. Refuses an evaluation of another candidate hash.
QVariantMap updateEvaluation(CoreDatabase &database, const QString &id, const QVariantMap &evaluation, bool evaluated);
QVariantMap markPromoted(CoreDatabase &database, const QString &id, const QVariantMap &promotion);
}
