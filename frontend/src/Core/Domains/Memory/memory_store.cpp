#include "memory_store.h"

#include "Core/core_error.h"
#include "Core/Support/core_values.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <utility>

using namespace CoreValues;

namespace
{
const QString columns = QStringLiteral(
    "m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.content, m.origin, m.status, "
    "m.review_status, m.importance, m.confidence, m.valid_from, m.valid_until, m.superseded_by, m.revision, m.previous_id, "
    "m.sources_json, m.content_hash, m.retention, m.expires_at, m.access_count, m.last_accessed_at, m.created_at, m.updated_at"
);


// Runs work in a transaction, or inside the caller's when one is open
// (memory formation stores many memories in one).
template<typename Work>
auto atomically(CoreDatabase &database, Work &&work) -> decltype(work())
{
    if (database.inTransaction()) {
        return work();
    }
    return database.transaction(std::forward<Work>(work));
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QVariantList parseList(const QVariant &value)
{
    return QJsonDocument::fromJson(value.toString().toUtf8()).array().toVariantList();
}

QString toJson(const QVariantList &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(value)).toJson(QJsonDocument::Compact));
}

QVariantMap mapMemory(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("scope"), row.value(QStringLiteral("scope"))},
        {QStringLiteral("agentId"), nullable(row.value(QStringLiteral("agent_id")))},
        {QStringLiteral("hatId"), nullable(row.value(QStringLiteral("hat_id")))},
        {QStringLiteral("libraryId"), nullable(row.value(QStringLiteral("library_id")))},
        {QStringLiteral("chatId"), nullable(row.value(QStringLiteral("chat_id")))},
        {QStringLiteral("subject"), row.value(QStringLiteral("subject"))},
        {QStringLiteral("content"), row.value(QStringLiteral("content"))},
        {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("reviewStatus"), row.value(QStringLiteral("review_status"))},
        {QStringLiteral("importance"), row.value(QStringLiteral("importance")).toDouble()},
        {QStringLiteral("confidence"), row.value(QStringLiteral("confidence")).toDouble()},
        {QStringLiteral("validFrom"), nullable(row.value(QStringLiteral("valid_from")))},
        {QStringLiteral("validUntil"), nullable(row.value(QStringLiteral("valid_until")))},
        {QStringLiteral("supersededBy"), nullable(row.value(QStringLiteral("superseded_by")))},
        {QStringLiteral("revision"), row.value(QStringLiteral("revision")).toInt()},
        {QStringLiteral("previousId"), nullable(row.value(QStringLiteral("previous_id")))},
        {QStringLiteral("sources"), parseList(row.value(QStringLiteral("sources_json")))},
        {QStringLiteral("retention"), row.value(QStringLiteral("retention"))},
        {QStringLiteral("expiresAt"), nullable(row.value(QStringLiteral("expires_at")))},
        {QStringLiteral("accessCount"), row.value(QStringLiteral("access_count")).toInt()},
        {QStringLiteral("lastAccessedAt"), nullable(row.value(QStringLiteral("last_accessed_at")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
}

QVariantMap requireMemory(CoreDatabase &database, const QString &id)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM memories m WHERE m.id = ?").arg(columns)).bind(1, id).one();
    if (!row) {
        throw CoreError(QStringLiteral("That memory no longer exists."));
    }
    return mapMemory(*row);
}

QString cleanContent(const QString &value)
{
    const QString content = value.simplified();
    if (content.isEmpty()) {
        throw CoreError(QStringLiteral("A memory needs some content."));
    }
    if (content.size() > Memory::contentLimit) {
        throw CoreError(QStringLiteral("Keep a memory under %1 characters.").arg(Memory::contentLimit));
    }
    return content;
}

QVariant orNull(const QString &value)
{
    return value.isEmpty() ? QVariant() : QVariant(value);
}

QString sourceKey(const QVariantMap &source)
{
    return source.value(QStringLiteral("type")).toString() + QLatin1Char(':')
        + source.value(QStringLiteral("messageId"), source.value(QStringLiteral("runId"), source.value(QStringLiteral("id")))).toString();
}

void recordSources(CoreDatabase &database, const QString &memoryId, const QVariantList &sources)
{
    for (const QVariant &value : sources) {
        const QVariantMap source = value.toMap();
        const QString type = source.value(QStringLiteral("type")).toString();
        QString id;
        if (type == QStringLiteral("chat-message")) {
            id = source.value(QStringLiteral("messageId")).toString();
        } else if (type == QStringLiteral("chat")) {
            id = source.value(QStringLiteral("chatId")).toString();
        } else {
            id = source.value(QStringLiteral("id"), source.value(QStringLiteral("runId"))).toString();
        }
        if (type.isEmpty() || id.isEmpty()) {
            continue;
        }
        database.prepare(QStringLiteral("INSERT OR IGNORE INTO memory_sources (memory_id, source_type, source_id, chat_id) VALUES (?, ?, ?, ?)"))
            .bindAll({memoryId, type, id, orNull(source.value(QStringLiteral("chatId")).toString())})
            .run();
    }
}

QVariantList mergedSources(const QVariantList &existing, const QVariantList &added)
{
    QVariantList result = existing;
    QSet<QString> seen;
    for (const QVariant &value : existing) {
        seen.insert(sourceKey(value.toMap()));
    }
    for (const QVariant &value : added) {
        if (!seen.contains(sourceKey(value.toMap()))) {
            seen.insert(sourceKey(value.toMap()));
            result.append(value);
        }
    }
    // A memory cites a bounded number of sources; the oldest are kept
    // because they show where it began.
    while (result.size() > 12) {
        result.removeAt(6);
    }
    return result;
}
}

