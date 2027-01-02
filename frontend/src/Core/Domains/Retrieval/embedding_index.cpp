#include "embedding_index.h"

#include "Core/Domains/Memory/memory_admission.h"
#include "Core/Domains/Spending/spending_pricing.h"

#include "vector_codec.h"

#include "Core/Support/core_values.h"
#include "Core/Support/js_compat.h"
#include "Core/core_error.h"

#include <QHash>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

const QString jobColumns = QStringLiteral(
    "id, scope_type AS scopeType, scope_id AS scopeId, status, model, dimensions, "
    "total_items AS totalItems, processed_items AS processedItems, embedded_items AS embeddedItems, "
    "reused_items AS reusedItems, removed_items AS removedItems, tokens_used AS tokensUsed, "
    "request_count AS requestCount, attempt_count AS attemptCount, error_message AS errorMessage, "
    "pause_reason AS pauseReason, next_attempt_at AS nextAttemptAt, created_at AS createdAt, "
    "started_at AS startedAt, updated_at AS updatedAt, completed_at AS completedAt"
);

QVariantMap jobMap(const QVariantMap &row)
{
    QVariantMap job;

    for (auto it = row.cbegin(); it != row.cend(); ++it) {
        job.insert(it.key(), nullable(it.value()));
    }

    return job;
}

// A library chunk is searchable only while its document is indexed and its
// file is available, the same rule Library FTS applies.
const QString searchableChunkJoin = QStringLiteral(
    "FROM library_chunks c "
    "INNER JOIN library_files f ON f.id = c.library_file_id "
    "INNER JOIN library_documents d ON d.library_file_id = c.library_file_id "
);

// Bindings: ?1 model, ?2 dimensions, ?3 input version, ?4 Library id.
const QString pendingCondition = QStringLiteral(
    "LEFT JOIN embedding_sources s ON s.source_type = 'library-chunk' AND s.source_id = c.id "
    "LEFT JOIN embedding_vectors v ON v.content_hash = c.content_hash AND v.model = ?1 AND v.dimensions = ?2 AND v.input_version = ?3 "
    "WHERE c.library_id = ?4 AND d.status = 'indexed' AND f.status = 'available' "
    "AND (s.source_id IS NULL OR s.content_hash != c.content_hash OR s.scope_id != c.library_id "
    "OR s.locator IS NOT f.relative_path OR s.start_line IS NOT c.start_line OR s.end_line IS NOT c.end_line OR v.id IS NULL) "
    "AND NOT (v.id IS NULL AND EXISTS (SELECT 1 FROM embedding_input_failures x WHERE x.content_hash = c.content_hash "
    "AND x.model = ?1 AND x.dimensions = ?2 AND x.input_version = ?3 AND x.attempts >= 5)) "
);

// Living Wiki records (Core/Domains/Knowledge) that should be searchable:
// claims that still stand on active pages, and the active pages themselves.
// A page is embedded as title, blank line, body; its content_hash is the
// SHA-256 of exactly that text. Bindings: ?1 model, ?2 dimensions,
// ?3 input version, ?4 Library id.
const QString knowledgeSources = QStringLiteral(
    "SELECT 'wiki-claim' AS sourceType, k.id AS sourceId, k.library_id AS scopeId, k.content_hash AS contentHash, "
    "k.statement AS content, k.page_id AS parentId, p.slug AS locator, (length(k.statement) + 3) / 4 AS estimatedTokens "
    "FROM knowledge_claims k INNER JOIN knowledge_pages p ON p.id = k.page_id "
    "WHERE k.library_id = ?4 AND ?6 = 1 AND p.status = 'active' AND k.verification_status NOT IN ('retracted', 'stale') "
    "UNION ALL "
    "SELECT 'wiki-page' AS sourceType, p.id AS sourceId, p.library_id AS scopeId, p.content_hash AS contentHash, "
    "p.title || char(10) || char(10) || p.content AS content, NULL AS parentId, p.slug AS locator, "
    "(length(p.title) + length(p.content) + 5) / 4 AS estimatedTokens "
    "FROM knowledge_pages p WHERE p.library_id = ?4 AND ?6 = 1 AND p.status = 'active' "
    // Persistent memories formed in this Library's conversations: current
    // and replaced ones (history questions), never rejected or archived,
    // only with memory consent for the destination (?7), and personal ones
    // only when the text stays on this computer (?8). Who may read one is
    // decided by Memory's own scope rules at search time.
    "UNION ALL "
    "SELECT 'memory' AS sourceType, m.id AS sourceId, m.library_id AS scopeId, m.content_hash AS contentHash, "
    "m.content AS content, NULL AS parentId, m.subject AS locator, (length(m.content) + 3) / 4 AS estimatedTokens "
    "FROM memories m WHERE m.library_id = ?4 AND ?7 = 1 AND (m.sensitivity = 'normal' OR ?8 = 1) "
    "AND m.status IN ('active', 'superseded') AND m.review_status != 'rejected'"
);

const QString knowledgePending = QStringLiteral(
    "SELECT w.* , (v.id IS NULL) AS needsVector FROM (%1) w "
    "LEFT JOIN embedding_sources s ON s.source_type = w.sourceType AND s.source_id = w.sourceId "
    "LEFT JOIN embedding_vectors v ON v.content_hash = w.contentHash AND v.model = ?1 AND v.dimensions = ?2 AND v.input_version = ?3 "
    // upsertSource stores an empty locator (a memory with no subject) as NULL,
    // so the comparison treats the two alike; otherwise such a source stays
    // pending for ever and the indexer rewrites it in back-to-back write
    // transactions that lock every other writer out.
    "WHERE (s.source_id IS NULL OR s.content_hash != w.contentHash OR s.locator IS NOT NULLIF(w.locator, '') OR v.id IS NULL) "
    "AND NOT (v.id IS NULL AND EXISTS (SELECT 1 FROM embedding_input_failures x WHERE x.content_hash = w.contentHash "
    "AND x.model = ?1 AND x.dimensions = ?2 AND x.input_version = ?3 AND x.attempts >= 5)) "
).arg(knowledgeSources);
}

