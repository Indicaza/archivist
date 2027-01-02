#pragma once

#include "Core/Database/core_database.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Native port of the database half of backend/src/api/libraries:
// models/LibraryFile.ts (catalog and scans) and models/LibraryTextIndex.ts.
// Files are {id, libraryId, relativePath, name, extension, sizeBytes,
// modifiedAt, status, lastSeenAt, createdAt, updatedAt}.
namespace LibraryFileRepository
{
struct ScannedFile
{
    QString relativePath;
    QString name;
    QString extension;
    qint64 sizeBytes = 0;
    QString modifiedAt;
    QString status; // "available" or "unreadable"
};

struct TextChunk
{
    QString id;
    QString libraryFileId;
    QString libraryId;
    int ordinal = 0;
    int startLine = 0;
    int endLine = 0;
    QString content;
    int estimatedTokens = 0;
    QString contentHash;
};

// {files, latestScan}
[[nodiscard]] QVariantMap catalog(CoreDatabase &database, const QString &libraryId);
[[nodiscard]] QVariantList files(CoreDatabase &database, const QString &libraryId);
[[nodiscard]] QVariant latestScan(CoreDatabase &database, const QString &libraryId);
[[nodiscard]] std::optional<QVariantMap> fileById(CoreDatabase &database, const QString &libraryId, const QString &fileId);
[[nodiscard]] std::optional<QVariantMap> fileByRelativePath(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &relativePath
);
// A preview request's path, compared the way LibraryStore always has:
// QDir::cleanPath, then '/' separators (so "\\" is a separator only where it
// is native, on Windows), case and Unicode form kept exactly. Empty when the
// path cannot name a file inside a Library: "", ".", "..", "../x" or absolute.
[[nodiscard]] QString requestedPath(const QString &relativePath);
// The cataloged file whose cleaned path equals requestedPath(...) (M1 9c).
// Uses the (library_id, relative_path) index. Only on a miss does it look
// further, at rows stored with a path that cleaning would change (none are
// written today), so a missing file costs one indexed probe and one
// filtered pass in SQLite instead of loading the whole catalog.
[[nodiscard]] std::optional<QVariantMap> fileForRequestedPath(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &cleanedPath
);
QVariantMap updateFileLocation(
    CoreDatabase &database,
    const QString &libraryId,
    const QString &fileId,
    const QString &relativePath,
    const QString &name,
    const QString &extension
);

// Closes scans left "running" by an earlier session (all of them when
// olderThanMinutes < 0, at start-up); returns how many.
int closeInterruptedScans(CoreDatabase &database, int olderThanMinutes = -1);
QVariantMap createScan(CoreDatabase &database, const QString &libraryId);
// Upserts files[from, from + count) and stamps them with the scan, so a
// large scan can be recorded in several short transactions; count < 0 means
// to the end.
void recordScannedFiles(CoreDatabase &database, const QString &scanId, const QString &libraryId, const QList<ScannedFile> &files, qsizetype from = 0, qsizetype count = -1);
// What the catalog holds for each relative path, to tell which scanned
// files changed (a read: no write lock).
struct CatalogedFile
{
    QString id;
    QString name;
    QString extension;
    qint64 sizeBytes = 0;
    QString modifiedAt;
    QString status;
};
QHash<QString, CatalogedFile> catalogedFiles(CoreDatabase &database, const QString &libraryId);
void markFilesMissing(CoreDatabase &database, const QString &libraryId, const QStringList &fileIds);
// Closes the scan. Unless filesRecorded, records `files` first and marks
// every file this scan didn't stamp as missing; with filesRecorded the
// caller recorded the changes and marked missing files itself.
QVariantMap completeScan(
    CoreDatabase &database,
    const QString &scanId,
    const QString &libraryId,
    const QList<ScannedFile> &files,
    int discoveredFileCount,
    int ignoredEntryCount,
    int errorCount,
    bool filesRecorded = false,
    int catalogedFileCount = -1
);
QVariantMap failScan(CoreDatabase &database, const QString &scanId, const QString &libraryId, const QString &errorMessage);

// Text index documents: {libraryFileId, libraryId, status, contentHash,
// sourceModifiedAt, sourceSizeBytes, chunkCount, errorMessage, extractedAt, updatedAt}.
[[nodiscard]] std::optional<QVariantMap> textDocument(CoreDatabase &database, const QString &libraryFileId);
void touchTextDocument(CoreDatabase &database, const QString &libraryFileId, const QString &sourceModifiedAt, qint64 sourceSizeBytes);
void replaceTextDocument(
    CoreDatabase &database,
    const QString &libraryFileId,
    const QString &libraryId,
    const QString &status,
    const QString &contentHash,
    const QString &sourceModifiedAt,
    qint64 sourceSizeBytes,
    const QList<TextChunk> &chunks
);
void markTextDocument(
    CoreDatabase &database,
    const QString &libraryFileId,
    const QString &libraryId,
    const QString &status,
    const QString &sourceModifiedAt,
    qint64 sourceSizeBytes,
    const QString &errorMessage
);
}
