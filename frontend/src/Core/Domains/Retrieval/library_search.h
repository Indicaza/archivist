#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>

// What a person types into Library Search: file names and paths, and the
// words inside files, across the Libraries they are looking at. Keyword
// only (SQLite), so it works with no provider, key or network. The AI's
// own search (LibraryRetrieval, hybrid_retrieval) ranks for a model; this
// one is for finding and opening things.
namespace LibrarySearch
{
struct Request
{
    QString query;
    QStringList libraryIds;
    int limit = 40; // per group
};

// {query, files: [{libraryId, fileId, name, relativePath, extension}],
//  matches: [{libraryId, fileId, name, relativePath, startLine, endLine,
//  excerpt, more}], durationMs}. Names and paths match every word of the
// query as a substring, case-insensitively. Words inside files match as
// prefixes ("quil" finds "Quill"); every word must appear in a passage,
// and only when none does is any word enough (`broadened`: true). One
// match per file: its best passage, with `more` other passages. Excerpts
// mark matched words with U+0002 and U+0003 (brackets are common in code).
// Only available files of indexed documents.
[[nodiscard]] QVariantMap search(CoreDatabase &database, const Request &request);

// The FTS5 expression for the words of `query`: each quoted, as a prefix,
// joined by AND (all) or OR (any). Empty when the query has no words.
[[nodiscard]] QString ftsExpression(const QString &query, bool all);
}