namespace Memory
{
const QStringList &kinds()
{
    static const QStringList values{Kind::working, Kind::episodic, Kind::semantic, Kind::procedural};
    return values;
}

const QStringList &scopes()
{
    static const QStringList values{Scope::agent, Scope::hat, Scope::user, Scope::library, Scope::shared};
    return values;
}

const QStringList &origins()
{
    static const QStringList values{Origin::person, Origin::observed, Origin::inferred, Origin::summary};
    return values;
}

bool readable(const QVariantMap &memory, const Reader &reader)
{
    const QString scope = memory.value(QStringLiteral("scope")).toString();
    const QString agentId = memory.value(QStringLiteral("agentId")).toString();
    const QString hatId = memory.value(QStringLiteral("hatId")).toString();
    const QString libraryId = memory.value(QStringLiteral("libraryId")).toString();
    const QString chatId = memory.value(QStringLiteral("chatId")).toString();

    if (memory.value(QStringLiteral("reviewStatus")).toString() == QStringLiteral("rejected")
        || memory.value(QStringLiteral("status")).toString() == QStringLiteral("archived")) {
        return false;
    }
    // Working memory belongs to its conversation.
    if (!chatId.isEmpty() && chatId != reader.chatId) {
        return false;
    }
    const bool hatFits = hatId.isEmpty() || (hatId == reader.hatId && !reader.hatId.isEmpty());
    if (scope == Scope::agent) {
        return !agentId.isEmpty() && agentId == reader.agentId && hatFits;
    }
    if (scope == Scope::hat) {
        return !hatId.isEmpty() && hatId == reader.hatId;
    }
    if (scope == Scope::user) {
        return true;
    }
    if (scope == Scope::library) {
        return !libraryId.isEmpty() && libraryId == reader.libraryId && hatFits;
    }
    if (scope == Scope::shared) {
        return memory.value(QStringLiteral("reviewStatus")).toString() == QStringLiteral("approved") && hatFits;
    }
    return false;
}

QString readableSql()
{
    // Mirrors readable(); a change to one is a change to both
    // (core_memory_test checks they agree).
    return QStringLiteral(
        "(m.review_status <> 'rejected' AND m.status <> 'archived' "
        " AND (m.chat_id IS NULL OR m.chat_id = :chat) "
        " AND (m.expires_at IS NULL OR m.expires_at > strftime('%Y-%m-%dT%H:%M:%fZ', 'now')) "
        " AND ( "
        "   (m.scope = 'agent' AND m.agent_id IS NOT NULL AND m.agent_id = :agent AND (m.hat_id IS NULL OR (m.hat_id = :hat AND :hat <> ''))) "
        "   OR (m.scope = 'hat' AND m.hat_id IS NOT NULL AND m.hat_id = :hat) "
        "   OR (m.scope = 'user') "
        "   OR (m.scope = 'library' AND m.library_id IS NOT NULL AND m.library_id = :library AND (m.hat_id IS NULL OR (m.hat_id = :hat AND :hat <> ''))) "
        "   OR (m.scope = 'shared' AND m.review_status = 'approved' AND (m.hat_id IS NULL OR (m.hat_id = :hat AND :hat <> ''))) "
        " ))"
    );
}

void bindReader(SqliteStatement &statement, const Reader &reader)
{
    statement.bind(QStringLiteral(":agent"), reader.agentId);
    statement.bind(QStringLiteral(":hat"), reader.hatId);
    statement.bind(QStringLiteral(":library"), reader.libraryId);
    statement.bind(QStringLiteral(":chat"), reader.chatId);
}

QString normalizeSubject(const QString &subject)
{
    static const QRegularExpression punctuation(QStringLiteral("[^\\w\\s-]+"));
    static const QSet<QString> dropped{
        QStringLiteral("the"), QStringLiteral("a"), QStringLiteral("an"), QStringLiteral("our"), QStringLiteral("my"),
        QStringLiteral("your"), QStringLiteral("their"), QStringLiteral("his"), QStringLiteral("her"), QStringLiteral("its"),
        QStringLiteral("this"), QStringLiteral("that"), QStringLiteral("current"), QStringLiteral("new"), QStringLiteral("old"),
    };
    static const QRegularExpression possessive(QStringLiteral("['’]s\\b"));
    QString text = subject.toLower();
    text.remove(possessive);
    QStringList words;
    for (const QString &word : text.replace(punctuation, QStringLiteral(" ")).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        if (!dropped.contains(word)) {
            words.append(word);
        }
    }
    return words.mid(0, 8).join(QLatin1Char(' '));
}

QSet<QString> contentWords(const QString &content)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}$.]+"));
    QSet<QString> words;
    for (QString word : content.toLower().split(separators, Qt::SkipEmptyParts)) {
        while (word.endsWith(QLatin1Char('.'))) {
            word.chop(1);
        }
        if (word.size() > 2 || word.front().isDigit() || word.startsWith(QLatin1Char('$'))) {
            words.insert(word);
        }
    }
    return words;
}