namespace EmbeddingIndex
{
namespace
{
void bindAllowed(SqliteStatement &statement, const Allowed &allowed)
{
    statement.bind(6, allowed.wiki ? 1 : 0);
    statement.bind(7, allowed.memories ? 1 : 0);
    statement.bind(8, allowed.personal ? 1 : 0);
}
}

bool hasConsent(CoreDatabase &database, const QString &libraryId, const QString &sourceClass, const QString &destination)
{
    return database.prepare(QStringLiteral("SELECT 1 FROM semantic_source_consents WHERE library_id = ? AND source_class = ? AND destination = ?"))
        .bindAll({libraryId, sourceClass, destination})
        .one()
        .has_value();
}

void setConsent(CoreDatabase &database, const QString &libraryId, const QString &sourceClass, const QString &destination, bool granted)
{
    if (granted) {
        database.prepare(QStringLiteral("INSERT OR IGNORE INTO semantic_source_consents (library_id, source_class, destination) VALUES (?, ?, ?)"))
            .bindAll({libraryId, sourceClass, destination})
            .run();
    } else {
        database.prepare(QStringLiteral("DELETE FROM semantic_source_consents WHERE library_id = ? AND source_class = ? AND destination = ?"))
            .bindAll({libraryId, sourceClass, destination})
            .run();
    }
}

QVariantMap consents(CoreDatabase &database, const QString &libraryId)
{
    QVariantMap result{{SourceClass::files, QStringList{}}, {SourceClass::wiki, QStringList{}}, {SourceClass::memories, QStringList{}}};
    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT source_class, destination FROM semantic_source_consents WHERE library_id = ? ORDER BY destination"))
                                      .bind(1, libraryId)
                                      .all()) {
        QStringList list = result.value(row.value(QStringLiteral("source_class")).toString()).toStringList();
        list.append(row.value(QStringLiteral("destination")).toString());
        result.insert(row.value(QStringLiteral("source_class")).toString(), list);
    }
    return result;
}

Allowed allowedSources(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    Allowed allowed;
    if (!isLibraryEnabled(database, libraryId)) {
        return allowed;
    }
    if (config.staysOnDevice()) {
        return {true, true, true, true};
    }
    allowed.files = hasConsent(database, libraryId, SourceClass::files, config.destination);
    allowed.wiki = hasConsent(database, libraryId, SourceClass::wiki, config.destination);
    allowed.memories = hasConsent(database, libraryId, SourceClass::memories, config.destination);
    return allowed;
}

QVariantMap librarySettings(CoreDatabase &database, const QString &libraryId)
{
    const auto row = database
                         .prepare(QStringLiteral(
                             "SELECT enabled, paused, consented_at AS consentedAt FROM semantic_library_settings WHERE library_id = ?"
                         ))
                         .bind(1, libraryId)
                         .one();
    return {
        {QStringLiteral("libraryId"), libraryId},
        {QStringLiteral("enabled"), row ? row->value(QStringLiteral("enabled")).toInt() == 1 : false},
        {QStringLiteral("paused"), row ? row->value(QStringLiteral("paused")).toInt() == 1 : false},
        {QStringLiteral("consentedAt"), row ? nullable(row->value(QStringLiteral("consentedAt"))) : QVariant::fromValue(nullptr)},
    };
}

bool isLibraryEnabled(CoreDatabase &database, const QString &libraryId)
{
    return database.prepare(QStringLiteral("SELECT enabled FROM semantic_library_settings WHERE library_id = ?"))
               .bind(1, libraryId)
               .scalar()
               .toInt()
        == 1;
}

void setLibraryEnabled(CoreDatabase &database, const QString &libraryId, bool enabled, const QString &destination)
{
    if (enabled && !destination.isEmpty()) {
        // What the Library's consent has always covered: its files and the
        // Wiki knowledge made from them. Never its conversations.
        setConsent(database, libraryId, SourceClass::files, destination, true);
        setConsent(database, libraryId, SourceClass::wiki, destination, true);
    }
    database
        .prepare(QStringLiteral(
                     "INSERT INTO semantic_library_settings (library_id, enabled, consented_at, paused, updated_at) "
                     "VALUES (?1, ?2, CASE WHEN ?2 = 1 THEN %1 ELSE NULL END, 0, %1) "
                     "ON CONFLICT(library_id) DO UPDATE SET enabled = excluded.enabled, "
                     "consented_at = CASE WHEN excluded.enabled = 1 THEN COALESCE(semantic_library_settings.consented_at, excluded.consented_at) ELSE NULL END, "
                     "paused = 0, updated_at = excluded.updated_at"
        )
                     .arg(nowSql))
        .bind(1, libraryId)
        .bind(2, enabled ? 1 : 0)
        .run();
}

void setLibraryPaused(CoreDatabase &database, const QString &libraryId, bool paused)
{
    database.prepare(QStringLiteral("UPDATE semantic_library_settings SET paused = ?, updated_at = %1 WHERE library_id = ?").arg(nowSql))
        .bind(1, paused ? 1 : 0)
        .bind(2, libraryId)
        .run();
}

