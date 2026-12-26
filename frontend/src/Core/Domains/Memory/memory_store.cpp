#include "memory_store.h"

#include "memory_admission.h"
#include "memory_formation.h"
#include "memory_identity.h"

#include "Core/core_error.h"
#include "Core/Support/core_values.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace CoreValues;

namespace
{
const QString columns = QStringLiteral(
    "m.id, m.kind, m.scope, m.agent_id, m.hat_id, m.library_id, m.chat_id, m.subject, m.property, m.content, m.statement_type, m.sensitivity, "
    "m.formed_by, m.derived, m.origin, m.status, "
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

// The conversations a memory came from, for rebuilding their summaries.
QStringList sourceChats(CoreDatabase &database, const QStringList &ids)
{
    QStringList chats;
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT DISTINCT chat_id FROM memory_sources WHERE memory_id IN (SELECT value FROM json_each(?)) AND chat_id IS NOT NULL "
                                          "UNION SELECT chat_id FROM memories WHERE id IN (SELECT value FROM json_each(?)) AND chat_id IS NOT NULL"
                                      ))
                                      .bindAll({QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(ids)).toJson(QJsonDocument::Compact)),
                                                QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(ids)).toJson(QJsonDocument::Compact))})
                                      .all()) {
        chats.append(row.value(QStringLiteral("chat_id")).toString());
    }
    return chats;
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
        {QStringLiteral("property"), row.value(QStringLiteral("property"))},
        {QStringLiteral("content"), row.value(QStringLiteral("content"))},
        {QStringLiteral("statementType"), row.value(QStringLiteral("statement_type"))},
        {QStringLiteral("sensitivity"), row.value(QStringLiteral("sensitivity"))},
        {QStringLiteral("formedBy"), row.value(QStringLiteral("formed_by"))},
        {QStringLiteral("derived"), row.value(QStringLiteral("derived")).toInt() == 1},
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

const QStringList &statementTypes()
{
    static const QStringList values{StatementType::fact,        StatementType::decision,  StatementType::preference,
                                    StatementType::plan,        StatementType::observation, StatementType::assumption,
                                    StatementType::hypothetical, StatementType::inference, StatementType::fiction};
    return values;
}

bool readable(const QVariantMap &memory, const Reader &reader)
{
    const QString scope = memory.value(QStringLiteral("scope")).toString();
    const QString agentId = memory.value(QStringLiteral("agentId")).toString();
    const QString hatId = memory.value(QStringLiteral("hatId")).toString();
    const QString libraryId = memory.value(QStringLiteral("libraryId")).toString();
    const QString chatId = memory.value(QStringLiteral("chatId")).toString();
    const QString expiresAt = memory.value(QStringLiteral("expiresAt")).toString();

    if (memory.value(QStringLiteral("reviewStatus")).toString() == QStringLiteral("rejected")
        || memory.value(QStringLiteral("status")).toString() == QStringLiteral("archived")) {
        return false;
    }
    if (reader.external && !Admission::mayLeaveDevice(memory.value(QStringLiteral("content")).toString(), memory.value(QStringLiteral("sensitivity")).toString())) {
        return false;
    }
    if (!expiresAt.isEmpty() && expiresAt <= nowIso()) {
        return false;
    }
    // Restrictions hold for every scope: derived knowledge never reaches
    // further than where it was formed.
    if (!chatId.isEmpty() && chatId != reader.chatId) {
        return false;
    }
    if (!libraryId.isEmpty() && libraryId != reader.libraryId) {
        return false;
    }
    if (!hatId.isEmpty() && (reader.hatId.isEmpty() || hatId != reader.hatId)) {
        return false;
    }
    if (scope == Scope::agent) {
        return !agentId.isEmpty() && agentId == reader.agentId;
    }
    if (scope == Scope::hat) {
        return !hatId.isEmpty();
    }
    if (scope == Scope::user) {
        return true;
    }
    if (scope == Scope::library) {
        return !libraryId.isEmpty();
    }
    if (scope == Scope::shared) {
        return memory.value(QStringLiteral("reviewStatus")).toString() == QStringLiteral("approved");
    }
    return false;
}

QString readableSql()
{
    // Mirrors readable(); a change to one is a change to both
    // (core_memory_test checks they agree).
    return QStringLiteral(
        "(m.review_status <> 'rejected' AND m.status <> 'archived' "
        " AND (:external = 0 OR m.sensitivity <> 'personal') "
        " AND (m.expires_at IS NULL OR m.expires_at > strftime('%Y-%m-%dT%H:%M:%fZ', 'now')) "
        " AND (m.chat_id IS NULL OR m.chat_id = :chat) "
        " AND (m.library_id IS NULL OR m.library_id = :library) "
        " AND (m.hat_id IS NULL OR (m.hat_id = :hat AND :hat <> '')) "
        " AND ( "
        "   (m.scope = 'agent' AND m.agent_id IS NOT NULL AND m.agent_id = :agent) "
        "   OR (m.scope = 'hat' AND m.hat_id IS NOT NULL) "
        "   OR (m.scope = 'user') "
        "   OR (m.scope = 'library' AND m.library_id IS NOT NULL) "
        "   OR (m.scope = 'shared' AND m.review_status = 'approved') "
        " ))"
    );
}

