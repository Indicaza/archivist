#include "user_observations.h"

#include "user_hats.h"

#include "Core/core_error.h"
#include "Core/Support/core_values.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");
const QString columns = QStringLiteral(
    "id, hat_id, category, content, confidence, status, origin, evidence_json, created_at, updated_at, reviewed_at"
);

QVariantList parseList(const QVariant &value)
{
    return QJsonDocument::fromJson(value.toString().toUtf8()).array().toVariantList();
}

QString toJson(const QVariantList &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(value)).toJson(QJsonDocument::Compact));
}

// What evidence keeps: which message, never a copy of its words.
QVariantList references(const QVariantList &evidence)
{
    QVariantList result;
    for (const QVariant &value : evidence) {
        const QVariantMap item = value.toMap();
        result.append(QVariantMap{
            {QStringLiteral("chatId"), item.value(QStringLiteral("chatId"))},
            {QStringLiteral("messageId"), item.value(QStringLiteral("messageId"))},
        });
    }
    return result;
}

QVariantMap mapObservation(const QVariantMap &row)
{
    const QVariant hatId = nullable(row.value(QStringLiteral("hat_id")));
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("hatId"), hatId},
        {QStringLiteral("scope"), isNullish(hatId) ? QStringLiteral("global") : QStringLiteral("hat")},
        {QStringLiteral("category"), row.value(QStringLiteral("category"))},
        {QStringLiteral("content"), row.value(QStringLiteral("content"))},
        {QStringLiteral("confidence"), row.value(QStringLiteral("confidence")).toDouble()},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
        {QStringLiteral("evidence"), parseList(row.value(QStringLiteral("evidence_json")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
        {QStringLiteral("reviewedAt"), nullable(row.value(QStringLiteral("reviewed_at")))},
    };
}

QVariantMap requireObservation(CoreDatabase &database, const QString &id)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM user_observations WHERE id = ?").arg(columns)).bind(1, id).one();
    if (!row) {
        throw CoreError(QStringLiteral("That note no longer exists."));
    }
    return mapObservation(*row);
}

QString cleanContent(const QVariant &value)
{
    const QString content = value.toString().simplified();
    if (content.isEmpty()) {
        throw CoreError(QStringLiteral("Write something first."));
    }
    if (content.size() > UserObservations::contentLimit) {
        throw CoreError(QStringLiteral("Keep it under %1 characters.").arg(UserObservations::contentLimit));
    }
    return content;
}

QString checkedCategory(const QVariant &value)
{
    const QString category = value.toString().isEmpty() ? QStringLiteral("collaboration") : value.toString();
    if (!UserObservations::categories().contains(category)) {
        throw CoreError(QStringLiteral("Unknown kind of note: %1.").arg(category));
    }
    return category;
}

QVariant checkedHat(CoreDatabase &database, const QVariant &value)
{
    if (isNullish(value) || value.toString().isEmpty()) {
        return {};
    }
    return UserHats::requireHat(database, value.toString()).value(QStringLiteral("id"));
}

QString normalized(const QString &content)
{
    static const QRegularExpression punctuation(QStringLiteral("[^\\w ]+"));
    return content.toLower().remove(punctuation).simplified();
}
}