QStringList enabledLibraries(CoreDatabase &database)
{
    QStringList ids;

    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral(
                                          "SELECT s.library_id AS id FROM semantic_library_settings s "
                                          "INNER JOIN libraries l ON l.id = s.library_id "
                                          "WHERE s.enabled = 1 AND l.archived_at IS NULL ORDER BY s.library_id"
                                      ))
                                      .all()) {
        ids.append(row.value(QStringLiteral("id")).toString());
    }

    return ids;
}

QList<SourceText> pendingLibraryChunks(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config, int limit)
{
    QList<SourceText> pending;
    if (!allowedSources(database, libraryId, config).files) {
        return pending;
    }
    const auto rows = database
                          .prepare(QStringLiteral(
                                       "SELECT c.id AS sourceId, c.library_id AS scopeId, c.content_hash AS contentHash, c.content AS content, "
                                       "c.library_file_id AS parentId, f.relative_path AS locator, c.start_line AS startLine, "
                                       "c.end_line AS endLine, c.estimated_tokens AS estimatedTokens "
                                   )
                                   + searchableChunkJoin + pendingCondition
                                   + QStringLiteral("ORDER BY f.relative_path COLLATE NOCASE ASC, c.ordinal ASC, c.id ASC LIMIT ?"))
                          .bind(1, config.model)
                          .bind(2, config.dimensions)
                          .bind(3, config.inputVersion)
                          .bind(4, libraryId)
                          .bind(5, std::max(1, limit))
                          .all();

    for (const QVariantMap &row : rows) {
        SourceText source;
        source.sourceType = Retrieval::SourceType::libraryChunk;
        source.sourceId = row.value(QStringLiteral("sourceId")).toString();
        source.scopeType = Retrieval::ScopeType::library;
        source.scopeId = row.value(QStringLiteral("scopeId")).toString();
        source.contentHash = row.value(QStringLiteral("contentHash")).toString();
        source.content = row.value(QStringLiteral("content")).toString();
        source.parentId = row.value(QStringLiteral("parentId")).toString();
        source.locator = row.value(QStringLiteral("locator")).toString();
        source.startLine = row.value(QStringLiteral("startLine")).toInt();
        source.endLine = row.value(QStringLiteral("endLine")).toInt();
        source.estimatedTokens = row.value(QStringLiteral("estimatedTokens")).toInt();
        pending.append(source);
    }

    return pending;
}

QList<SourceText> pendingKnowledgeSources(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config, int limit)
{
    QList<SourceText> pending;
    const Allowed allowed = allowedSources(database, libraryId, config);
    auto statement = database.prepare(knowledgePending + QStringLiteral("ORDER BY w.sourceType ASC, w.locator ASC, w.sourceId ASC LIMIT ?5"));
    statement.bind(1, config.model).bind(2, config.dimensions).bind(3, config.inputVersion).bind(4, libraryId).bind(5, std::max(1, limit));
    bindAllowed(statement, allowed);
    const auto rows = statement.all();

    for (const QVariantMap &row : rows) {
        SourceText source;
        source.sourceType = row.value(QStringLiteral("sourceType")).toString();
        source.sourceId = row.value(QStringLiteral("sourceId")).toString();
        source.scopeType = Retrieval::ScopeType::library;
        source.scopeId = row.value(QStringLiteral("scopeId")).toString();
        source.contentHash = row.value(QStringLiteral("contentHash")).toString();
        source.content = row.value(QStringLiteral("content")).toString();
        source.parentId = row.value(QStringLiteral("parentId")).toString();
        source.locator = row.value(QStringLiteral("locator")).toString();
        source.estimatedTokens = std::max(1, row.value(QStringLiteral("estimatedTokens")).toInt());
        // Checked again here: a memory's text leaves the computer only when
        // admission still allows it.
        if (source.sourceType == Retrieval::SourceType::memory && !config.staysOnDevice()
            && !Memory::Admission::mayLeaveDevice(source.content, QStringLiteral("normal"))) {
            continue;
        }
        pending.append(source);
    }

    return pending;
}

QList<SourceText> pendingLibrarySources(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config, int limit)
{
    QList<SourceText> pending = pendingLibraryChunks(database, libraryId, config, limit);

    if (pending.size() < limit) {
        pending.append(pendingKnowledgeSources(database, libraryId, config, limit - static_cast<int>(pending.size())));
    }

    return pending;
}

QString currentContentHash(CoreDatabase &database, const SourceText &source)
{
    QString sql;

    if (source.sourceType == Retrieval::SourceType::libraryChunk) {
        sql = QStringLiteral("SELECT content_hash FROM library_chunks WHERE id = ? AND library_id = ?");
    } else if (source.sourceType == Retrieval::SourceType::wikiClaim) {
        sql = QStringLiteral("SELECT content_hash FROM knowledge_claims WHERE id = ? AND library_id = ?");
    } else if (source.sourceType == Retrieval::SourceType::wikiPage) {
        sql = QStringLiteral("SELECT content_hash FROM knowledge_pages WHERE id = ? AND library_id = ?");
    } else if (source.sourceType == Retrieval::SourceType::memory) {
        sql = QStringLiteral("SELECT content_hash FROM memories WHERE id = ? AND library_id = ?");
    } else {
        return {};
    }

    return database.prepare(sql).bind(1, source.sourceId).bind(2, source.scopeId).scalar().toString();
}

