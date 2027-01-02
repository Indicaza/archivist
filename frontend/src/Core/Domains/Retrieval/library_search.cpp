#include "library_search.h"

#include <QElapsedTimer>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QVariantList>

#include <algorithm>

namespace
{
QStringList words(const QString &query)
{
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}_]+"));
    QStringList result;
    for (auto it = word.globalMatch(query); it.hasNext() && result.size() < 12;) {
        result.append(it.next().captured(0));
    }
    return result;
}

QString placeholders(int count)
{
    QStringList marks;
    for (int index = 0; index < count; ++index) {
        marks.append(QStringLiteral("?"));
    }
    return marks.join(QLatin1Char(','));
}

QString likeEscaped(QString text)
{
    text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    text.replace(QLatin1Char('%'), QStringLiteral("\\%"));
    text.replace(QLatin1Char('_'), QStringLiteral("\\_"));
    return text;
}
}

namespace LibrarySearch
{
QString ftsExpression(const QString &query, bool all)
{
    QStringList terms;
    for (const QString &word : words(query)) {
        terms.append(QLatin1Char('"') + word + QStringLiteral("\"*"));
    }
    return terms.join(all ? QStringLiteral(" AND ") : QStringLiteral(" OR "));
}

QVariantMap search(CoreDatabase &database, const Request &request)
{
    QElapsedTimer timer;
    timer.start();
    const QString query = request.query.simplified();
    const int limit = std::clamp(request.limit, 1, 200);
    QVariantMap result{{QStringLiteral("query"), query}, {QStringLiteral("files"), QVariantList{}}, {QStringLiteral("matches"), QVariantList{}}};
    const QStringList terms = words(query);
    if (request.libraryIds.isEmpty() || (terms.isEmpty() && query.isEmpty())) {
        result.insert(QStringLiteral("durationMs"), timer.elapsed());
        return result;
    }

    // Names and paths: every word (or the raw text, for "plan.md" or
    // "src/app") somewhere in the path.
    {
        QStringList needles = terms;
        if (query.contains(QLatin1Char('.')) || query.contains(QLatin1Char('/')) || needles.isEmpty()) {
            needles = {query};
        }
        QString sql = QStringLiteral(
            "SELECT library_files.library_id AS libraryId, library_files.id AS fileId, library_files.name AS name, "
            "library_files.relative_path AS relativePath, library_files.extension AS extension "
            "FROM library_files WHERE library_files.status = 'available' AND library_files.library_id IN (%1)")
            .arg(placeholders(request.libraryIds.size()));
        for (qsizetype index = 0; index < needles.size(); ++index) {
            sql += QStringLiteral(" AND library_files.relative_path LIKE ? ESCAPE '\\'");
        }
        // Names that start with the query first, then shorter paths.
        sql += QStringLiteral(" ORDER BY (lower(library_files.name) LIKE ? ESCAPE '\\') DESC, length(library_files.relative_path) ASC, "
                              "library_files.relative_path COLLATE NOCASE ASC LIMIT ?");
        SqliteStatement statement = database.prepare(sql);
        int position = 1;
        for (const QString &id : request.libraryIds) {
            statement.bind(position++, id);
        }
        for (const QString &needle : std::as_const(needles)) {
            statement.bind(position++, QLatin1Char('%') + likeEscaped(needle) + QLatin1Char('%'));
        }
        statement.bind(position++, likeEscaped(needles.first().toLower()) + QLatin1Char('%'));
        statement.bind(position, limit);
        QVariantList files;
        for (const QVariantMap &row : statement.all()) {
            files.append(row);
        }
        result.insert(QStringLiteral("files"), files);
    }

    // Words inside files.
    if (!terms.isEmpty()) {
        const auto passages = [&](const QString &expression) {
            SqliteStatement statement = database.prepare(QStringLiteral(
                "SELECT library_chunk_search.library_id AS libraryId, library_chunk_search.library_file_id AS fileId, "
                "library_files.name AS name, library_files.relative_path AS relativePath, "
                "library_chunks.start_line AS startLine, library_chunks.end_line AS endLine, "
                "snippet(library_chunk_search, 5, char(2), char(3), ' … ', 14) AS excerpt, "
                "bm25(library_chunk_search, 0.0, 0.0, 0.0, 0.5, 0.8, 1.0) AS rank "
                "FROM library_chunk_search "
                "INNER JOIN library_chunks ON library_chunks.id = library_chunk_search.chunk_id "
                "INNER JOIN library_files ON library_files.id = library_chunk_search.library_file_id "
                "INNER JOIN library_documents ON library_documents.library_file_id = library_files.id "
                "WHERE library_chunk_search MATCH ? AND library_chunk_search.library_id IN (%1) "
                "AND library_documents.status = 'indexed' AND library_files.status = 'available' "
                "ORDER BY rank ASC, library_files.relative_path COLLATE NOCASE ASC, library_chunks.ordinal ASC LIMIT ?")
                .arg(placeholders(request.libraryIds.size())));
            statement.bind(1, expression);
            int position = 2;
            for (const QString &id : request.libraryIds) {
                statement.bind(position++, id);
            }
            statement.bind(position, limit * 6);
            return statement.all();
        };
        QList<QVariantMap> rows = passages(ftsExpression(query, true));
        bool broadened = false;
        if (rows.isEmpty() && terms.size() > 1) {
            rows = passages(ftsExpression(query, false));
            broadened = !rows.isEmpty();
        }
        QVariantList matches;
        QHash<QString, int> indexOfFile;
        for (const QVariantMap &row : std::as_const(rows)) {
            const QString fileId = row.value(QStringLiteral("fileId")).toString();
            if (indexOfFile.contains(fileId)) {
                QVariantMap entry = matches[indexOfFile.value(fileId)].toMap();
                entry.insert(QStringLiteral("more"), entry.value(QStringLiteral("more")).toInt() + 1);
                matches[indexOfFile.value(fileId)] = entry;
                continue;
            }
            if (matches.size() >= limit) {
                continue;
            }
            QVariantMap entry = row;
            entry.remove(QStringLiteral("rank"));
            entry.insert(QStringLiteral("excerpt"), row.value(QStringLiteral("excerpt")).toString().simplified());
            entry.insert(QStringLiteral("more"), 0);
            indexOfFile.insert(fileId, static_cast<int>(matches.size()));
            matches.append(entry);
        }
        result.insert(QStringLiteral("matches"), matches);
        result.insert(QStringLiteral("broadened"), broadened);
    }
    result.insert(QStringLiteral("durationMs"), timer.elapsed());
    return result;
}
}
