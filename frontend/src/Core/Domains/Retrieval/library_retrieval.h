#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantMap>

// Native port of backend/src/core/cognition/retrieval/tools/LibraryFileFtsTool.ts:
// FTS5 search over indexed Library chunks with subject-aware reranking.
namespace LibraryRetrieval
{
inline const QString toolId = QStringLiteral("library-file-fts");

// {tool, query, candidates, searchedAt, durationMs, warnings}. `limit` <= 0
// uses the default of 12.
[[nodiscard]] QVariantMap search(CoreDatabase &database, const QString &query, const QString &libraryId, int limit = 0);

struct SearchOptions
{
    // Documents kept for history only (isHistoricalDocument) are taken out
    // before ranking whenever a current document matches too, so an archived
    // copy can't crowd out the one in use. They are returned under
    // "setAside" (each candidate with "setAsideReason": "historical").
    bool setAsideHistorical = false;
};
[[nodiscard]] QVariantMap search(CoreDatabase &database, const QString &query, const QString &libraryId, int limit, const SearchOptions &options);

// Whether a Library document is kept for history only: it sits in an
// archive-like folder (archive, old, deprecated, obsolete, superseded,
// outdated) or says near its top that it is outdated, superseded,
// deprecated or replaced. Deterministic; reads at most the file's first
// chunk.
[[nodiscard]] bool isHistoricalDocument(CoreDatabase &database, const QString &fileId, const QString &relativePath);

// Rebuilds the full-text index from the indexed chunks. The index is derived
// data, so this loses nothing; search() runs it once by itself when SQLite
// reports the index as damaged.
void repairSearchIndex(CoreDatabase &database);
}