PendingSummary pendingLibrarySummary(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    // For a Library that is off: what turning it on would send (its files
    // and Wiki knowledge; memories only with their own consent).
    Allowed allowed = allowedSources(database, libraryId, config);
    if (!isLibraryEnabled(database, libraryId)) {
        allowed.files = true;
        allowed.wiki = true;
        allowed.memories = config.staysOnDevice() || hasConsent(database, libraryId, SourceClass::memories, config.destination);
        allowed.personal = config.staysOnDevice();
    }
    const auto row = database
                         .prepare(QStringLiteral(
                                      "SELECT COUNT(*) AS items, "
                                      "COUNT(DISTINCT CASE WHEN v.id IS NULL THEN c.content_hash END) AS uniqueContent "
                                  )
                                  + searchableChunkJoin + pendingCondition)
                         .bind(1, config.model)
                         .bind(2, config.dimensions)
                         .bind(3, config.inputVersion)
                         .bind(4, libraryId)
                         .one();
    // Tokens once per distinct hash that needs the API.
    const QVariant tokens = database
                                .prepare(QStringLiteral(
                                    "SELECT COALESCE(SUM(tokens), 0) FROM ("
                                    "SELECT MAX(c.estimated_tokens) AS tokens FROM library_chunks c "
                                    "INNER JOIN library_files f ON f.id = c.library_file_id "
                                    "INNER JOIN library_documents d ON d.library_file_id = c.library_file_id "
                                    "WHERE c.library_id = ?1 AND d.status = 'indexed' AND f.status = 'available' "
                                    "AND NOT EXISTS (SELECT 1 FROM embedding_vectors v WHERE v.content_hash = c.content_hash "
                                    "AND v.model = ?2 AND v.dimensions = ?3 AND v.input_version = ?4) "
                                    "AND NOT EXISTS (SELECT 1 FROM embedding_input_failures x WHERE x.content_hash = c.content_hash "
                                    "AND x.model = ?2 AND x.dimensions = ?3 AND x.input_version = ?4 AND x.attempts >= 5) "
                                    "GROUP BY c.content_hash)"
                                ))
                                .bind(1, libraryId)
                                .bind(2, config.model)
                                .bind(3, config.dimensions)
                                .bind(4, config.inputVersion)
                                .scalar();
    PendingSummary summary;
    if (allowed.files) {
        summary.items = row ? row->value(QStringLiteral("items")).toInt() : 0;
        summary.uniqueContent = row ? row->value(QStringLiteral("uniqueContent")).toInt() : 0;
        summary.estimatedTokens = tokens.toLongLong();
    }
    // Wiki records of the Library ride along with its chunks.
    auto knowledgeStatement = database.prepare(QStringLiteral(
                                                   "SELECT COUNT(*) AS items, COUNT(DISTINCT CASE WHEN needsVector THEN contentHash END) AS uniqueContent, "
                                                   "COALESCE(SUM(CASE WHEN needsVector THEN estimatedTokens ELSE 0 END), 0) AS tokens FROM (%1)"
    )
                                                   .arg(knowledgePending));
    knowledgeStatement.bind(1, config.model).bind(2, config.dimensions).bind(3, config.inputVersion).bind(4, libraryId);
    bindAllowed(knowledgeStatement, allowed);
    const auto knowledge = knowledgeStatement.one();

    if (knowledge) {
        summary.items += knowledge->value(QStringLiteral("items")).toInt();
        summary.uniqueContent += knowledge->value(QStringLiteral("uniqueContent")).toInt();
        summary.estimatedTokens += knowledge->value(QStringLiteral("tokens")).toLongLong();
    }

    return summary;
}

int removeStaleLibrarySources(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    const Allowed allowed = allowedSources(database, libraryId, config);
    if (!allowed.files) {
        // Consent withdrawn for where vectors are made: the file rows go.
        database.prepare(QStringLiteral("DELETE FROM embedding_sources WHERE source_type = 'library-chunk' AND scope_type = 'library' AND scope_id = ?"))
            .bind(1, libraryId)
            .run();
    }
    database
        .prepare(QStringLiteral(
            "DELETE FROM embedding_sources WHERE source_type = 'library-chunk' AND scope_type = 'library' AND scope_id = ?1 "
            "AND NOT EXISTS (SELECT 1 FROM library_chunks c "
            "INNER JOIN library_files f ON f.id = c.library_file_id "
            "INNER JOIN library_documents d ON d.library_file_id = c.library_file_id "
            "WHERE c.id = embedding_sources.source_id AND c.library_id = ?1 "
            "AND d.status = 'indexed' AND f.status = 'available')"
        ))
        .bind(1, libraryId)
        .run();
    int removed = database.changes();
    // Wiki records that were retracted, went stale, were deprecated or
    // merged, or changed text since they were embedded.
    // Also when consent for them was withdrawn.
    auto stale = database.prepare(QStringLiteral(
        "DELETE FROM embedding_sources WHERE source_type IN ('wiki-claim', 'wiki-page', 'memory') AND scope_type = 'library' AND scope_id = ?4 "
        "AND NOT EXISTS (SELECT 1 FROM (%1) w WHERE w.sourceType = embedding_sources.source_type "
        "AND w.sourceId = embedding_sources.source_id AND w.contentHash = embedding_sources.content_hash)"
    ).arg(knowledgeSources));
    stale.bind(4, libraryId);
    bindAllowed(stale, allowed);
    stale.run();
    removed += database.changes();
    return removed;
}