namespace UserObservations
{
const QStringList &categories()
{
    static const QStringList values{
        QStringLiteral("response-style"), QStringLiteral("communication"), QStringLiteral("expertise"),
        QStringLiteral("approach"),       QStringLiteral("workflow"),      QStringLiteral("interest"),
        QStringLiteral("feedback"),       QStringLiteral("collaboration"),
    };
    return values;
}

const QStringList &statuses()
{
    static const QStringList values{QStringLiteral("suggested"), QStringLiteral("approved"), QStringLiteral("rejected"), QStringLiteral("archived")};
    return values;
}

QVariantList observations(CoreDatabase &database, const QString &hatId, bool includeInactive)
{
    QString sql = QStringLiteral("SELECT %1 FROM user_observations WHERE 1 = 1").arg(columns);
    if (!hatId.isEmpty()) {
        sql += QStringLiteral(" AND (hat_id = ?1 OR hat_id IS NULL)");
    }
    if (!includeInactive) {
        sql += QStringLiteral(" AND status IN ('suggested', 'approved')");
    }
    sql += QStringLiteral(" ORDER BY CASE status WHEN 'suggested' THEN 0 WHEN 'approved' THEN 1 ELSE 2 END, updated_at DESC, id");
    auto statement = database.prepare(sql);
    if (!hatId.isEmpty()) {
        statement.bind(1, hatId);
    }
    QVariantList result;
    for (const QVariantMap &row : statement.all()) {
        QVariantMap observation = mapObservation(row);
        // Evidence stores message references only; the words shown beside a
        // note are read from the message itself, so a deleted message takes
        // them with it.
        QVariantList evidence = observation.value(QStringLiteral("evidence")).toList();
        for (QVariant &value : evidence) {
            QVariantMap item = value.toMap();
            const QString text = database.prepare(QStringLiteral("SELECT content FROM messages WHERE id = ?"))
                                     .bind(1, item.value(QStringLiteral("messageId")))
                                     .scalar()
                                     .toString();
            item.insert(QStringLiteral("excerpt"), text.simplified().left(160));
            value = item;
        }
        observation.insert(QStringLiteral("evidence"), evidence);
        result.append(observation);
    }
    return result;
}

QVariantList approvedFor(CoreDatabase &database, const QString &hatId)
{
    auto statement = database.prepare(
        QStringLiteral("SELECT %1 FROM user_observations WHERE status = 'approved' AND (hat_id IS NULL%2) "
                       "ORDER BY confidence DESC, updated_at DESC, id")
            .arg(columns, hatId.isEmpty() ? QString() : QStringLiteral(" OR hat_id = ?1"))
    );
    if (!hatId.isEmpty()) {
        statement.bind(1, hatId);
    }
    QVariantList result;
    for (const QVariantMap &row : statement.all()) {
        result.append(mapObservation(row));
    }
    return result;
}

QVariantMap addObservation(CoreDatabase &database, const QVariantMap &input)
{
    const QString id = newId();
    database
        .prepare(QStringLiteral(
            "INSERT INTO user_observations (id, hat_id, category, content, confidence, status, origin, reviewed_at) "
            "VALUES (?, ?, ?, ?, 1.0, 'approved', 'person', %1)"
        ).arg(nowSql))
        .bind(1, id)
        .bind(2, checkedHat(database, input.value(QStringLiteral("hatId"))))
        .bind(3, checkedCategory(input.value(QStringLiteral("category"))))
        .bind(4, cleanContent(input.value(QStringLiteral("content"))))
        .run();
    return requireObservation(database, id);
}

QVariantMap updateObservation(CoreDatabase &database, const QString &id, const QVariantMap &input)
{
    const QVariantMap current = requireObservation(database, id);
    QStringList sets;
    QVariantList values;
    bool reviewed = false;

    if (input.contains(QStringLiteral("content"))) {
        const QString content = cleanContent(input.value(QStringLiteral("content")));
        if (content != current.value(QStringLiteral("content")).toString()) {
            // The person's own words now: approved, full confidence.
            sets << QStringLiteral("content = ?") << QStringLiteral("origin = 'person'") << QStringLiteral("status = 'approved'")
                 << QStringLiteral("confidence = 1.0");
            values << content;
            reviewed = true;
        }
    }
    if (input.contains(QStringLiteral("category"))) {
        sets << QStringLiteral("category = ?");
        values << checkedCategory(input.value(QStringLiteral("category")));
    }
    if (input.contains(QStringLiteral("status")) && !reviewed) {
        const QString status = input.value(QStringLiteral("status")).toString();
        if (!statuses().contains(status)) {
            throw CoreError(QStringLiteral("Unknown status: %1.").arg(status));
        }
        sets << QStringLiteral("status = ?");
        values << status;
        reviewed = true;
    }
    if (input.contains(QStringLiteral("scope"))) {
        // Widening to every Hat is the person's call; it is never automatic.
        const bool global = input.value(QStringLiteral("scope")).toString() == QStringLiteral("global");
        const QVariant hatId = global ? QVariant() : checkedHat(database, input.value(QStringLiteral("hatId"), current.value(QStringLiteral("hatId"))));
        if (!global && isNullish(hatId)) {
            throw CoreError(QStringLiteral("Choose the Hat this note belongs to."));
        }
        sets << QStringLiteral("hat_id = ?");
        values << hatId;
    }
    if (sets.isEmpty()) {
        return current;
    }
    sets << QStringLiteral("updated_at = %1").arg(nowSql);
    if (reviewed) {
        sets << QStringLiteral("reviewed_at = %1").arg(nowSql);
    }
    values << id;
    database.prepare(QStringLiteral("UPDATE user_observations SET %1 WHERE id = ?").arg(sets.join(QStringLiteral(", ")))).bindAll(values).run();
    return requireObservation(database, id);
}

void deleteObservation(CoreDatabase &database, const QString &id)
{
    requireObservation(database, id);
    database.prepare(QStringLiteral("DELETE FROM user_observations WHERE id = ?")).bind(1, id).run();
}

int clearLearned(CoreDatabase &database, const QString &hatId)
{
    auto statement = database.prepare(
        QStringLiteral("DELETE FROM user_observations WHERE origin = 'learned'%1")
            .arg(hatId.isEmpty() ? QString() : QStringLiteral(" AND hat_id = ?1"))
    );
    if (!hatId.isEmpty()) {
        statement.bind(1, hatId);
    }
    statement.run();
    const int cleared = database.changes();
    // A pass already in flight must not bring them back.
    UserHats::resetLearning(database, hatId);
    return cleared;
}

QVariantList recordLearned(CoreDatabase &database, const QString &hatId, const QVariantList &observations)
{
    UserHats::requireHat(database, hatId);
    QHash<QString, QVariantMap> existing;
    for (const QVariant &value : UserObservations::observations(database, hatId, true)) {
        const QVariantMap observation = value.toMap();
        existing.insert(normalized(observation.value(QStringLiteral("content")).toString()), observation);
    }

    QVariantList written;
    for (const QVariant &value : observations) {
        const QVariantMap observation = value.toMap();
        const QString content = observation.value(QStringLiteral("content")).toString().simplified();
        if (content.isEmpty() || content.size() > contentLimit || touchesSensitiveTraits(content)
            || !categories().contains(observation.value(QStringLiteral("category")).toString())) {
            continue;
        }
        const QVariantList evidence = references(observation.value(QStringLiteral("evidence")).toList());
        const double confidence = std::clamp(observation.value(QStringLiteral("confidence")).toDouble(), 0.05, 0.95);
        const QString key = normalized(content);

        if (existing.contains(key)) {
            // Seen again: more evidence. A rejected note stays rejected.
            const QVariantMap match = existing.value(key);
            QVariantList merged = references(match.value(QStringLiteral("evidence")).toList()) + evidence;
            while (merged.size() > 8) {
                merged.removeFirst();
            }
            database
                .prepare(QStringLiteral(
                    "UPDATE user_observations SET evidence_json = ?, confidence = MIN(0.95, MAX(confidence, ?) + 0.05), "
                    "updated_at = %1 WHERE id = ? AND origin = 'learned'"
                ).arg(nowSql))
                .bind(1, toJson(merged))
                .bind(2, confidence)
                .bind(3, match.value(QStringLiteral("id")))
                .run();
            written.append(requireObservation(database, match.value(QStringLiteral("id")).toString()));
            continue;
        }

        const QString id = newId();
        database
            .prepare(QStringLiteral(
                "INSERT INTO user_observations (id, hat_id, category, content, confidence, status, origin, evidence_json) "
                "VALUES (?, ?, ?, ?, ?, 'suggested', 'learned', ?)"
            ))
            .bind(1, id)
            .bind(2, hatId)
            .bind(3, observation.value(QStringLiteral("category")))
            .bind(4, content)
            .bind(5, confidence)
            .bind(6, toJson(evidence))
            .run();
        const QVariantMap record = requireObservation(database, id);
        existing.insert(key, record);
        written.append(record);
    }
    return written;
}

bool touchesSensitiveTraits(const QString &content)
{
    static const QRegularExpression pattern(
        QStringLiteral(
            "\\b(?:health|illness|sick|disease|diagnos\\w*|medical|medication|therapy|therapist|mental|depress\\w*|anxiety|adhd|autis\\w*|"
            "disab\\w*|pregnan\\w*|religio\\w*|church|faith|pray\\w*|christian|muslim|jewish|hindu|buddhist|atheis\\w*|"
            "politic\\w*|democrat\\w*|republican\\w*|conservative|liberal|vote[sd]?|"
            "sexual\\w*|gay|lesbian|bisexual|transgender|queer|gender identity|"
            "race|racial|ethnic\\w*|immigra\\w*|citizenship|nationality|"
            "salary|income|debt|bankrupt\\w*|criminal|arrest\\w*|addict\\w*|alcohol\\w*)\\b"
        ),
        QRegularExpression::CaseInsensitiveOption
    );
    return pattern.match(content).hasMatch();
}
}