QList<DuplicateGroup> duplicates(CoreDatabase &database, const QString &libraryId, double threshold, int limit)
{
    QList<DuplicateGroup> groups;
    if (libraryId.isEmpty()) {
        return groups;
    }
    const QList<QVariantMap> rows = database
                                        .prepare(QStringLiteral(
                                            "SELECT id, kind, scope, COALESCE(agent_id, '') AS agent, COALESCE(hat_id, '') AS hat, content FROM memories "
                                            "WHERE library_id = ? AND status = 'active' AND review_status != 'rejected' AND kind != 'episodic' "
                                            "ORDER BY created_at DESC, id LIMIT ?"
                                        ))
                                        .bind(1, libraryId)
                                        .bind(2, limit)
                                        .all();
    QList<QSet<QString>> words;
    words.reserve(rows.size());
    for (const QVariantMap &row : rows) {
        words.append(contentWords(row.value(QStringLiteral("content")).toString()));
    }
    QSet<int> grouped;
    for (int i = 0; i < rows.size(); ++i) {
        if (grouped.contains(i) || words[i].size() < 3) {
            continue;
        }
        const auto sameReader = [&](int j) {
            for (const char *key : {"kind", "scope", "agent", "hat"}) {
                if (rows[i].value(QLatin1String(key)) != rows[j].value(QLatin1String(key))) {
                    return false;
                }
            }
            return true;
        };
        DuplicateGroup group;
        for (int j = i + 1; j < rows.size(); ++j) {
            if (grouped.contains(j) || !sameReader(j) || words[j].isEmpty()) {
                continue;
            }
            const qsizetype shared = QSet<QString>(words[i]).intersect(words[j]).size();
            const double overlap = double(shared) / double(QSet<QString>(words[i]).unite(words[j]).size());
            if (overlap >= threshold) {
                if (group.memoryIds.isEmpty()) {
                    group.memoryIds.append(rows[i].value(QStringLiteral("id")).toString());
                    group.content = rows[i].value(QStringLiteral("content")).toString();
                }
                group.memoryIds.append(rows[j].value(QStringLiteral("id")).toString());
                group.overlap = std::max(group.overlap, overlap);
                grouped.insert(j);
            }
        }
        if (!group.memoryIds.isEmpty()) {
            grouped.insert(i);
            groups.append(group);
        }
    }
    return groups;
}