QSet<QString> existingVectors(CoreDatabase &database, const QStringList &hashes, const EmbeddingConfig &config)
{
    QSet<QString> found;
    const QStringList unique = uniqueIds(hashes);

    for (qsizetype start = 0; start < unique.size(); start += 400) {
        const QStringList slice = unique.mid(start, 400);
        auto statement = database.prepare(QStringLiteral(
            "SELECT content_hash AS hash FROM embedding_vectors WHERE model = ? AND dimensions = ? AND input_version = ? "
            "AND content_hash IN (%1)"
        ).arg(placeholders(slice.size())));
        statement.bind(1, config.model).bind(2, config.dimensions).bind(3, config.inputVersion);

        for (qsizetype index = 0; index < slice.size(); ++index) {
            statement.bind(static_cast<int>(index) + 4, slice.at(index));
        }

        for (const QVariantMap &row : statement.all()) {
            found.insert(row.value(QStringLiteral("hash")).toString());
        }
    }

    return found;
}

void storeVector(CoreDatabase &database, const QString &contentHash, const EmbeddingConfig &config, const QVector<float> &vector, int tokenCount)
{
    if (vector.size() != config.dimensions) {
        throw CoreError(QStringLiteral("An embedding has %1 dimensions; %2 were expected.").arg(vector.size()).arg(config.dimensions));
    }

    database
        .prepare(QStringLiteral(
            "INSERT INTO embedding_vectors (content_hash, model, dimensions, input_version, vector, token_count) "
            "VALUES (?, ?, ?, ?, ?, ?) ON CONFLICT(content_hash, model, dimensions, input_version) DO NOTHING"
        ))
        .bind(1, contentHash)
        .bind(2, config.model)
        .bind(3, config.dimensions)
        .bind(4, config.inputVersion)
        .bind(5, VectorCodec::encode(vector))
        .bind(6, std::max(0, tokenCount))
        .run();
}

QVector<float> vectorFor(CoreDatabase &database, const QString &contentHash, const EmbeddingConfig &config)
{
    const QVariant blob = database
                              .prepare(QStringLiteral(
                                  "SELECT vector FROM embedding_vectors WHERE content_hash = ? AND model = ? AND dimensions = ? AND input_version = ?"
                              ))
                              .bind(1, contentHash)
                              .bind(2, config.model)
                              .bind(3, config.dimensions)
                              .bind(4, config.inputVersion)
                              .scalar();
    return VectorCodec::decode(blob.toByteArray(), config.dimensions);
}

void upsertSource(CoreDatabase &database, const SourceText &source)
{
    database
        .prepare(QStringLiteral(
                     "INSERT INTO embedding_sources (source_type, source_id, scope_type, scope_id, content_hash, parent_id, locator, "
                     "start_line, end_line, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, %1) "
                     "ON CONFLICT(source_type, source_id) DO UPDATE SET scope_type = excluded.scope_type, "
                     "scope_id = excluded.scope_id, content_hash = excluded.content_hash, parent_id = excluded.parent_id, "
                     "locator = excluded.locator, start_line = excluded.start_line, end_line = excluded.end_line, "
                     "updated_at = excluded.updated_at"
        )
                     .arg(nowSql))
        .bind(1, source.sourceType)
        .bind(2, source.sourceId)
        .bind(3, source.scopeType)
        .bind(4, source.scopeId)
        .bind(5, source.contentHash)
        .bind(6, nullableString(source.parentId))
        .bind(7, nullableString(source.locator))
        .bind(8, source.startLine > 0 ? QVariant(source.startLine) : QVariant())
        .bind(9, source.endLine > 0 ? QVariant(source.endLine) : QVariant())
        .run();
}

void removeSource(CoreDatabase &database, const QString &sourceType, const QString &sourceId)
{
    database.prepare(QStringLiteral("DELETE FROM embedding_sources WHERE source_type = ? AND source_id = ?"))
        .bind(1, sourceType)
        .bind(2, sourceId)
        .run();
}

int removeScope(CoreDatabase &database, const QString &scopeType, const QString &scopeId)
{
    database.prepare(QStringLiteral("DELETE FROM embedding_sources WHERE scope_type = ? AND scope_id = ?"))
        .bind(1, scopeType)
        .bind(2, scopeId)
        .run();
    return database.changes();
}

int collectGarbage(CoreDatabase &database, const EmbeddingConfig &config)
{
    database
        .prepare(QStringLiteral(
            "DELETE FROM embedding_vectors WHERE NOT (model = ? AND dimensions = ? AND input_version = ?) "
            "OR NOT EXISTS (SELECT 1 FROM embedding_sources s WHERE s.content_hash = embedding_vectors.content_hash)"
        ))
        .bind(1, config.model)
        .bind(2, config.dimensions)
        .bind(3, config.inputVersion)
        .run();
    const int removed = database.changes();
    // Refusals belong to a configuration and a text that still exists.
    database
        .prepare(QStringLiteral(
            "DELETE FROM embedding_input_failures WHERE NOT (model = ? AND dimensions = ? AND input_version = ?) "
            "OR (NOT EXISTS (SELECT 1 FROM library_chunks c WHERE c.content_hash = embedding_input_failures.content_hash) "
            "AND NOT EXISTS (SELECT 1 FROM knowledge_claims k WHERE k.content_hash = embedding_input_failures.content_hash) "
            "AND NOT EXISTS (SELECT 1 FROM knowledge_pages p WHERE p.content_hash = embedding_input_failures.content_hash) "
            "AND NOT EXISTS (SELECT 1 FROM memories m WHERE m.content_hash = embedding_input_failures.content_hash))"
        ))
        .bind(1, config.model)
        .bind(2, config.dimensions)
        .bind(3, config.inputVersion)
        .run();
    return removed;
}