void bindReader(SqliteStatement &statement, const Reader &reader)
{
    statement.bind(QStringLiteral(":agent"), reader.agentId);
    statement.bind(QStringLiteral(":hat"), reader.hatId);
    statement.bind(QStringLiteral(":library"), reader.libraryId);
    statement.bind(QStringLiteral(":chat"), reader.chatId);
    statement.bind(QStringLiteral(":external"), reader.external ? 1 : 0);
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

QList<DuplicateGroup> duplicates(CoreDatabase &database, const QString &libraryId, double threshold, int limit, qint64 *pairsScored)
{
    qint64 scored = 0;
    QList<DuplicateGroup> groups;
    if (libraryId.isEmpty() || threshold <= 0 || threshold > 1) {
        return groups;
    }
    const QList<QVariantMap> rows = database
                                        .prepare(QStringLiteral(
                                            "SELECT id, kind, scope, COALESCE(agent_id, '') AS agent, COALESCE(hat_id, '') AS hat, "
                                            "COALESCE(chat_id, '') AS chat, content FROM memories "
                                            "WHERE library_id = ? AND status = 'active' AND review_status != 'rejected' AND kind != 'episodic' "
                                            "ORDER BY created_at DESC, id LIMIT ?"
                                        ))
                                        .bind(1, libraryId)
                                        .bind(2, limit > 0 ? limit : -1)
                                        .all();
    const int count = int(rows.size());

    // Each memory as sorted word ids, rarest word first (ties by the word),
    // so two memories that overlap enough share one of their first few
    // words ("prefix filtering": with overlap = shared / all >= t, they
    // share a word among the first |x| - ceil(t |x|) + 1 of each). Only
    // those pairs are compared, exactly as before; the result is the same
    // as comparing every pair.
    QHash<QString, int> frequency;
    QList<QStringList> texts;
    texts.reserve(count);
    for (const QVariantMap &row : rows) {
        QStringList words = contentWords(row.value(QStringLiteral("content")).toString()).values();
        for (const QString &word : std::as_const(words)) {
            ++frequency[word];
        }
        texts.append(words);
    }
    QStringList vocabulary = frequency.keys();
    std::sort(vocabulary.begin(), vocabulary.end(), [&frequency](const QString &a, const QString &b) {
        const int fa = frequency.value(a);
        const int fb = frequency.value(b);
        return fa != fb ? fa < fb : a < b;
    });
    QHash<QString, int> rank;
    rank.reserve(vocabulary.size());
    for (int index = 0; index < vocabulary.size(); ++index) {
        rank.insert(vocabulary.at(index), index);
    }
    std::vector<std::vector<int>> words(count);
    for (int index = 0; index < count; ++index) {
        for (const QString &word : std::as_const(texts[index])) {
            words[index].push_back(rank.value(word));
        }
        std::sort(words[index].begin(), words[index].end());
    }
    texts.clear();
    const auto prefixOf = [threshold](std::size_t size) {
        return size == 0 ? std::size_t(0) : size - std::size_t(std::ceil(threshold * double(size) - 1e-9)) + 1;
    };
    // The same readers read both: kind, scope, Agent, Hat and conversation.
    const auto readerOf = [&rows](int index) {
        const QVariantMap &row = rows[index];
        return QStringList{row.value(QStringLiteral("kind")).toString(), row.value(QStringLiteral("scope")).toString(),
                           row.value(QStringLiteral("agent")).toString(), row.value(QStringLiteral("hat")).toString(),
                           row.value(QStringLiteral("chat")).toString()}
            .join(QChar(0x1f));
    };
    std::vector<QString> readers(count);
    QHash<QString, QHash<int, std::vector<int>>> postings; // reader -> word -> memories, in order
    for (int index = 0; index < count; ++index) {
        readers[index] = readerOf(index);
        const std::size_t prefix = prefixOf(words[index].size());
        auto &byWord = postings[readers[index]];
        for (std::size_t position = 0; position < prefix; ++position) {
            byWord[words[index][position]].push_back(index);
        }
    }
    const auto overlapOf = [&words](int a, int b) {
        const auto &x = words[a];
        const auto &y = words[b];
        std::size_t shared = 0;
        for (std::size_t i = 0, j = 0; i < x.size() && j < y.size();) {
            if (x[i] == y[j]) {
                ++shared;
                ++i;
                ++j;
            } else if (x[i] < y[j]) {
                ++i;
            } else {
                ++j;
            }
        }
        return double(shared) / double(x.size() + y.size() - shared);
    };

    std::vector<bool> grouped(count, false);
    std::vector<int> candidates;
    for (int i = 0; i < count; ++i) {
        if (grouped[i] || words[i].size() < 3) {
            continue;
        }
        candidates.clear();
        const auto &byWord = postings[readers[i]];
        const std::size_t prefix = prefixOf(words[i].size());
        for (std::size_t position = 0; position < prefix; ++position) {
            const auto found = byWord.constFind(words[i][position]);
            if (found == byWord.cend()) {
                continue;
            }
            const std::vector<int> &list = found.value();
            for (auto at = std::upper_bound(list.begin(), list.end(), i); at != list.end(); ++at) {
                candidates.push_back(*at);
            }
        }
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        DuplicateGroup group;
        for (const int j : candidates) {
            if (grouped[j] || words[j].empty()) {
                continue;
            }
            const double overlap = overlapOf(i, j);
            ++scored;
            if (overlap >= threshold) {
                if (group.memoryIds.isEmpty()) {
                    group.memoryIds.append(rows[i].value(QStringLiteral("id")).toString());
                    group.content = rows[i].value(QStringLiteral("content")).toString();
                }
                group.memoryIds.append(rows[j].value(QStringLiteral("id")).toString());
                group.overlap = std::max(group.overlap, overlap);
                grouped[j] = true;
            }
        }
        if (!group.memoryIds.isEmpty()) {
            grouped[i] = true;
            groups.append(group);
        }
    }
    if (pairsScored) {
        *pairsScored = scored;
    }
    return groups;
}

QString contentHash(const QString &content)
{
    return Identity::contentHash(content);
}

void reconcileSlot(CoreDatabase &database, const QString &memoryId)
{
    const auto anchor = database
                            .prepare(QStringLiteral(
                                "SELECT subject, property, kind, scope, IFNULL(agent_id, '') AS agent, IFNULL(hat_id, '') AS hat, "
                                "IFNULL(library_id, '') AS library, IFNULL(chat_id, '') AS chat FROM memories WHERE id = ?"
                            ))
                            .bind(1, memoryId)
                            .one();
    if (!anchor || anchor->value(QStringLiteral("subject")).toString().isEmpty() || anchor->value(QStringLiteral("property")).toString().isEmpty()
        || anchor->value(QStringLiteral("kind")).toString() == Kind::episodic) {
        return;
    }
    // Every interval of the slot that still counts: not set aside, not
    // rejected (corrected), in time order. Each holds until the next one.
    const QList<QVariantMap> rows = database
                                        .prepare(QStringLiteral(
                                            "SELECT id, status, valid_from, valid_until, superseded_by FROM memories WHERE subject = :subject "
                                            "AND property = :property AND kind = :kind AND scope = :scope AND IFNULL(agent_id, '') = :agent "
                                            "AND IFNULL(hat_id, '') = :hat AND IFNULL(library_id, '') = :library AND IFNULL(chat_id, '') = :chat "
                                            "AND status IN ('active', 'superseded') AND review_status <> 'rejected' "
                                            "ORDER BY valid_from, created_at, id"
                                        ))
                                        .bind(QStringLiteral(":subject"), anchor->value(QStringLiteral("subject")))
                                        .bind(QStringLiteral(":property"), anchor->value(QStringLiteral("property")))
                                        .bind(QStringLiteral(":kind"), anchor->value(QStringLiteral("kind")))
                                        .bind(QStringLiteral(":scope"), anchor->value(QStringLiteral("scope")))
                                        .bind(QStringLiteral(":agent"), anchor->value(QStringLiteral("agent")))
                                        .bind(QStringLiteral(":hat"), anchor->value(QStringLiteral("hat")))
                                        .bind(QStringLiteral(":library"), anchor->value(QStringLiteral("library")))
                                        .bind(QStringLiteral(":chat"), anchor->value(QStringLiteral("chat")))
                                        .all();
    const QString now = nowIso();
    for (qsizetype index = 0; index < rows.size(); ++index) {
        const QVariantMap &row = rows.at(index);
        const bool last = index + 1 == rows.size();
        const QString status = last ? QStringLiteral("active") : QStringLiteral("superseded");
        const QVariant until = last ? QVariant() : rows.at(index + 1).value(QStringLiteral("valid_from"));
        const QVariant by = last ? QVariant() : rows.at(index + 1).value(QStringLiteral("id"));
        if (row.value(QStringLiteral("status")).toString() == status && row.value(QStringLiteral("valid_until")) == until
            && row.value(QStringLiteral("superseded_by")) == by) {
            continue;
        }
        database.prepare(QStringLiteral("UPDATE memories SET status = ?, valid_until = ?, superseded_by = ?, updated_at = ? WHERE id = ?"))
            .bindAll({status, until, by, now, row.value(QStringLiteral("id"))})
            .run();
    }
}

bool suppressed(CoreDatabase &database, const NewMemory &input)
{
    // A conversation's summary, forgotten.
    if (input.kind == Kind::episodic && input.derived) {
        for (const QVariant &value : input.sources) {
            const QString chatId = value.toMap().value(QStringLiteral("chatId")).toString();
            if (!chatId.isEmpty()
                && database
                       .prepare(QStringLiteral(
                           "SELECT 1 FROM memory_suppressions WHERE chat_id = ? AND kind = 'episodic' AND IFNULL(agent_id, '') = ? AND IFNULL(hat_id, '') = ?"
                       ))
                       .bindAll({chatId, input.agentId, input.hatId})
                       .one()) {
                return true;
            }
        }
        return false;
    }
    // The same text, forgotten in the same place. An explicit request made
    // after it was forgotten lifts it.
    auto statement = database.prepare(QStringLiteral(
        "SELECT created_at FROM memory_suppressions WHERE content_hash = ? AND IFNULL(agent_id, '') = ? AND IFNULL(hat_id, '') = ? "
        "AND IFNULL(library_id, '') = ? ORDER BY created_at DESC LIMIT 1"
    ));
    statement.bindAll({contentHash(cleanContent(input.content)), input.agentId, input.hatId, input.libraryId});
    const auto row = statement.one();
    if (!row) {
        return false;
    }
    const QString validFrom = input.validFrom.isEmpty() ? nowIso() : input.validFrom;
    return !(input.explicitRequest && validFrom > row->value(QStringLiteral("created_at")).toString());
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
    if (!statementTypes().contains(input.statementType)) {
        throw CoreError(QStringLiteral("Unknown kind of statement: %1.").arg(input.statementType));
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
    Remembered result;
    const Admission::Result admitted =
        Admission::admit(content + QLatin1Char('\n') + input.subject, input.personAuthored ? Admission::Purpose::Person : Admission::Purpose::Automatic);
    if (admitted.verdict == Admission::Verdict::Refuse) {
        result.outcome = QStringLiteral("refused");
        return result;
    }
    const QString sensitivity = admitted.verdict == Admission::Verdict::AdmitPersonal ? QStringLiteral("personal") : QStringLiteral("normal");
    const QString subject = normalizeSubject(input.subject);
    const QString property = input.property.isEmpty() && input.kind != Kind::episodic ? Identity::inferProperty(subject, content) : input.property;
    const QString hash = contentHash(content);
    const QString validFrom = input.validFrom.isEmpty() ? nowIso() : input.validFrom;

    return atomically(database, [&]() {
        if (!input.personAuthored && suppressed(database, input)) {
            result.outcome = QStringLiteral("suppressed");
            return result;
        }
        // The same text current in the same place: one memory, more
        // sources. Confidence never grows by repetition. A restatement of
        // something replaced in the meantime is a new interval instead.
        const auto existing = database
                                  .prepare(QStringLiteral(
                                      "SELECT %1 FROM memories m WHERE m.content_hash = :hash AND m.scope = :scope AND m.kind = :kind "
                                      "AND IFNULL(m.agent_id, '') = :agent AND IFNULL(m.hat_id, '') = :hat AND IFNULL(m.library_id, '') = :library "
                                      "AND IFNULL(m.chat_id, '') = :chat AND m.status <> 'archived' AND m.review_status <> 'rejected' "
                                      "ORDER BY m.valid_from DESC, m.created_at DESC"
                                  ).arg(columns))
                                  .bind(QStringLiteral(":hash"), hash)
                                  .bind(QStringLiteral(":scope"), input.scope)
                                  .bind(QStringLiteral(":kind"), input.kind)
                                  .bind(QStringLiteral(":agent"), input.agentId)
                                  .bind(QStringLiteral(":hat"), input.hatId)
                                  .bind(QStringLiteral(":library"), input.libraryId)
                                  .bind(QStringLiteral(":chat"), input.chatId)
                                  .all();
        for (const QVariantMap &row : existing) {
            const QVariantMap found = mapMemory(row);
            const QString from = found.value(QStringLiteral("validFrom")).toString();
            const QString until = found.value(QStringLiteral("validUntil")).toString();
            // Merge when this statement falls inside the interval it
            // already holds, or the interval is the current one, or it is
            // the same statement told earlier (its interval starts sooner).
            const bool current = found.value(QStringLiteral("status")).toString() == QStringLiteral("active");
            const bool inside = from <= validFrom && (until.isEmpty() || validFrom < until);
            const bool earlierRepeat = current && validFrom < from;
            if (!inside && !earlierRepeat && !(current && property.isEmpty())) {
                continue;
            }
            const QString id = found.value(QStringLiteral("id")).toString();
            const QVariantList sources = mergedSources(found.value(QStringLiteral("sources")).toList(), input.sources);
            database.prepare(QStringLiteral(
                                 "UPDATE memories SET sources_json = ?, importance = MAX(importance, ?), valid_from = MIN(valid_from, ?), updated_at = ? WHERE id = ?"
                             ))
                .bindAll({toJson(sources), std::clamp(input.importance, 0.0, 1.0), validFrom, nowIso(), id})
                .run();
            recordSources(database, id, input.sources);
            reconcileSlot(database, id);
            result.memory = requireMemory(database, id);
            result.outcome = QStringLiteral("merged");
            return result;
        }

        const QString id = newId();
        database.prepare(QStringLiteral(
                             "INSERT INTO memories (id, kind, scope, agent_id, hat_id, library_id, chat_id, subject, property, content, statement_type, "
                             "sensitivity, formed_by, derived, origin, review_status, importance, confidence, valid_from, sources_json, content_hash, "
                             "hash_version, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 3, ?, ?)"
                         ))
            .bindAll({id, input.kind, input.scope, orNull(input.agentId), orNull(input.hatId), orNull(input.libraryId), orNull(input.chatId), subject,
                      property, content, input.statementType, sensitivity, input.formedBy, input.derived ? 1 : 0, input.origin, input.reviewStatus,
                      std::clamp(input.importance, 0.0, 1.0), std::clamp(input.confidence, 0.0, 1.0), validFrom, toJson(input.sources), hash, nowIso(),
                      nowIso()})
            .run();
        recordSources(database, id, input.sources);

        // Its place in the slot's timeline. What held before it is now
        // history; if something newer already holds, this one is history
        // from the start.
        QStringList before;
        for (const QVariantMap &row : database
                                          .prepare(QStringLiteral(
                                              "SELECT id FROM memories WHERE subject = ? AND property = ? AND property <> '' AND status = 'active' AND id <> ?"
                                          ))
                                          .bindAll({subject, property, id})
                                          .all()) {
            before.append(row.value(QStringLiteral("id")).toString());
        }
        reconcileSlot(database, id);
        for (const QString &other : before) {
            const auto row = database.prepare(QStringLiteral("SELECT superseded_by FROM memories WHERE id = ?")).bind(1, other).one();
            if (row && row->value(QStringLiteral("superseded_by")).toString() == id) {
                result.supersededIds.append(other);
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

namespace
{
// The WHERE clause of list() and counts(), without the status condition.
QString filterSql(const QVariantMap &filter, QVariantList &values)
{
    QString sql = QStringLiteral(" WHERE 1 = 1");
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
    // Learned on or after this time (ISO 8601).
    const QString since = filter.value(QStringLiteral("since")).toString();
    if (!since.isEmpty()) {
        sql += QStringLiteral(" AND m.created_at >= ?");
        values.append(since);
    }
    const QString query = filter.value(QStringLiteral("query")).toString().trimmed();
    if (!query.isEmpty()) {
        sql += QStringLiteral(" AND (m.content LIKE ? ESCAPE '\\' OR m.subject LIKE ? ESCAPE '\\')");
        QString escaped = query;
        escaped.replace(QStringLiteral("\\"), QStringLiteral("\\\\")).replace(QStringLiteral("%"), QStringLiteral("\\%")).replace(QStringLiteral("_"), QStringLiteral("\\_"));
        values.append(QLatin1Char('%') + escaped + QLatin1Char('%'));
        values.append(QLatin1Char('%') + escaped + QLatin1Char('%'));
    }
    return sql;
}
}

QVariantList list(CoreDatabase &database, const QVariantMap &filter)
{
    QVariantList values;
    QString sql = QStringLiteral("SELECT %1 FROM memories m").arg(columns) + filterSql(filter, values);
    const QString status = filter.value(QStringLiteral("status"), QStringLiteral("active")).toString();
    if (status != QStringLiteral("all")) {
        sql += QStringLiteral(" AND m.status = ?");
        values.append(status);
    }
    const int limit = std::clamp(filter.value(QStringLiteral("limit"), 200).toInt(), 1, 2000);
    sql += QStringLiteral(" ORDER BY m.updated_at DESC, m.id LIMIT %1").arg(limit);
    QVariantList result;
    for (const QVariantMap &row : database.prepare(sql).bindAll(values).all()) {
        result.append(mapMemory(row));
    }
    return result;
}

QVariantMap counts(CoreDatabase &database, const QVariantMap &filter)
{
    QVariantList values;
    QVariantMap result{{QStringLiteral("active"), 0}, {QStringLiteral("superseded"), 0}, {QStringLiteral("archived"), 0}};
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT m.status, COUNT(*) AS n FROM memories m") + filterSql(filter, values) + QStringLiteral(" GROUP BY m.status"))
                                      .bindAll(values)
                                      .all()) {
        result.insert(row.value(QStringLiteral("status")).toString(), row.value(QStringLiteral("n")).toInt());
    }
    return result;
}

QVariantMap facets(CoreDatabase &database)
{
    const auto group = [&database](const char *column) {
        QVariantList list;
        for (const QVariantMap &row : database
                                          .prepare(QStringLiteral("SELECT %1 AS id, COUNT(*) AS n FROM memories WHERE status = 'active' AND %1 IS NOT NULL AND %1 <> '' "
                                                                  "GROUP BY %1 ORDER BY n DESC, %1 LIMIT 200")
                                                       .arg(QLatin1String(column)))
                                          .all()) {
            list.append(QVariantMap{{QStringLiteral("id"), row.value(QStringLiteral("id"))}, {QStringLiteral("count"), row.value(QStringLiteral("n"))}});
        }
        return list;
    };
    return {{QStringLiteral("agents"), group("agent_id")},
            {QStringLiteral("hats"), group("hat_id")},
            {QStringLiteral("libraries"), group("library_id")},
            {QStringLiteral("kinds"), group("kind")},
            {QStringLiteral("origins"), group("origin")}};
}

QString currentReplacement(CoreDatabase &database, const QString &id)
{
    QString cursor = requireMemory(database, id).value(QStringLiteral("supersededBy")).toString();
    QSet<QString> seen;
    while (!cursor.isEmpty() && !seen.contains(cursor) && seen.size() < 100) {
        seen.insert(cursor);
        const auto row = database.prepare(QStringLiteral("SELECT content, status, review_status, superseded_by FROM memories WHERE id = ?")).bind(1, cursor).one();
        if (!row) {
            return {};
        }
        if (row->value(QStringLiteral("status")).toString() == QStringLiteral("active") && row->value(QStringLiteral("review_status")).toString() != QStringLiteral("rejected")) {
            return row->value(QStringLiteral("content")).toString();
        }
        cursor = row->value(QStringLiteral("superseded_by")).toString();
    }
    return {};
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

Remembered refreshSummary(CoreDatabase &database, const NewMemory &input)
{
    Remembered result;
    const QString content = input.content.simplified().isEmpty() ? QString() : cleanContent(input.content);
    // A summary that may not be kept as it now reads is not kept as it read
    // before either.
    const auto removeExisting = [&]() {
        database.prepare(QStringLiteral(
                             "DELETE FROM memories WHERE kind = ? AND subject = ? AND derived = 1 AND IFNULL(agent_id, '') = ? AND IFNULL(hat_id, '') = ? "
                             "AND IFNULL(library_id, '') = ?"
                         ))
            .bindAll({input.kind, normalizeSubject(input.subject), input.agentId, input.hatId, input.libraryId})
            .run();
    };
    if (content.isEmpty() || Admission::admit(content, Admission::Purpose::Automatic).verdict == Admission::Verdict::Refuse) {
        atomically(database, removeExisting);
        result.outcome = QStringLiteral("refused");
        return result;
    }
    return atomically(database, [&]() {
        if (suppressed(database, input)) {
            removeExisting();
            result.outcome = QStringLiteral("suppressed");
            return result;
        }
        const auto existing = database
                                  .prepare(QStringLiteral(
                                      "SELECT id, content_hash FROM memories WHERE kind = ? AND subject = ? AND IFNULL(agent_id, '') = ? "
                                      "AND IFNULL(hat_id, '') = ? AND IFNULL(library_id, '') = ? LIMIT 1"
                                  ))
                                  .bindAll({input.kind, normalizeSubject(input.subject), input.agentId, input.hatId, input.libraryId})
                                  .one();
        if (!existing) {
            return remember(database, input);
        }
        const QString id = existing->value(QStringLiteral("id")).toString();
        if (existing->value(QStringLiteral("content_hash")).toString() == contentHash(content)) {
            result.memory = requireMemory(database, id);
            result.outcome = QStringLiteral("merged");
            return result;
        }
        database.prepare(QStringLiteral("UPDATE memories SET content = ?, content_hash = ?, hash_version = 3, sources_json = ?, derived = ?, updated_at = ? WHERE id = ?"))
            .bindAll({content, contentHash(content), toJson(input.sources), input.derived ? 1 : 0, nowIso(), id})
            .run();
        database.prepare(QStringLiteral("DELETE FROM memory_sources WHERE memory_id = ?")).bind(1, id).run();
        recordSources(database, id, input.sources);
        result.memory = requireMemory(database, id);
        result.outcome = QStringLiteral("created");
        return result;
    });
}

QVariantMap correct(CoreDatabase &database, const QString &id, const QString &content)
{
    const QString cleaned = cleanContent(content);
    const Admission::Result admitted = Admission::admit(cleaned, Admission::Purpose::Person);
    if (admitted.verdict == Admission::Verdict::Refuse) {
        throw CoreError(QStringLiteral("Archivist doesn't keep passwords, keys or other credentials in memory. Store them in a password manager."));
    }
    const QString sensitivity = admitted.verdict == Admission::Verdict::AdmitPersonal ? QStringLiteral("personal") : QStringLiteral("normal");
    return atomically(database, [&]() {
        const QVariantMap old = requireMemory(database, id);
        const QString newIdValue = newId();
        const QString now = nowIso();
        // The correction holds over the same interval the wrong text did.
        database.prepare(QStringLiteral(
                             "INSERT INTO memories (id, kind, scope, agent_id, hat_id, library_id, chat_id, subject, property, content, statement_type, "
                             "sensitivity, formed_by, derived, origin, status, review_status, importance, confidence, valid_from, valid_until, revision, "
                             "previous_id, sources_json, content_hash, hash_version, retention, expires_at, created_at, updated_at) "
                             "SELECT ?, kind, scope, agent_id, hat_id, library_id, chat_id, subject, property, ?, statement_type, ?, 'person', 0, 'person', "
                             "'active', 'approved', importance, MAX(confidence, 0.9), valid_from, NULL, revision + 1, id, sources_json, ?, 3, retention, "
                             "expires_at, ?, ? FROM memories WHERE id = ?"
                         ))
            .bindAll({newIdValue, cleaned, sensitivity, contentHash(cleaned), now, now, id})
            .run();
        // The person's own words: deleting the conversation it came from
        // never takes a correction with it.
        recordSources(database, newIdValue, {QVariantMap{{QStringLiteral("type"), QStringLiteral("person-edit")}, {QStringLiteral("id"), newIdValue}}});
        database.prepare(QStringLiteral("UPDATE memories SET review_status = 'rejected', status = 'superseded', superseded_by = ?, updated_at = ? WHERE id = ?"))
            .bindAll({newIdValue, now, old.value(QStringLiteral("id"))})
            .run();
        // Anything that pointed at the corrected text now points at the
        // correction.
        database.prepare(QStringLiteral("UPDATE memories SET superseded_by = ? WHERE superseded_by = ? AND id <> ?"))
            .bindAll({newIdValue, old.value(QStringLiteral("id")), newIdValue})
            .run();
        reconcileSlot(database, newIdValue);
        // The wrong text's conversations: their summaries stop quoting it.
        refreshEpisodes(database, sourceChats(database, {old.value(QStringLiteral("id")).toString()}));
        return requireMemory(database, newIdValue);
    });
}

void archive(CoreDatabase &database, const QString &id)
{
    atomically(database, [&]() {
        requireMemory(database, id);
        database.prepare(QStringLiteral("UPDATE memories SET status = 'archived', updated_at = ? WHERE id = ?")).bindAll({nowIso(), id}).run();
        // The rest of its slot closes the gap.
        const auto neighbour = database
                                   .prepare(QStringLiteral(
                                       "SELECT b.id FROM memories a JOIN memories b ON b.subject = a.subject AND b.property = a.property AND b.kind = a.kind "
                                       "AND b.scope = a.scope AND IFNULL(b.agent_id, '') = IFNULL(a.agent_id, '') AND IFNULL(b.hat_id, '') = IFNULL(a.hat_id, '') "
                                       "AND IFNULL(b.library_id, '') = IFNULL(a.library_id, '') AND IFNULL(b.chat_id, '') = IFNULL(a.chat_id, '') "
                                       "WHERE a.id = ? AND b.id <> a.id AND b.status IN ('active', 'superseded') AND b.review_status <> 'rejected' LIMIT 1"
                                   ))
                                   .bind(1, id)
                                   .one();
        database.prepare(QStringLiteral("UPDATE memories SET superseded_by = NULL, valid_until = NULL WHERE id = ?")).bind(1, id).run();
        if (neighbour) {
            reconcileSlot(database, neighbour->value(QStringLiteral("id")).toString());
        }
        refreshEpisodes(database, sourceChats(database, {id}));
    });
}

void restore(CoreDatabase &database, const QString &id)
{
    atomically(database, [&]() {
        requireMemory(database, id);
        database.prepare(QStringLiteral("UPDATE memories SET status = 'active', updated_at = ? WHERE id = ?")).bindAll({nowIso(), id}).run();
        reconcileSlot(database, id);
        refreshEpisodes(database, sourceChats(database, {id}));
    });
}

void review(CoreDatabase &database, const QString &id, const QString &reviewStatus)
{
    if (!QStringList{QStringLiteral("approved"), QStringLiteral("rejected"), QStringLiteral("unreviewed")}.contains(reviewStatus)) {
        throw CoreError(QStringLiteral("Unknown review status: %1.").arg(reviewStatus));
    }
    atomically(database, [&]() {
        requireMemory(database, id);
        database.prepare(QStringLiteral("UPDATE memories SET review_status = ?, updated_at = ? WHERE id = ?")).bindAll({reviewStatus, nowIso(), id}).run();
        reconcileSlot(database, id);
        refreshEpisodes(database, sourceChats(database, {id}));
    });
}

void forget(CoreDatabase &database, const QString &id)
{
    atomically(database, [&]() {
        const QVariantMap found = requireMemory(database, id);
        // Not formed again from the same conversations: the exact text in
        // this place, or this conversation's summary.
        QString chatId;
        if (found.value(QStringLiteral("kind")).toString() == Kind::episodic) {
            for (const QVariant &value : found.value(QStringLiteral("sources")).toList()) {
                if (!value.toMap().value(QStringLiteral("chatId")).toString().isEmpty()) {
                    chatId = value.toMap().value(QStringLiteral("chatId")).toString();
                    break;
                }
            }
        }
        database.prepare(QStringLiteral(
                             "INSERT INTO memory_suppressions (id, agent_id, hat_id, library_id, kind, content_hash, chat_id, reason, created_at) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, 'forgotten', ?)"
                         ))
            .bindAll({newId(), found.value(QStringLiteral("agentId")), found.value(QStringLiteral("hatId")), found.value(QStringLiteral("libraryId")),
                      found.value(QStringLiteral("kind")), contentHash(found.value(QStringLiteral("content")).toString()), orNull(chatId), nowIso()})
            .run();
        // Earlier revisions of the same memory hold the same fact in other
        // words: they go too.
        QStringList doomed{id};
        QString previous = found.value(QStringLiteral("previousId")).toString();
        while (!previous.isEmpty() && doomed.size() < 50) {
            const auto row = database.prepare(QStringLiteral("SELECT previous_id, content FROM memories WHERE id = ?")).bind(1, previous).one();
            if (!row) {
                break;
            }
            doomed.append(previous);
            database.prepare(QStringLiteral(
                                 "INSERT INTO memory_suppressions (id, agent_id, hat_id, library_id, kind, content_hash, reason, created_at) "
                                 "VALUES (?, ?, ?, ?, ?, ?, 'forgotten', ?)"
                             ))
                .bindAll({newId(), found.value(QStringLiteral("agentId")), found.value(QStringLiteral("hatId")), found.value(QStringLiteral("libraryId")),
                          found.value(QStringLiteral("kind")), contentHash(row->value(QStringLiteral("content")).toString()), nowIso()})
                .run();
            previous = row->value(QStringLiteral("previous_id")).toString();
        }
        const auto neighbour = database
                                   .prepare(QStringLiteral("SELECT id FROM memories WHERE superseded_by = ? LIMIT 1"))
                                   .bind(1, id)
                                   .one();
        // Its source messages (and its revisions') stop being memory
        // material. A summary forgotten withholds nothing: the person set
        // aside the summary, not what it was built from.
        const QStringList chats = sourceChats(database, doomed);
        if (found.value(QStringLiteral("kind")).toString() != Kind::episodic) {
            database.prepare(QStringLiteral(
                                 "INSERT INTO memory_suppressions (id, agent_id, hat_id, library_id, kind, chat_id, reason, created_at, source_type, source_id) "
                                 "SELECT lower(hex(randomblob(16))), ?, ?, ?, ?, ms.chat_id, 'forgotten', ?, 'chat-message', ms.source_id FROM "
                                 "(SELECT DISTINCT source_id, chat_id FROM memory_sources WHERE source_type = 'chat-message' "
                                 "AND memory_id IN (SELECT value FROM json_each(?))) ms"
                             ))
                .bindAll({found.value(QStringLiteral("agentId")), found.value(QStringLiteral("hatId")), found.value(QStringLiteral("libraryId")),
                          found.value(QStringLiteral("kind")), nowIso(), toJson(toVariantList(doomed))})
                .run();
        }
        for (const QString &doomedId : doomed) {
            // The delete trigger removes the search row and index source,
            // and splices the timeline around it.
            database.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?")).bind(1, doomedId).run();
        }
        if (neighbour) {
            reconcileSlot(database, neighbour->value(QStringLiteral("id")).toString());
        }
        refreshEpisodes(database, chats);
    });
}

QString withheldMessageSql(const QString &column)
{
    return QStringLiteral(
               "(EXISTS (SELECT 1 FROM memory_suppressions wsup WHERE wsup.source_type = 'chat-message' AND wsup.source_id = %1) "
               "OR EXISTS (SELECT 1 FROM memory_sources wsrc JOIN memories wmem ON wmem.id = wsrc.memory_id WHERE wsrc.source_type = 'chat-message' "
               "AND wsrc.source_id = %1 AND wmem.kind <> 'episodic' AND (wmem.status = 'archived' OR wmem.review_status = 'rejected')))"
    )
        .arg(column);
}

QString recallableMessageSql()
{
    return QStringLiteral(
               "(msg.role = 'user' "
               " AND msg.agent_id IS NOT NULL AND msg.agent_id = :agent "
               " AND msg.hat_id IS NOT NULL AND :hat <> '' AND msg.hat_id = :hat "
               " AND (chat.library_id IS NULL OR chat.library_id = :library) "
               " AND NOT %1 "
               // A conversation whose summary the person forgot isn't brought
               // into others (the card stood for the whole conversation), nor
               // what an archived or rejected summary quotes.
               " AND NOT EXISTS (SELECT 1 FROM memory_suppressions esup WHERE esup.chat_id = msg.chat_id AND esup.kind = 'episodic' AND esup.source_id IS NULL) "
               " AND NOT EXISTS (SELECT 1 FROM memory_sources esrc JOIN memories emem ON emem.id = esrc.memory_id WHERE esrc.source_type = 'chat-message' "
               "   AND esrc.source_id = msg.id AND emem.kind = 'episodic' AND (emem.status = 'archived' OR emem.review_status = 'rejected')) "
               " AND %2 "
               " AND (:history = 1 OR NOT (EXISTS (SELECT 1 FROM memory_sources rsrc JOIN memories rmem ON rmem.id = rsrc.memory_id "
               "   WHERE rsrc.source_type = 'chat-message' AND rsrc.source_id = msg.id AND rmem.kind <> 'episodic' AND rmem.status = 'superseded') "
               "  AND NOT EXISTS (SELECT 1 FROM memory_sources csrc JOIN memories cmem ON cmem.id = csrc.memory_id "
               "   WHERE csrc.source_type = 'chat-message' AND csrc.source_id = msg.id AND cmem.kind <> 'episodic' AND cmem.status = 'active'))))"
    )
        .arg(withheldMessageSql(QStringLiteral("msg.id")), outsidePausesSql());
}

void bindRecallReader(SqliteStatement &statement, const Reader &reader, bool history)
{
    statement.bind(QStringLiteral(":agent"), reader.agentId);
    statement.bind(QStringLiteral(":hat"), reader.hatId);
    statement.bind(QStringLiteral(":library"), reader.libraryId);
    statement.bind(QStringLiteral(":history"), history ? 1 : 0);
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

void openPause(CoreDatabase &database)
{
    atomically(database, [&]() {
        if (database.prepare(QStringLiteral("SELECT 1 FROM memory_formation_pauses WHERE ended_at IS NULL")).one()) {
            return;
        }
        database.prepare(QStringLiteral("INSERT INTO memory_formation_pauses (id, started_at) VALUES (?, ?)")).bindAll({newId(), nowIso()}).run();
    });
}

void closePause(CoreDatabase &database)
{
    database.prepare(QStringLiteral("UPDATE memory_formation_pauses SET ended_at = ? WHERE ended_at IS NULL")).bind(1, nowIso()).run();
}

QVariantList pauses(CoreDatabase &database)
{
    QVariantList result;
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT id, started_at, ended_at, included_at FROM memory_formation_pauses ORDER BY started_at DESC LIMIT 100"
                                      ))
                                      .all()) {
        result.append(QVariantMap{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("startedAt"), row.value(QStringLiteral("started_at"))},
            {QStringLiteral("endedAt"), nullable(row.value(QStringLiteral("ended_at")))},
            {QStringLiteral("includedAt"), nullable(row.value(QStringLiteral("included_at")))},
        });
    }
    return result;
}

int includePause(CoreDatabase &database, const QString &pauseId)
{
    return atomically(database, [&]() {
        const auto pause = database.prepare(QStringLiteral("SELECT started_at, ended_at FROM memory_formation_pauses WHERE id = ?")).bind(1, pauseId).one();
        if (!pause) {
            throw CoreError(QStringLiteral("That period no longer exists."));
        }
        if (pause->value(QStringLiteral("ended_at")).isNull()) {
            throw CoreError(QStringLiteral("Turn remembering on first."));
        }
        database.prepare(QStringLiteral("UPDATE memory_formation_pauses SET included_at = ? WHERE id = ?")).bindAll({nowIso(), pauseId}).run();
        database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = NULL WHERE created_at >= ? AND created_at < ?"))
            .bindAll({pause->value(QStringLiteral("started_at")), pause->value(QStringLiteral("ended_at"))})
            .run();
        return database.changes();
    });
}

QString outsidePausesSql()
{
    return QStringLiteral(
        "NOT EXISTS (SELECT 1 FROM memory_formation_pauses p WHERE p.included_at IS NULL AND msg.created_at >= p.started_at "
        "AND (p.ended_at IS NULL OR msg.created_at < p.ended_at))"
    );
}

int upgrade(CoreDatabase &database)
{
    // hash_version records which checks a row has been through: 2 exact
    // content hashes and properties; 3 the admission rules again, with
    // their sensitivity kept (before 3, an eligible personal memory stayed
    // "normal", the column's default from migration 38). Rows at 3 are not
    // looked at again, so this is cheap on every start and safe to repeat.
    const QList<QVariantMap> rows = database
                                        .prepare(QStringLiteral(
                                            "SELECT id, kind, subject, property, content, origin, sensitivity, hash_version FROM memories WHERE hash_version < 3 LIMIT 5000"
                                        ))
                                        .all();
    if (rows.isEmpty()) {
        return 0;
    }
    return atomically(database, [&]() {
        int changed = 0;
        QStringList slotted;
        for (const QVariantMap &row : rows) {
            const QString id = row.value(QStringLiteral("id")).toString();
            QString content = row.value(QStringLiteral("content")).toString();
            const bool episodic = row.value(QStringLiteral("kind")).toString() == Kind::episodic;
            // Already stored: a personal detail is kept and becomes
            // device-only rather than being deleted (new automatic formation
            // still refuses one). Credentials are deleted.
            const bool person = !episodic;
            const QString subject = row.value(QStringLiteral("subject")).toString();
            // As remember() judges it: the text and its subject.
            Admission::Result admitted =
                Admission::admit(content + QLatin1Char('\n') + subject, person ? Admission::Purpose::Person : Admission::Purpose::Automatic);
            if (admitted.verdict == Admission::Verdict::Refuse && episodic) {
                // A summary keeps what is safe in it (it was quoting the
                // opening message as it was).
                content = Admission::redacted(content).simplified();
                admitted = content.isEmpty() ? admitted : Admission::admit(content + QLatin1Char('\n') + subject, Admission::Purpose::Automatic);
            }
            if (admitted.verdict == Admission::Verdict::Refuse) {
                database.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?")).bind(1, id).run();
                ++changed;
                continue;
            }
            // Never less restrictive than it was.
            const bool personal = admitted.verdict == Admission::Verdict::AdmitPersonal
                || row.value(QStringLiteral("sensitivity")).toString() == QStringLiteral("personal");
            QString property = row.value(QStringLiteral("property")).toString();
            if (row.value(QStringLiteral("hash_version")).toInt() < 2 && property.isEmpty() && !episodic) {
                property = Identity::inferProperty(row.value(QStringLiteral("subject")).toString(), content);
            }
            database.prepare(QStringLiteral("UPDATE memories SET content = ?, content_hash = ?, property = ?, sensitivity = ?, hash_version = 3 WHERE id = ?"))
                .bindAll({content, contentHash(content), property, personal ? QStringLiteral("personal") : QStringLiteral("normal"), id})
                .run();
            if (personal && row.value(QStringLiteral("sensitivity")).toString() != QStringLiteral("personal")) {
                // Indexed while it counted as normal: the index entry goes,
                // and only an on-device embedder indexes it again.
                database.prepare(QStringLiteral("DELETE FROM embedding_sources WHERE source_type = 'memory' AND source_id = ?")).bind(1, id).run();
            }
            if (!property.isEmpty() && (row.value(QStringLiteral("hash_version")).toInt() < 2 || property != row.value(QStringLiteral("property")).toString())) {
                slotted.append(id);
            }
            ++changed;
        }
        for (const QString &id : slotted) {
            reconcileSlot(database, id);
        }
        return changed;
    });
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
