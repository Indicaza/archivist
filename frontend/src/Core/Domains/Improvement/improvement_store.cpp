#include "improvement_store.h"

#include "Core/Database/core_database.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace ImprovementStore
{
namespace
{
using namespace CoreValues;

const QString findingColumns = QStringLiteral(
    "id, kind, subject, severity, status, title, detail, evidence, fingerprint, request_id, first_seen_at, last_seen_at");
const QString requestColumns = QStringLiteral(
    "id, kind, subject, status, title, outcome, limitation, alternatives, suggestion, benefit, evidence, occurrences, requested_by, "
    "finding_id, candidate, evaluation, decided_at, created_at, updated_at");

// Statuses in which a second filing is the same request.
const QStringList liveStatuses{QStringLiteral("open"), QStringLiteral("approved"), QStringLiteral("candidate"), QStringLiteral("evaluated")};

QVariantMap findingFromRow(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("subject"), row.value(QStringLiteral("subject"))},
        {QStringLiteral("severity"), row.value(QStringLiteral("severity"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("title"), row.value(QStringLiteral("title"))},
        {QStringLiteral("detail"), row.value(QStringLiteral("detail"))},
        {QStringLiteral("evidence"), JsonValues::parseObject(row.value(QStringLiteral("evidence")).toString())},
        {QStringLiteral("fingerprint"), row.value(QStringLiteral("fingerprint"))},
        {QStringLiteral("requestId"), nullable(row.value(QStringLiteral("request_id")))},
        {QStringLiteral("firstSeenAt"), row.value(QStringLiteral("first_seen_at"))},
        {QStringLiteral("lastSeenAt"), row.value(QStringLiteral("last_seen_at"))},
    };
}

QVariantMap requestFromRow(const QVariantMap &row)
{
    QVariantMap out;
    for (const auto &[column, key] : std::initializer_list<std::pair<const char *, const char *>>{
             {"id", "id"}, {"kind", "kind"}, {"subject", "subject"}, {"status", "status"}, {"title", "title"}, {"outcome", "outcome"},
             {"limitation", "limitation"}, {"alternatives", "alternatives"}, {"suggestion", "suggestion"}, {"benefit", "benefit"},
             {"occurrences", "occurrences"}, {"requested_by", "requestedBy"}, {"created_at", "createdAt"}, {"updated_at", "updatedAt"}}) {
        out.insert(QString::fromLatin1(key), row.value(QString::fromLatin1(column)));
    }
    out.insert(QStringLiteral("evidence"), JsonValues::parse(row.value(QStringLiteral("evidence")).toString()).toList());
    out.insert(QStringLiteral("candidate"), JsonValues::parseObject(row.value(QStringLiteral("candidate")).toString()));
    out.insert(QStringLiteral("evaluation"), JsonValues::parseObject(row.value(QStringLiteral("evaluation")).toString()));
    out.insert(QStringLiteral("findingId"), nullable(row.value(QStringLiteral("finding_id"))));
    out.insert(QStringLiteral("decidedAt"), nullable(row.value(QStringLiteral("decided_at"))));
    return out;
}

QString text(const QVariantMap &input, const QString &key, int maximum, bool required)
{
    const QString value = input.value(key).toString().trimmed();
    if (required && value.isEmpty()) {
        throw CoreError(QStringLiteral("A request needs %1.").arg(key));
    }
    if (value.size() > maximum) {
        throw CoreError(QStringLiteral("The request's %1 is longer than %2 characters.").arg(key).arg(maximum));
    }
    return value;
}

// Same kind, same subject, same words in the title (in any order): the
// same request. Short words and punctuation don't count.
QString requestFingerprint(const QString &kind, const QString &subject, const QString &title)
{
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]{3,}"));
    QStringList words;
    for (auto it = word.globalMatch(title.toLower()); it.hasNext();) {
        words.append(it.next().captured(0));
    }
    words.removeDuplicates();
    std::sort(words.begin(), words.end());
    return QString::fromLatin1(
        QCryptographicHash::hash((kind + QLatin1Char('|') + subject.toLower() + QLatin1Char('|') + words.join(QLatin1Char(' '))).toUtf8(),
                                 QCryptographicHash::Sha1)
            .toHex());
}

QVariantMap requireRequest(CoreDatabase &database, const QString &id)
{
    const auto found = request(database, id);
    if (!found) {
        throw CoreError(QStringLiteral("No improvement request %1.").arg(id));
    }
    return *found;
}

void setRequest(CoreDatabase &database, const QString &id, const QString &assignments, const QVariantList &values)
{
    QVariantList all = values;
    all.append(id);
    database.prepare(QStringLiteral("UPDATE capability_requests SET %1, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?").arg(assignments))
        .bindAll(all)
        .run();
}
}

