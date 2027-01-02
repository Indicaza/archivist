#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>

// Native port of backend/src/api/libraries/services/LibraryEditInspection.ts.
// Each check throws CoreError with the Node message when the target is unsafe.
namespace LibraryEditInspection
{
struct CreateTarget
{
    QString relativePath;
    QString parentRelativePath;
    QString name;
    QString expectedState; // "absent"
};

struct TextFile
{
    QString relativePath;
    QString content;
    QString sha256;
    qint64 sizeBytes = 0;
    QString modifiedAt;
};

struct EmptyDirectory
{
    QString relativePath;
    QString name;
    QString expectedState; // "empty-directory"
};

// "AI edit paths must be safe Library-relative paths." when unsafe.
[[nodiscard]] QString normalizeRelativePath(const QString &value, const QString &message);
// path.posix.isAbsolute || path.win32.isAbsolute
[[nodiscard]] bool isAbsoluteLike(const QString &value);
[[nodiscard]] bool isInsideRoot(const QString &rootPath, const QString &candidatePath);
[[nodiscard]] QString canonicalLibraryRoot(CoreDatabase &database, const QString &libraryId);

// `renamedFrom`, for a rename: a target that only differs from it in letter
// case and is the very same file (a case-insensitive volume) is allowed.
// `plannedDirectories`: Library-relative folders that earlier steps of the
// same proposal create, so a target may go into one that doesn't exist yet.
[[nodiscard]] CreateTarget createTarget(CoreDatabase &database, const QString &libraryId, const QString &relativePath, const QString &renamedFrom = {}, const QStringList &plannedDirectories = {});
[[nodiscard]] CreateTarget directoryCreateTarget(CoreDatabase &database, const QString &libraryId, const QString &relativePath, const QStringList &plannedDirectories = {});
// `leaving`: Library-relative paths that steps undone before this one take
// away (what the transaction put in the folder); only they may be inside.
[[nodiscard]] EmptyDirectory emptyDirectory(CoreDatabase &database, const QString &libraryId, const QString &relativePath, const QStringList &leaving = {});
[[nodiscard]] TextFile textFile(CoreDatabase &database, const QString &libraryId, const QString &relativePath);
}