QString contentHash(const QString &content)
{
    static const QRegularExpression punctuation(QStringLiteral("[^\\w ]+"));
    const QString normalized = content.toLower().remove(punctuation).simplified();
    return QString::fromLatin1(QCryptographicHash::hash(normalized.toUtf8(), QCryptographicHash::Sha256).toHex());
}

Remembered remember(CoreDatabase &database, const NewMemory &input)
{
    if (!kinds().contains(input.kind)) {
        throw CoreError(QStringLiteral("Unknown kind of memory: %1.").arg(input.kind));
    }
    if (!scopes().contains(input.scope)) {
        throw CoreError(QStringLiteral("Unknown memory scope: %1.").arg(input.scope));
    }
    if (!origins().contains(input.origin)) {
        throw CoreError(QStringLiteral("Unknown memory origin: %1.").arg(input.origin));
    }
    if (input.scope == Scope::agent && input.agentId.isEmpty()) {
        throw CoreError(QStringLiteral("An Agent's memory needs its Agent."));
    }
    if (input.scope == Scope::hat && input.hatId.isEmpty()) {
        throw CoreError(QStringLiteral("A Hat's memory needs its Hat."));
    }
    if (input.scope == Scope::library && input.libraryId.isEmpty()) {
        throw CoreError(QStringLiteral("A Library's memory needs its Library."));
    }
    const QString content = cleanContent(input.content);
    const QString subject = normalizeSubject(input.subject);
    const QString hash = contentHash(content);
    const QString validFrom = input.validFrom.isEmpty() ? nowIso() : input.validFrom;

    return atomically(database, [&]() {
        Remembered result;
        // The same thing remembered again in the same place: one memory,
        // more sources. Confidence never grows by repetition.
        const auto existing = database
                                  .prepare(QStringLiteral(
                                      "SELECT %1 FROM memories m WHERE m.content_hash = :hash AND m.scope = :scope AND m.kind = :kind "
                                      "AND IFNULL(m.agent_id, '') = :agent AND IFNULL(m.hat_id, '') = :hat AND IFNULL(m.library_id, '') = :library "
                                      "AND IFNULL(m.chat_id, '') = :chat AND m.status <> 'archived' ORDER BY m.created_at DESC LIMIT 1"
                                  ).arg(columns))
                                  .bind(QStringLiteral(":hash"), hash)
                                  .bind(QStringLiteral(":scope"), input.scope)
                                  .bind(QStringLiteral(":kind"), input.kind)
                                  .bind(QStringLiteral(":agent"), input.agentId)
                                  .bind(QStringLiteral(":hat"), input.hatId)
                                  .bind(QStringLiteral(":library"), input.libraryId)
                                  .bind(QStringLiteral(":chat"), input.chatId)
                                  .one();
        if (existing) {
            const QVariantMap found = mapMemory(*existing);
            const QVariantList sources = mergedSources(found.value(QStringLiteral("sources")).toList(), input.sources);
            database.prepare(QStringLiteral(
                                 "UPDATE memories SET sources_json = ?, importance = MAX(importance, ?), updated_at = ? WHERE id = ?"
                             ))
                .bindAll({toJson(sources), std::clamp(input.importance, 0.0, 1.0), nowIso(), found.value(QStringLiteral("id"))})
                .run();
            recordSources(database, found.value(QStringLiteral("id")).toString(), input.sources);
            // A fact restated after it was superseded holds again.
            if (found.value(QStringLiteral("status")).toString() == QStringLiteral("superseded") && validFrom > found.value(QStringLiteral("validUntil")).toString()) {
                database.prepare(QStringLiteral("UPDATE memories SET status = 'active', valid_until = NULL, superseded_by = NULL, valid_from = ? WHERE id = ?"))
                    .bindAll({validFrom, found.value(QStringLiteral("id"))})
                    .run();
            }
            result.memory = requireMemory(database, found.value(QStringLiteral("id")).toString());
            result.outcome = QStringLiteral("merged");
            return result;
        }

        const QString id = newId();
        database.prepare(QStringLiteral(
                             "INSERT INTO memories (id, kind, scope, agent_id, hat_id, library_id, chat_id, subject, content, origin, review_status, "
                             "importance, confidence, valid_from, sources_json, content_hash, created_at, updated_at) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
                         ))
            .bindAll({id, input.kind, input.scope, orNull(input.agentId), orNull(input.hatId), orNull(input.libraryId), orNull(input.chatId), subject,
                      content, input.origin, input.reviewStatus, std::clamp(input.importance, 0.0, 1.0), std::clamp(input.confidence, 0.0, 1.0),
                      validFrom, toJson(input.sources), hash, nowIso(), nowIso()})
            .run();
        recordSources(database, id, input.sources);

        // A newer statement about the same subject in the same place
        // replaces the older one, which stays as history. Only memories
        // that held before this one are replaced, so seeding history out
        // of order still ends with the latest fact current.
        if (!subject.isEmpty() && input.kind != Kind::episodic) {
            auto older = database.prepare(QStringLiteral(
                "SELECT m.id, m.valid_from FROM memories m WHERE m.subject = :subject AND m.scope = :scope AND m.id <> :id "
                "AND IFNULL(m.agent_id, '') = :agent AND IFNULL(m.hat_id, '') = :hat AND IFNULL(m.library_id, '') = :library "
                "AND IFNULL(m.chat_id, '') = :chat AND m.status = 'active' AND m.kind = :kind"
            ));
            older.bind(QStringLiteral(":subject"), subject)
                .bind(QStringLiteral(":scope"), input.scope)
                .bind(QStringLiteral(":id"), id)
                .bind(QStringLiteral(":agent"), input.agentId)
                .bind(QStringLiteral(":hat"), input.hatId)
                .bind(QStringLiteral(":library"), input.libraryId)
                .bind(QStringLiteral(":chat"), input.chatId)
                .bind(QStringLiteral(":kind"), input.kind);
            QString newestOther;
            QString newestOtherId;
            for (const QVariantMap &row : older.all()) {
                const QString otherFrom = row.value(QStringLiteral("valid_from")).toString();
                const QString otherId = row.value(QStringLiteral("id")).toString();
                if (otherFrom <= validFrom) {
                    database.prepare(QStringLiteral(
                                         "UPDATE memories SET status = 'superseded', superseded_by = ?, valid_until = ?, updated_at = ? WHERE id = ?"
                                     ))
                        .bindAll({id, validFrom, nowIso(), otherId})
                        .run();
                    result.supersededIds.append(otherId);
                } else if (otherFrom > newestOther) {
                    newestOther = otherFrom;
                    newestOtherId = otherId;
                }
            }
            // Something newer already said otherwise: this one is history
            // from the start.
            if (!newestOtherId.isEmpty()) {
                database.prepare(QStringLiteral(
                                     "UPDATE memories SET status = 'superseded', superseded_by = ?, valid_until = ?, updated_at = ? WHERE id = ?"
                                 ))
                    .bindAll({newestOtherId, newestOther, nowIso(), id})
                    .run();
            }
        }

        result.memory = requireMemory(database, id);
        result.outcome = result.supersededIds.isEmpty() ? QStringLiteral("created") : QStringLiteral("superseded");
        return result;
    });
}