QVariantMap upsertFinding(CoreDatabase &database, const Finding &finding)
{
    const QString evidence = JsonValues::toJsonString(finding.evidence);
    database
        .prepare(QStringLiteral(
            "INSERT INTO capability_findings (id, kind, subject, severity, title, detail, evidence, fingerprint) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(fingerprint) DO UPDATE SET severity = excluded.severity, title = excluded.title, detail = excluded.detail, "
            "evidence = excluded.evidence, last_seen_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now'), updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now'), "
            // A resolved finding that shows up again is open again; a
            // dismissed one stays dismissed.
            "status = CASE WHEN capability_findings.status = 'resolved' THEN 'open' ELSE capability_findings.status END"))
        .bindAll({newId(), finding.kind, finding.subject, finding.severity.isEmpty() ? QStringLiteral("info") : finding.severity, finding.title,
                  finding.detail, evidence, finding.fingerprint})
        .run();
    return findingFromRow(*database.prepare(QStringLiteral("SELECT %1 FROM capability_findings WHERE fingerprint = ?").arg(findingColumns))
                               .bind(1, finding.fingerprint)
                               .one());
}

QVariantList findings(CoreDatabase &database, const QString &status)
{
    QVariantList out;
    auto statement = database.prepare(QStringLiteral("SELECT %1 FROM capability_findings %2 ORDER BY CASE severity WHEN 'problem' THEN 0 WHEN 'warning' THEN 1 ELSE 2 END, "
                                                     "last_seen_at DESC, rowid DESC")
                                          .arg(findingColumns, status.isEmpty() ? QString() : QStringLiteral("WHERE status = ?")));
    if (!status.isEmpty()) {
        statement.bind(1, status);
    }
    for (const QVariantMap &row : statement.all()) {
        out.append(findingFromRow(row));
    }
    return out;
}

std::optional<QVariantMap> finding(CoreDatabase &database, const QString &id)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM capability_findings WHERE id = ?").arg(findingColumns)).bind(1, id).one();
    return row ? std::optional<QVariantMap>(findingFromRow(*row)) : std::nullopt;
}

QVariantMap setFindingStatus(CoreDatabase &database, const QString &id, const QString &status)
{
    if (status != QStringLiteral("open") && status != QStringLiteral("dismissed") && status != QStringLiteral("resolved")) {
        throw CoreError(QStringLiteral("A finding is open, dismissed or resolved."));
    }
    if (!finding(database, id)) {
        throw CoreError(QStringLiteral("No finding %1.").arg(id));
    }
    database.prepare(QStringLiteral("UPDATE capability_findings SET status = ?, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?"))
        .bindAll({status, id})
        .run();
    return *finding(database, id);
}