int recordInputFailure(CoreDatabase &database, const QString &contentHash, const EmbeddingConfig &config, const QString &error, bool quarantine)
{
    database
        .prepare(QStringLiteral(
            "INSERT INTO embedding_input_failures (content_hash, model, dimensions, input_version, error, attempts, first_failed_at, last_failed_at) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, %1, %1) "
            "ON CONFLICT(content_hash, model, dimensions, input_version) DO UPDATE SET error = excluded.error, "
            "attempts = MAX(embedding_input_failures.attempts + 1, excluded.attempts), last_failed_at = excluded.last_failed_at"
        ).arg(nowSql))
        .bindAll({contentHash, config.model, config.dimensions, config.inputVersion, error.left(500), quarantine ? quarantineAttempts : 1})
        .run();
    return database
        .prepare(QStringLiteral("SELECT attempts FROM embedding_input_failures WHERE content_hash = ? AND model = ? AND dimensions = ? AND input_version = ?"))
        .bindAll({contentHash, config.model, config.dimensions, config.inputVersion})
        .scalar()
        .toInt();
}

QHash<QString, int> inputFailures(CoreDatabase &database, const QStringList &hashes, const EmbeddingConfig &config)
{
    QHash<QString, int> result;

    if (hashes.isEmpty()) {
        return result;
    }

    QStringList placeholders;
    QVariantList values{config.model, config.dimensions, config.inputVersion};

    for (const QString &hash : hashes) {
        placeholders.append(QStringLiteral("?"));
        values.append(hash);
    }

    auto statement = database.prepare(QStringLiteral(
        "SELECT content_hash AS hash, attempts FROM embedding_input_failures WHERE model = ? AND dimensions = ? AND input_version = ? "
        "AND content_hash IN (%1)"
    ).arg(placeholders.join(QLatin1Char(','))));
    statement.bindAll(values);

    for (const QVariantMap &row : statement.all()) {
        result.insert(row.value(QStringLiteral("hash")).toString(), row.value(QStringLiteral("attempts")).toInt());
    }

    return result;
}

QVariantMap skippedInputs(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config, int samples)
{
    const QString from = QStringLiteral(
        "FROM embedding_input_failures x INNER JOIN library_chunks c ON c.content_hash = x.content_hash AND c.library_id = ?4 "
        "INNER JOIN library_files f ON f.id = c.library_file_id "
        "WHERE x.model = ?1 AND x.dimensions = ?2 AND x.input_version = ?3 AND x.attempts >= %1 "
    ).arg(quarantineAttempts);
    const int count = database.prepare(QStringLiteral("SELECT COUNT(*) ") + from)
                          .bindAll({config.model, config.dimensions, config.inputVersion, libraryId})
                          .scalar()
                          .toInt();
    QVariantList list;

    if (count > 0) {
        for (const QVariantMap &row : database
                                          .prepare(QStringLiteral("SELECT f.relative_path AS relativePath, c.start_line AS startLine, c.end_line AS endLine, x.error AS error ")
                                                   + from + QStringLiteral("ORDER BY f.relative_path, c.ordinal LIMIT ?5"))
                                          .bindAll({config.model, config.dimensions, config.inputVersion, libraryId, std::max(1, samples)})
                                          .all()) {
            list.append(row);
        }
    }

    return {{QStringLiteral("count"), count}, {QStringLiteral("samples"), list}};
}

int clearInputFailures(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    database
        .prepare(QStringLiteral(
            "DELETE FROM embedding_input_failures WHERE model = ? AND dimensions = ? AND input_version = ? "
            "AND content_hash IN (SELECT content_hash FROM library_chunks WHERE library_id = ?)"
        ))
        .bindAll({config.model, config.dimensions, config.inputVersion, libraryId})
        .run();
    return database.changes();
}

QString lifecycleOf(const QVariantMap &job, bool enabled, int pending, bool requestInFlight)
{
    if (!enabled) {
        return QStringLiteral("off");
    }

    const QString status = job.value(QStringLiteral("status")).toString();
    const QString reason = job.value(QStringLiteral("pauseReason")).toString();

    if (status == JobStatus::queued || status == JobStatus::running) {
        if (job.value(QStringLiteral("nextAttemptAt")).typeId() == QMetaType::QString) {
            if (reason == PauseReason::renewingBudget) {
                return QStringLiteral("waiting-budget");
            }
            if (reason == PauseReason::interactive) {
                return QStringLiteral("waiting-chat");
            }
            return QStringLiteral("waiting-provider");
        }

        if (status == JobStatus::queued) {
            return QStringLiteral("queued");
        }

        return requestInFlight || job.value(QStringLiteral("requestCount")).toInt() > 0 || job.value(QStringLiteral("processedItems")).toInt() > 0
                   ? QStringLiteral("running")
                   : QStringLiteral("preparing");
    }

    if (status == JobStatus::paused) {
        if (reason == PauseReason::user) {
            return QStringLiteral("paused");
        }
        if (reason == PauseReason::notConfigured || reason == PauseReason::unauthorized) {
            return QStringLiteral("needs-credential");
        }
        if (reason == PauseReason::authorization || reason == PauseReason::pricing || reason == PauseReason::budget) {
            return QStringLiteral("needs-authorization");
        }
        if (reason == PauseReason::configuration) {
            return QStringLiteral("needs-configuration");
        }
        return QStringLiteral("paused");
    }

    if (status == JobStatus::failed) {
        return QStringLiteral("failed");
    }

    if (status == JobStatus::cancelled) {
        return QStringLiteral("paused");
    }

    return pending > 0 ? QStringLiteral("outdated") : QStringLiteral("completed");
}