QVariantMap memory(CoreDatabase &database, const QString &id)
{
    return requireMemory(database, id);
}

QVariantList list(CoreDatabase &database, const QVariantMap &filter)
{
    QString sql = QStringLiteral("SELECT %1 FROM memories m WHERE 1 = 1").arg(columns);
    QVariantList values;
    const auto add = [&](const char *key, const char *column) {
        const QString value = filter.value(QLatin1String(key)).toString();
        if (!value.isEmpty()) {
            sql += QStringLiteral(" AND m.%1 = ?").arg(QLatin1String(column));
            values.append(value);
        }
    };
    add("scope", "scope");
    add("agentId", "agent_id");
    add("hatId", "hat_id");
    add("libraryId", "library_id");
    add("chatId", "chat_id");
    add("kind", "kind");
    add("origin", "origin");
    add("reviewStatus", "review_status");
    const QString status = filter.value(QStringLiteral("status"), QStringLiteral("active")).toString();
    if (status != QStringLiteral("all")) {
        sql += QStringLiteral(" AND m.status = ?");
        values.append(status);
    }
    const QString query = filter.value(QStringLiteral("query")).toString().trimmed();
    if (!query.isEmpty()) {
        sql += QStringLiteral(" AND (m.content LIKE ? ESCAPE '\\' OR m.subject LIKE ? ESCAPE '\\')");
        QString escaped = query;
        escaped.replace(QStringLiteral("\\"), QStringLiteral("\\\\")).replace(QStringLiteral("%"), QStringLiteral("\\%")).replace(QStringLiteral("_"), QStringLiteral("\\_"));
        values.append(QLatin1Char('%') + escaped + QLatin1Char('%'));
        values.append(QLatin1Char('%') + escaped + QLatin1Char('%'));
    }
    const int limit = std::clamp(filter.value(QStringLiteral("limit"), 200).toInt(), 1, 2000);
    sql += QStringLiteral(" ORDER BY m.updated_at DESC, m.id LIMIT %1").arg(limit);
    QVariantList result;
    for (const QVariantMap &row : database.prepare(sql).bindAll(values).all()) {
        result.append(mapMemory(row));
    }
    return result;
}

