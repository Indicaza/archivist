#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>

// Native port of the filesystem half of backend/src/api/libraries: the file
// reader, directory catalog, scanner, text indexer and Git status.
//
// These touch the disk, so callers run them through CoreRuntime::run() (a
// background thread). Database changes happen in short transactions inside.
namespace LibraryFiles
{
// {file, content, encoding: "utf-8", lineCount, readAt}
[[nodiscard]] QVariantMap readText(CoreDatabase &database, const QString &libraryId, const QString &fileId);

// Relative folder paths under the Library root, sorted case-insensitively.
[[nodiscard]] QStringList directories(CoreDatabase &database, const QString &libraryId);

// {files, latestScan, directories}
[[nodiscard]] QVariantMap catalogWithDirectories(CoreDatabase &database, const QString &libraryId);

struct ScanOptions
{
    // Index the text of new and changed files before returning. Off, the
    // scan only updates the catalog (a directory walk), so the files can be
    // shown at once; keyword indexing then runs in the background
    // (indexPending, driven by Preparation).
    bool index = true;
};

// Scans the Library folder, updates the catalog and (by default) the text
// index. Returns {files, latestScan, scan, issues, index}; `index` is empty
// when options.index is false.
QVariantMap scan(CoreDatabase &database, const QString &libraryId, ScanOptions options = {});

// Re-indexes the supported text files in the current catalog.
QVariantMap indexCatalog(CoreDatabase &database, const QString &libraryId, const QVariantList &files);

// Keyword indexing progress: {textFiles, indexedFiles, pendingFiles,
// failedFiles}. A file is pending when it is a supported text file whose
// index document is missing or was made from another version of the file
// (modified time or size), or whose availability changed. A file that
// failed to index is not pending again until it changes.
[[nodiscard]] QVariantMap keywordProgress(CoreDatabase &database, const QString &libraryId);
// Whether any supported text file is pending (one indexed row, no count).
[[nodiscard]] bool hasPendingKeyword(CoreDatabase &database, const QString &libraryId);
// Indexes up to `maxFiles` pending files (indexCatalog's summary plus
// `remaining`). Cheap when nothing is pending.
QVariantMap indexPending(CoreDatabase &database, const QString &libraryId, int maxFiles);

// {repository, repositoryRoot, branch, detached, upstream, ahead, behind,
//  dirty, entries, counts}
[[nodiscard]] QVariantMap gitStatus(CoreDatabase &database, const QString &libraryId);
}