QVariantMap memoryCounts(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    const auto row = database
                         .prepare(QStringLiteral(
                             "SELECT COUNT(*) AS memories, COUNT(v.id) AS searchable FROM memories m "
                             "LEFT JOIN embedding_sources s ON s.source_type = 'memory' AND s.source_id = m.id AND s.content_hash = m.content_hash "
                             "LEFT JOIN embedding_vectors v ON v.content_hash = s.content_hash AND v.model = ? AND v.dimensions = ? AND v.input_version = ? "
                             "WHERE m.library_id = ? AND m.status = 'active'"
                         ))
                         .bind(1, config.model)
                         .bind(2, config.dimensions)
                         .bind(3, config.inputVersion)
                         .bind(4, libraryId)
                         .one();
    return {{QStringLiteral("memories"), row ? row->value(QStringLiteral("memories")).toInt() : 0},
            {QStringLiteral("searchable"), row ? row->value(QStringLiteral("searchable")).toInt() : 0}};
}

ScopeCounts scopeCounts(CoreDatabase &database, const QString &scopeType, const QString &scopeId, const EmbeddingConfig &config)
{
    const auto row = database
                         .prepare(QStringLiteral(
                             "SELECT COUNT(*) AS sources, COUNT(v.id) AS searchable FROM embedding_sources s "
                             "LEFT JOIN embedding_vectors v ON v.content_hash = s.content_hash AND v.model = ? AND v.dimensions = ? "
                             "AND v.input_version = ? WHERE s.scope_type = ? AND s.scope_id = ?"
                         ))
                         .bind(1, config.model)
                         .bind(2, config.dimensions)
                         .bind(3, config.inputVersion)
                         .bind(4, scopeType)
                         .bind(5, scopeId)
                         .one();
    ScopeCounts counts;
    counts.sources = row ? row->value(QStringLiteral("sources")).toInt() : 0;
    counts.searchable = row ? row->value(QStringLiteral("searchable")).toInt() : 0;
    return counts;
}

int vectorCount(CoreDatabase &database)
{
    return database.prepare(QStringLiteral("SELECT COUNT(*) FROM embedding_vectors")).scalar().toInt();
}

std::optional<QVariantMap> activeJob(CoreDatabase &database, const QString &scopeType, const QString &scopeId)
{
    const auto row = database
                         .prepare(QStringLiteral("SELECT %1 FROM embedding_jobs WHERE scope_type = ? AND scope_id = ? "
                                                 "AND status IN ('queued', 'running', 'paused') LIMIT 1")
                                      .arg(jobColumns))
                         .bind(1, scopeType)
                         .bind(2, scopeId)
                         .one();
    return row ? std::optional<QVariantMap>(jobMap(*row)) : std::nullopt;
}

std::optional<QVariantMap> latestJob(CoreDatabase &database, const QString &scopeType, const QString &scopeId)
{
    if (auto active = activeJob(database, scopeType, scopeId)) {
        return active;
    }

    const auto row = database
                         .prepare(QStringLiteral("SELECT %1 FROM embedding_jobs WHERE scope_type = ? AND scope_id = ? "
                                                 "ORDER BY created_at DESC, rowid DESC LIMIT 1")
                                      .arg(jobColumns))
                         .bind(1, scopeType)
                         .bind(2, scopeId)
                         .one();
    return row ? std::optional<QVariantMap>(jobMap(*row)) : std::nullopt;
}

std::optional<QVariantMap> job(CoreDatabase &database, const QString &jobId)
{
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM embedding_jobs WHERE id = ?").arg(jobColumns)).bind(1, jobId).one();
    return row ? std::optional<QVariantMap>(jobMap(*row)) : std::nullopt;
}

QVariantMap ensureJob(CoreDatabase &database, const QString &scopeType, const QString &scopeId, const EmbeddingConfig &config)
{
    if (auto active = activeJob(database, scopeType, scopeId)) {
        return *active;
    }

    const QString id = newId();
    database
        .prepare(QStringLiteral(
            "INSERT INTO embedding_jobs (id, scope_type, scope_id, status, model, dimensions) VALUES (?, ?, ?, 'queued', ?, ?)"
        ))
        .bind(1, id)
        .bind(2, scopeType)
        .bind(3, scopeId)
        .bind(4, config.model)
        .bind(5, config.dimensions)
        .run();
    return *job(database, id);
}

void updateJob(CoreDatabase &database, const QString &jobId, const QVariantMap &fields)
{
    static const QHash<QString, QString> columns{
        {QStringLiteral("status"), QStringLiteral("status")},
        {QStringLiteral("totalItems"), QStringLiteral("total_items")},
        {QStringLiteral("processedItems"), QStringLiteral("processed_items")},
        {QStringLiteral("embeddedItems"), QStringLiteral("embedded_items")},
        {QStringLiteral("reusedItems"), QStringLiteral("reused_items")},
        {QStringLiteral("removedItems"), QStringLiteral("removed_items")},
        {QStringLiteral("tokensUsed"), QStringLiteral("tokens_used")},
        {QStringLiteral("requestCount"), QStringLiteral("request_count")},
        {QStringLiteral("attemptCount"), QStringLiteral("attempt_count")},
        {QStringLiteral("errorMessage"), QStringLiteral("error_message")},
        {QStringLiteral("pauseReason"), QStringLiteral("pause_reason")},
        {QStringLiteral("nextAttemptAt"), QStringLiteral("next_attempt_at")},
        {QStringLiteral("startedAt"), QStringLiteral("started_at")},
        {QStringLiteral("completedAt"), QStringLiteral("completed_at")},
    };
    QStringList assignments;
    QVariantList values;

    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const QString column = columns.value(it.key());

        if (column.isEmpty()) {
            throw CoreError(QStringLiteral("Unknown embedding job field \"%1\".").arg(it.key()));
        }

        assignments.append(column + QStringLiteral(" = ?"));
        const QVariant value = it.value();
        values.append(value.typeId() == QMetaType::Nullptr ? QVariant() : value);
    }

    assignments.append(QStringLiteral("updated_at = %1").arg(nowSql));
    auto statement = database.prepare(QStringLiteral("UPDATE embedding_jobs SET %1 WHERE id = ?").arg(assignments.join(QStringLiteral(", "))));

    for (qsizetype index = 0; index < values.size(); ++index) {
        statement.bind(static_cast<int>(index) + 1, values.at(index));
    }

    statement.bind(static_cast<int>(values.size()) + 1, jobId).run();
}