QVariantList history(CoreDatabase &database, const QString &id)
{
    // Walk back through previous revisions and whatever this replaced,
    // then forward through what replaced it. Bounded: chains are short.
    QVariantList chain;
    QSet<QString> seen;
    QString cursor = id;
    QList<QVariantMap> backward;
    while (!cursor.isEmpty() && !seen.contains(cursor) && backward.size() < 50) {
        seen.insert(cursor);
        const auto row = database.prepare(QStringLiteral("SELECT %1 FROM memories m WHERE m.id = ?").arg(columns)).bind(1, cursor).one();
        if (!row) {
            break;
        }
        const QVariantMap item = mapMemory(*row);
        backward.prepend(item);
        cursor = item.value(QStringLiteral("previousId")).toString();
        if (cursor.isEmpty()) {
            const auto replaced = database.prepare(QStringLiteral("SELECT m.id FROM memories m WHERE m.superseded_by = ? ORDER BY m.valid_from DESC LIMIT 1"))
                                      .bind(1, item.value(QStringLiteral("id")))
                                      .one();
            cursor = replaced ? replaced->value(QStringLiteral("id")).toString() : QString();
        }
    }
    for (const QVariantMap &item : backward) {
        chain.append(item);
    }
    QString next = requireMemory(database, id).value(QStringLiteral("supersededBy")).toString();
    while (!next.isEmpty() && !seen.contains(next) && chain.size() < 100) {
        seen.insert(next);
        const auto row = database.prepare(QStringLiteral("SELECT %1 FROM memories m WHERE m.id = ?").arg(columns)).bind(1, next).one();
        if (!row) {
            break;
        }
        const QVariantMap item = mapMemory(*row);
        chain.append(item);
        next = item.value(QStringLiteral("supersededBy")).toString();
    }
    return chain;
}

