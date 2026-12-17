#pragma once

#include <QString>
#include <QStringList>

// Where the app finds the web folders it serves (the IDE bundle, the
// Observatory page). One search order for every platform:
//
//   1. an environment override (ARCHIVIST_IDE_DIST, ARCHIVIST_OBSERVATORY_PAGE)
//   2. <app>/../Resources/<name>        the macOS bundle
//   3. <app>/resources/<name>           a staged build or a Windows install
//   4. <app>/../share/archivist/<name>  a Linux install (bin/ and share/)
//   5. the repository (dev builds only, ARCHIVIST_USE_REPOSITORY_PATHS)
//
// The first folder that holds the marker file wins. An override is used
// even when it lacks the marker, so a wrong override is reported rather
// than silently replaced.
namespace AppAssets
{
struct Location
{
    QString path;        // empty when nothing was found
    QString source;      // "environment", "bundle", "staged", "installed" or "repository"
    QStringList searched; // every folder looked at, in order
};

// `applicationDir` defaults to QCoreApplication::applicationDirPath();
// `repositoryRoot` defaults to the compiled-in repository root, if any.
[[nodiscard]] Location locate(
    const QString &name,
    const QString &marker,
    const QString &environmentVariable,
    const QString &repositoryRelativePath,
    const QString &applicationDir = {},
    const QString &repositoryRoot = {}
);

// The compiled-in repository root, or empty in builds without repository paths.
[[nodiscard]] QString repositoryRoot();

// "Looked in: a, b, c" for messages.
[[nodiscard]] QString describeSearch(const Location &location);
} // namespace AppAssets
