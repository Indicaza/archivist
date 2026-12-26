#include "knowledge_aliases.h"

#include <QSet>

#include <algorithm>

namespace KnowledgeAliases
{
QString normalize(const QString &text)
{
    const QString folded = text.normalized(QString::NormalizationForm_KC).toLower();
    QString result;
    result.reserve(folded.size());
    bool space = false;
    for (const QChar character : folded) {
        if (character.isLetterOrNumber()) {
            if (space && !result.isEmpty()) {
                result.append(QLatin1Char(' '));
            }
            space = false;
            result.append(character);
        } else {
            space = true;
        }
    }
    return result;
}

QVariantMap add(CoreDatabase &database, const QString &pageId, const QString &alias)
{
    const auto fail = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    const QString trimmed = alias.simplified();
    const QString normalized = normalize(trimmed);
    if (normalized.size() < 2 || trimmed.size() > 80) {
        return fail(QStringLiteral("An alias is 2 to 80 characters with at least one letter or digit."));
    }
    const auto page = database.prepare(QStringLiteral("SELECT library_id AS libraryId, title FROM knowledge_pages WHERE id = ? AND status = 'active'"))
                          .bind(1, pageId)
                          .one();
    if (!page) {
        return fail(QStringLiteral("That Wiki page doesn't exist or isn't active."));
    }
    const QString libraryId = page->value(QStringLiteral("libraryId")).toString();
    if (normalize(page->value(QStringLiteral("title")).toString()) == normalized) {
        return fail(QStringLiteral("That is already the page's title."));
    }
    // One meaning per name: another page's title or alias is refused.
    for (const QVariantMap &other : database.prepare(QStringLiteral("SELECT id, title FROM knowledge_pages WHERE library_id = ? AND status = 'active' AND id <> ?"))
                                        .bind(1, libraryId)
                                        .bind(2, pageId)
                                        .all()) {
        if (normalize(other.value(QStringLiteral("title")).toString()) == normalized) {
            return fail(QStringLiteral("“%1” is the title of another page.").arg(other.value(QStringLiteral("title")).toString()));
        }
    }
    const auto taken = database
                           .prepare(QStringLiteral("SELECT p.title FROM knowledge_aliases a INNER JOIN knowledge_pages p ON p.id = a.page_id "
                                                   "WHERE a.library_id = ? AND a.normalized = ? AND a.page_id <> ? AND p.status = 'active' LIMIT 1"))
                           .bind(1, libraryId)
                           .bind(2, normalized)
                           .bind(3, pageId)
                           .one();
    if (taken) {
        return fail(QStringLiteral("“%1” already names “%2”.").arg(trimmed, taken->value(QStringLiteral("title")).toString()));
    }
    database.prepare(QStringLiteral("INSERT INTO knowledge_aliases (page_id, library_id, alias, normalized) VALUES (?, ?, ?, ?) "
                                    "ON CONFLICT(page_id, normalized) DO UPDATE SET alias = excluded.alias"))
        .bind(1, pageId)
        .bind(2, libraryId)
        .bind(3, trimmed)
        .bind(4, normalized)
        .run();
    return {{QStringLiteral("ok"), true}, {QStringLiteral("alias"), trimmed}, {QStringLiteral("normalized"), normalized}};
}

bool remove(CoreDatabase &database, const QString &pageId, const QString &alias)
{
    const QString normalized = normalize(alias);
    const bool existed = database.prepare(QStringLiteral("SELECT 1 FROM knowledge_aliases WHERE page_id = ? AND normalized = ?"))
                             .bind(1, pageId)
                             .bind(2, normalized)
                             .scalar()
                             .isValid();
    database.prepare(QStringLiteral("DELETE FROM knowledge_aliases WHERE page_id = ? AND normalized = ?")).bind(1, pageId).bind(2, normalized).run();
    return existed;
}

QVariantList list(CoreDatabase &database, const QString &pageId)
{
    QVariantList result;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT alias, normalized, created_at AS createdAt FROM knowledge_aliases WHERE page_id = ? ORDER BY normalized"))
                                      .bind(1, pageId)
                                      .all()) {
        result.append(row);
    }
    return result;
}

QList<Match> resolve(CoreDatabase &database, const QString &libraryId, const QString &text)
{
    QList<Match> matches;
    const QString haystack = QLatin1Char(' ') + normalize(text) + QLatin1Char(' ');
    if (libraryId.isEmpty() || haystack.trimmed().isEmpty()) {
        return matches;
    }
    const QList<QVariantMap> rows = database
                                        .prepare(QStringLiteral("SELECT a.page_id AS pageId, p.title AS title, a.alias AS alias, a.normalized AS normalized "
                                                                "FROM knowledge_aliases a INNER JOIN knowledge_pages p ON p.id = a.page_id "
                                                                "WHERE a.library_id = ? AND p.status = 'active' ORDER BY length(a.normalized) DESC, a.normalized LIMIT 5000"))
                                        .bind(1, libraryId)
                                        .all();
    QSet<QString> pages;
    for (const QVariantMap &row : rows) {
        const QString pageId = row.value(QStringLiteral("pageId")).toString();
        if (pages.contains(pageId)) {
            continue;
        }
        if (haystack.contains(QLatin1Char(' ') + row.value(QStringLiteral("normalized")).toString() + QLatin1Char(' '))) {
            pages.insert(pageId);
            matches.append({pageId, row.value(QStringLiteral("title")).toString(), row.value(QStringLiteral("alias")).toString()});
        }
    }
    return matches;
}
}