QVariantMap correct(CoreDatabase &database, const QString &id, const QString &content)
{
    const QString cleaned = cleanContent(content);
    return atomically(database, [&]() {
        const QVariantMap old = requireMemory(database, id);
        const QString newIdValue = newId();
        const QString now = nowIso();
        database.prepare(QStringLiteral(
                             "INSERT INTO memories (id, kind, scope, agent_id, hat_id, library_id, chat_id, subject, content, origin, status, review_status, "
                             "importance, confidence, valid_from, revision, previous_id, sources_json, content_hash, retention, expires_at, created_at, updated_at) "
                             "SELECT ?, kind, scope, agent_id, hat_id, library_id, chat_id, subject, ?, 'person', 'active', 'approved', importance, "
                             "MAX(confidence, 0.9), ?, revision + 1, id, sources_json, ?, retention, expires_at, ?, ? FROM memories WHERE id = ?"
                         ))
            .bindAll({newIdValue, cleaned, now, contentHash(cleaned), now, now, id})
            .run();
        // The person's own words: deleting the conversation it came from
        // never takes a correction with it.
        recordSources(database, newIdValue, {QVariantMap{{QStringLiteral("type"), QStringLiteral("person-edit")}, {QStringLiteral("id"), newIdValue}}});
        database.prepare(QStringLiteral("UPDATE memories SET status = 'superseded', superseded_by = ?, valid_until = ?, updated_at = ? WHERE id = ?"))
            .bindAll({newIdValue, now, now, old.value(QStringLiteral("id"))})
            .run();
        return requireMemory(database, newIdValue);
    });
}

void archive(CoreDatabase &database, const QString &id)
{
    requireMemory(database, id);
    database.prepare(QStringLiteral("UPDATE memories SET status = 'archived', updated_at = ? WHERE id = ?")).bindAll({nowIso(), id}).run();
}

void restore(CoreDatabase &database, const QString &id)
{
    const QVariantMap found = requireMemory(database, id);
    const QString status = found.value(QStringLiteral("supersededBy")).toString().isEmpty() ? QStringLiteral("active") : QStringLiteral("superseded");
    database.prepare(QStringLiteral("UPDATE memories SET status = ?, updated_at = ? WHERE id = ?")).bindAll({status, nowIso(), id}).run();
}

void review(CoreDatabase &database, const QString &id, const QString &reviewStatus)
{
    if (!QStringList{QStringLiteral("approved"), QStringLiteral("rejected"), QStringLiteral("unreviewed")}.contains(reviewStatus)) {
        throw CoreError(QStringLiteral("Unknown review status: %1.").arg(reviewStatus));
    }
    requireMemory(database, id);
    database.prepare(QStringLiteral("UPDATE memories SET review_status = ?, updated_at = ? WHERE id = ?")).bindAll({reviewStatus, nowIso(), id}).run();
}

void forget(CoreDatabase &database, const QString &id)
{
    requireMemory(database, id);
    // The delete trigger removes the search row and index source, and lets
    // whatever this replaced hold again.
    database.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?")).bind(1, id).run();
}