int recoverInterruptedJobs(CoreDatabase &database)
{
    database.prepare(QStringLiteral("UPDATE embedding_jobs SET status = 'queued', next_attempt_at = NULL, updated_at = %1 WHERE status = 'running'").arg(nowSql)).run();
    return database.changes();
}

QList<QVariantMap> runnableJobs(CoreDatabase &database, const QDateTime &now)
{
    QList<QVariantMap> jobs;

    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT %1 FROM embedding_jobs WHERE status IN ('queued', 'running') "
                                                              "AND (next_attempt_at IS NULL OR next_attempt_at <= ?) "
                                                              "ORDER BY created_at ASC, rowid ASC")
                                                   .arg(jobColumns))
                                      .bind(1, JsCompat::isoTimestamp(now))
                                      .all()) {
        jobs.append(jobMap(row));
    }

    return jobs;
}

QDateTime nextQueuedAttempt(CoreDatabase &database)
{
    const QVariant next = database
                              .prepare(QStringLiteral(
                                  "SELECT MIN(next_attempt_at) FROM embedding_jobs WHERE status = 'queued' AND next_attempt_at IS NOT NULL"
                              ))
                              .scalar();
    return next.isNull() ? QDateTime() : QDateTime::fromString(next.toString(), Qt::ISODateWithMs);
}

QString usageDay(const QDateTime &now)
{
    return now.toUTC().date().toString(Qt::ISODate);
}

void addUsage(CoreDatabase &database, const QDateTime &now, int tokens, int requests)
{
    database
        .prepare(QStringLiteral(
            "INSERT INTO embedding_usage (day, tokens, requests) VALUES (?, ?, ?) "
            "ON CONFLICT(day) DO UPDATE SET tokens = tokens + excluded.tokens, requests = requests + excluded.requests"
        ))
        .bind(1, usageDay(now))
        .bind(2, std::max(0, tokens))
        .bind(3, std::max(0, requests))
        .run();
}

qint64 tokensUsedOn(CoreDatabase &database, const QDateTime &now)
{
    return database.prepare(QStringLiteral("SELECT tokens FROM embedding_usage WHERE day = ?")).bind(1, usageDay(now)).scalar().toLongLong();
}

QVariantMap libraryStatus(CoreDatabase &database, const QString &libraryId, const EmbeddingConfig &config)
{
    QVariantMap status = librarySettings(database, libraryId);
    const ScopeCounts counts = scopeCounts(database, Retrieval::ScopeType::library, libraryId, config);
    const bool enabled = status.value(QStringLiteral("enabled")).toBool();
    const PendingSummary pending = pendingLibrarySummary(database, libraryId, config);
    const auto latest = latestJob(database, Retrieval::ScopeType::library, libraryId);
    status.insert(QStringLiteral("model"), config.model);
    status.insert(QStringLiteral("dimensions"), config.dimensions);
    status.insert(QStringLiteral("sources"), counts.sources);
    status.insert(QStringLiteral("searchable"), counts.searchable);
    status.insert(QStringLiteral("pending"), pending.items);
    status.insert(QStringLiteral("pendingContent"), pending.uniqueContent);
    status.insert(QStringLiteral("pendingTokens"), pending.estimatedTokens);
    status.insert(QStringLiteral("job"), latest ? QVariant(*latest) : QVariant::fromValue(nullptr));

    // One word the UI can switch on.
    QString state = QStringLiteral("off");

    if (enabled) {
        const QString jobStatus = latest ? latest->value(QStringLiteral("status")).toString() : QString();

        if (jobStatus == JobStatus::running || jobStatus == JobStatus::queued) {
            state = latest->value(QStringLiteral("nextAttemptAt")).typeId() == QMetaType::QString ? QStringLiteral("waiting") : QStringLiteral("indexing");
        } else if (jobStatus == JobStatus::paused) {
            state = QStringLiteral("paused");
        } else if (jobStatus == JobStatus::failed) {
            state = QStringLiteral("failed");
        } else if (pending.items > 0) {
            state = QStringLiteral("outdated");
        } else {
            state = QStringLiteral("ready");
        }
    }

    status.insert(QStringLiteral("state"), state);
    status.insert(QStringLiteral("lifecycle"), lifecycleOf(latest.value_or(QVariantMap()), enabled, pending.items));
    status.insert(QStringLiteral("reason"), latest ? latest->value(QStringLiteral("pauseReason")) : QVariant());
    const Spending::Price price = Spending::embeddingPrice(config.destination, config.model);
    status.insert(QStringLiteral("destination"), config.destination);
    status.insert(QStringLiteral("priceKnown"), price.known);
    status.insert(QStringLiteral("priceFree"), price.free);
    status.insert(QStringLiteral("pricePerMillion"), price.inputPerMillion);
    status.insert(QStringLiteral("pendingCostUsd"), Spending::costUsd(price, pending.estimatedTokens, 0));
    status.insert(QStringLiteral("skipped"), skippedInputs(database, libraryId, config));
    return status;
}
}