QVariantMap fileRequest(CoreDatabase &database, const QVariantMap &input)
{
    const QString kind = input.value(QStringLiteral("kind")).toString();
    if (!requestKinds.contains(kind)) {
        throw CoreError(QStringLiteral("A request's kind is one of %1.").arg(requestKinds.join(QStringLiteral(", "))));
    }
    const QString subject = text(input, QStringLiteral("subject"), 120, false);
    const QString title = text(input, QStringLiteral("title"), 160, true);
    const QString outcome = text(input, QStringLiteral("outcome"), 2000, true);
    const QString limitation = text(input, QStringLiteral("limitation"), 2000, true);
    const QString alternatives = text(input, QStringLiteral("alternatives"), 2000, false);
    const QString suggestion = text(input, QStringLiteral("suggestion"), 2000, false);
    const QString benefit = text(input, QStringLiteral("benefit"), 1000, false);
    const QString requestedBy = text(input, QStringLiteral("requestedBy"), 200, false);
    const QString findingId = input.value(QStringLiteral("findingId")).toString();
    QVariantList evidence = input.value(QStringLiteral("evidence")).toList().mid(0, 10);
    const QString fingerprint = input.value(QStringLiteral("fingerprint")).toString().isEmpty() ? requestFingerprint(kind, subject, title)
                                                                                               : input.value(QStringLiteral("fingerprint")).toString();

    const auto existing = database
                              .prepare(QStringLiteral("SELECT %1 FROM capability_requests WHERE fingerprint = ? AND status IN ('open', 'approved', 'candidate', "
                                                      "'evaluated') ORDER BY created_at LIMIT 1")
                                           .arg(requestColumns))
                              .bind(1, fingerprint)
                              .one();
    if (existing) {
        // The same need again: count it and keep the newest evidence (at most 10 items).
        QVariantList merged = JsonValues::parse(existing->value(QStringLiteral("evidence")).toString()).toList();
        for (const QVariant &item : evidence) {
            if (!merged.contains(item)) {
                merged.append(item);
            }
        }
        merged = merged.mid(std::max<qsizetype>(0, merged.size() - 10));
        setRequest(database, existing->value(QStringLiteral("id")).toString(), QStringLiteral("occurrences = occurrences + 1, evidence = ?"),
                   {JsonValues::toJsonString(merged)});
        return {{QStringLiteral("request"), requireRequest(database, existing->value(QStringLiteral("id")).toString())}, {QStringLiteral("duplicate"), true}};
    }
    const QString id = newId();
    database
        .prepare(QStringLiteral("INSERT INTO capability_requests (id, kind, subject, title, outcome, limitation, alternatives, suggestion, benefit, evidence, "
                                "requested_by, finding_id, fingerprint) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))
        .bindAll({id, kind, subject, title, outcome, limitation, alternatives, suggestion, benefit, JsonValues::toJsonString(evidence), requestedBy,
                  nullableString(findingId), fingerprint})
        .run();
    if (!findingId.isEmpty()) {
        database.prepare(QStringLiteral("UPDATE capability_findings SET status = 'requested', request_id = ? WHERE id = ? AND status = 'open'"))
            .bindAll({id, findingId})
            .run();
    }
    return {{QStringLiteral("request"), requireRequest(database, id)}, {QStringLiteral("duplicate"), false}};
}

QVariantList requests(CoreDatabase &database, const QString &status)
{
    QVariantList out;
    auto statement = database.prepare(QStringLiteral("SELECT %1 FROM capability_requests %2 ORDER BY updated_at DESC, rowid DESC")
                                          .arg(requestColumns, status.isEmpty() ? QString() : QStringLiteral("WHERE status = ?")));
    if (!status.isEmpty()) {
        statement.bind(1, status);
    }
    for (const QVariantMap &row : statement.all()) {
        out.append(requestFromRow(row));
    }
    return out;
}

std::optional<QVariantMap> request(CoreDatabase &database, const QString &id)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM capability_requests WHERE id = ?").arg(requestColumns)).bind(1, id).one();
    return row ? std::optional<QVariantMap>(requestFromRow(*row)) : std::nullopt;
}

QVariantMap decide(CoreDatabase &database, const QString &id, const QString &decision)
{
    const QVariantMap current = requireRequest(database, id);
    const QString status = current.value(QStringLiteral("status")).toString();
    static const QHash<QString, QString> next{
        {QStringLiteral("approve"), QStringLiteral("approved")}, {QStringLiteral("decline"), QStringLiteral("declined")}, {QStringLiteral("withdraw"), QStringLiteral("withdrawn")}};
    if (!next.contains(decision)) {
        throw CoreError(QStringLiteral("A decision is approve, decline or withdraw."));
    }
    // Withdrawing also stops one in progress; approving or declining is for open ones.
    if (decision == QStringLiteral("withdraw") ? !liveStatuses.contains(status) : status != QStringLiteral("open")) {
        throw CoreError(QStringLiteral("This request is %1; it can't be %2d now.").arg(status, decision == QStringLiteral("approve") ? QStringLiteral("approve") : decision));
    }
    setRequest(database, id, QStringLiteral("status = ?, decided_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')"), {next.value(decision)});
    return requireRequest(database, id);
}

QVariantMap attachCandidate(CoreDatabase &database, const QString &id, const QVariantMap &candidate)
{
    const QVariantMap current = requireRequest(database, id);
    const QString status = current.value(QStringLiteral("status")).toString();
    // A candidate is made only for what a person approved; a new candidate
    // replaces the last one. Its evaluations stay as history, never as the
    // new candidate's evidence.
    if (status != QStringLiteral("approved") && status != QStringLiteral("candidate") && status != QStringLiteral("evaluated")) {
        throw CoreError(QStringLiteral("A candidate needs an approved request; this one is %1.").arg(status));
    }
    const QVariantMap previous = current.value(QStringLiteral("evaluation")).toMap();
    QVariantList history = previous.value(QStringLiteral("history")).toList();
    if (previous.contains(QStringLiteral("runId"))) {
        QVariantMap superseded = previous;
        superseded.remove(QStringLiteral("history"));
        superseded.insert(QStringLiteral("superseded"), true);
        history.prepend(superseded);
    }
    const QVariantMap evaluation = history.isEmpty() ? QVariantMap{} : QVariantMap{{QStringLiteral("state"), QStringLiteral("none")}, {QStringLiteral("history"), history}};
    setRequest(database, id, QStringLiteral("status = 'candidate', candidate = ?, evaluation = ?"),
               {JsonValues::toJsonString(candidate), JsonValues::toJsonString(evaluation)});
    return requireRequest(database, id);
}

QVariantMap updateEvaluation(CoreDatabase &database, const QString &id, const QVariantMap &evaluation, bool evaluated)
{
    const QVariantMap current = requireRequest(database, id);
    const QString status = current.value(QStringLiteral("status")).toString();
    if (status != QStringLiteral("candidate") && status != QStringLiteral("evaluated")) {
        throw CoreError(QStringLiteral("Only a candidate can be evaluated; this request is %1.").arg(status));
    }
    // The evaluation must be of the candidate that's attached now.
    const QString hash = current.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString();
    const QString evaluatedHash = evaluation.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString();
    if (!evaluatedHash.isEmpty() && evaluatedHash != hash) {
        throw CoreError(QStringLiteral("That evaluation is of another version of the candidate."));
    }
    setRequest(database, id, QStringLiteral("status = ?, evaluation = ?"),
               {evaluated ? QStringLiteral("evaluated") : QStringLiteral("candidate"), JsonValues::toJsonString(evaluation)});
    return requireRequest(database, id);
}

QVariantMap markPromoted(CoreDatabase &database, const QString &id, const QVariantMap &promotion)
{
    const QVariantMap current = requireRequest(database, id);
    if (current.value(QStringLiteral("status")).toString() != QStringLiteral("evaluated")) {
        throw CoreError(QStringLiteral("A candidate is promoted only after its evaluation."));
    }
    QVariantMap candidate = current.value(QStringLiteral("candidate")).toMap();
    candidate.insert(QStringLiteral("promotion"), promotion);
    setRequest(database, id, QStringLiteral("status = 'promoted', candidate = ?, decided_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')"),
               {JsonValues::toJsonString(candidate)});
    if (const QString findingId = current.value(QStringLiteral("findingId")).toString(); !findingId.isEmpty()) {
        database.prepare(QStringLiteral("UPDATE capability_findings SET status = 'resolved' WHERE id = ?")).bind(1, findingId).run();
    }
    return requireRequest(database, id);
}
}