int forgetDerivedFrom(CoreDatabase &database, const QStringList &messageIds)
{
    if (messageIds.isEmpty()) {
        return 0;
    }
    const QString list = toJson(toVariantList(messageIds));
    return atomically(database, [&]() {
        // The same rule as the message delete trigger, for callers that
        // forget a message's memories without deleting the message.
        auto doomed = database.prepare(QStringLiteral(
            "SELECT DISTINCT ms.memory_id AS id FROM memory_sources ms WHERE ms.source_type = 'chat-message' AND ms.source_id IN (SELECT value FROM json_each(?1)) "
            "AND NOT EXISTS (SELECT 1 FROM memory_sources other WHERE other.memory_id = ms.memory_id "
            "AND NOT (other.source_type = 'chat-message' AND other.source_id IN (SELECT value FROM json_each(?1))))"
        ));
        doomed.bind(1, list);
        const QList<QVariantMap> rows = doomed.all();
        for (const QVariantMap &row : rows) {
            database.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?")).bind(1, row.value(QStringLiteral("id"))).run();
        }
        // Survivors drop the forgotten sources.
        auto touched = database.prepare(QStringLiteral(
            "SELECT DISTINCT memory_id FROM memory_sources WHERE source_type = 'chat-message' AND source_id IN (SELECT value FROM json_each(?1))"
        ));
        touched.bind(1, list);
        const QSet<QString> gone(messageIds.cbegin(), messageIds.cend());
        for (const QVariantMap &row : touched.all()) {
            const QString memoryId = row.value(QStringLiteral("memory_id")).toString();
            const auto current = database.prepare(QStringLiteral("SELECT sources_json FROM memories WHERE id = ?")).bind(1, memoryId).one();
            if (!current) {
                continue;
            }
            QVariantList kept;
            for (const QVariant &value : parseList(current->value(QStringLiteral("sources_json")))) {
                if (!gone.contains(value.toMap().value(QStringLiteral("messageId")).toString())) {
                    kept.append(value);
                }
            }
            database.prepare(QStringLiteral("UPDATE memories SET sources_json = ?, updated_at = ? WHERE id = ?")).bindAll({toJson(kept), nowIso(), memoryId}).run();
        }
        database.prepare(QStringLiteral("DELETE FROM memory_sources WHERE source_type = 'chat-message' AND source_id IN (SELECT value FROM json_each(?1))"))
            .bind(1, list)
            .run();
        return int(rows.size());
    });
}

void noteAccess(CoreDatabase &database, const QStringList &ids)
{
    if (ids.isEmpty()) {
        return;
    }
    QVariantList values{nowIso()};
    for (const QString &id : ids) {
        values.append(id);
    }
    database.prepare(QStringLiteral("UPDATE memories SET access_count = access_count + 1, last_accessed_at = ? WHERE id IN (%1)").arg(placeholders(ids.size())))
        .bindAll(values)
        .run();
}

QVariantMap stats(CoreDatabase &database, const QString &hatId)
{
    QVariantMap result;
    QVariantMap byKind;
    QVariantMap byScope;
    QVariantMap byOrigin;
    int total = 0;
    int active = 0;
    int superseded = 0;
    int archived = 0;
    auto statement = database.prepare(
        QStringLiteral("SELECT kind, scope, origin, status, COUNT(*) AS n FROM memories %1 GROUP BY kind, scope, origin, status")
            .arg(hatId.isEmpty() ? QString() : QStringLiteral("WHERE hat_id = ?"))
    );
    if (!hatId.isEmpty()) {
        statement.bind(1, hatId);
    }
    for (const QVariantMap &row : statement.all()) {
        const int n = row.value(QStringLiteral("n")).toInt();
        total += n;
        const QString status = row.value(QStringLiteral("status")).toString();
        if (status == QStringLiteral("active")) {
            active += n;
            byKind[row.value(QStringLiteral("kind")).toString()] = byKind.value(row.value(QStringLiteral("kind")).toString()).toInt() + n;
            byScope[row.value(QStringLiteral("scope")).toString()] = byScope.value(row.value(QStringLiteral("scope")).toString()).toInt() + n;
            byOrigin[row.value(QStringLiteral("origin")).toString()] = byOrigin.value(row.value(QStringLiteral("origin")).toString()).toInt() + n;
        } else if (status == QStringLiteral("superseded")) {
            superseded += n;
        } else {
            archived += n;
        }
    }
    result.insert(QStringLiteral("total"), total);
    result.insert(QStringLiteral("active"), active);
    result.insert(QStringLiteral("superseded"), superseded);
    result.insert(QStringLiteral("archived"), archived);
    result.insert(QStringLiteral("byKind"), byKind);
    result.insert(QStringLiteral("byScope"), byScope);
    result.insert(QStringLiteral("byOrigin"), byOrigin);
    return result;
}
}
