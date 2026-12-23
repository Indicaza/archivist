#include "Core/Support/database_location.h"

#include "Core/Support/app_profile.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QtEnvironmentVariables>

namespace
{
const QString databaseFileName = QStringLiteral("archivist.db");

QString repositoryDatabase(const QString &root)
{
    return root.isEmpty() ? QString() : QDir(root).filePath(QStringLiteral("backend/data/archivist.db"));
}

QString appDataDatabase(const QString &directory)
{
    return directory.isEmpty() ? QString() : QDir(directory).filePath(databaseFileName);
}

bool sameFile(const QString &a, const QString &b)
{
    const QString left = QFileInfo(a).canonicalFilePath();
    const QString right = QFileInfo(b).canonicalFilePath();
    if (!left.isEmpty() && !right.isEmpty()) {
        return left == right;
    }
    return QDir::cleanPath(QFileInfo(a).absoluteFilePath()) == QDir::cleanPath(QFileInfo(b).absoluteFilePath());
}

bool insideDirectory(const QString &path, const QString &directory)
{
    const QString root = QDir::cleanPath(QDir(directory).absolutePath());
    const QString target = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    return target == root || target.startsWith(root + QLatin1Char('/'));
}
} // namespace

QVariantMap DatabaseLocation::toMap() const
{
    return {
        {QStringLiteral("path"), path},
        {QStringLiteral("source"), source},
        {QStringLiteral("envFile"), envFile},
        {QStringLiteral("envFileExists"), QFileInfo::exists(envFile)},
        {QStringLiteral("unused"), unused},
        {QStringLiteral("notice"), notice},
    };
}

namespace DatabaseLocations
{
DatabaseLocationInputs current()
{
    DatabaseLocationInputs inputs;
    inputs.explicitPath = qEnvironmentVariable("ARCHIVIST_DB_PATH").trimmed();
    inputs.localProfileDirectory = AppProfile::localProfileDirectory();
    inputs.profileDirectory = AppProfile::directory();
#ifdef ARCHIVIST_REPOSITORY_ROOT
    inputs.repositoryRoot = QStringLiteral(ARCHIVIST_REPOSITORY_ROOT);
#endif
    inputs.appDataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return inputs;
}

QString envFileFor(const QString &databasePath)
{
    // backend/data/archivist.db -> backend/.env
    return QDir::cleanPath(QFileInfo(databasePath).dir().absoluteFilePath(QStringLiteral("../.env")));
}

DatabaseLocation resolve(const DatabaseLocationInputs &inputs)
{
    DatabaseLocation location;
    const QString repository = repositoryDatabase(inputs.repositoryRoot);
    const QString appData = appDataDatabase(inputs.appDataDirectory);

    if (!inputs.explicitPath.isEmpty()) {
        location.path = inputs.explicitPath;
        location.source = QStringLiteral("environment");
    } else if (!inputs.localProfileDirectory.isEmpty()) {
        location.path = QDir(inputs.localProfileDirectory).filePath(databaseFileName);
        location.source = QStringLiteral("local-profile");
    } else if (!inputs.profileDirectory.isEmpty()) {
        location.path = QDir(inputs.profileDirectory).filePath(databaseFileName);
        location.source = QStringLiteral("profile");
    } else if (!repository.isEmpty() && QFileInfo::exists(repository)) {
        location.path = repository;
        location.source = QStringLiteral("repository");
    } else {
        location.path = appData;
        location.source = QStringLiteral("app-data");
    }
    location.envFile = envFileFor(location.path);

    // A test or local profile only ever looks inside itself, so other
    // databases are not "unused" from its point of view.
    if (location.source != QLatin1String("profile") && location.source != QLatin1String("local-profile")) {
        for (const QString &candidate : {repository, appData}) {
            if (!candidate.isEmpty() && QFileInfo::exists(candidate) && !sameFile(candidate, location.path)
                && !location.unused.contains(candidate)) {
                location.unused.append(candidate);
            }
        }
    }

    if (location.source == QLatin1String("environment") && !inputs.profileDirectory.isEmpty()
        && !insideDirectory(location.path, inputs.profileDirectory)) {
        location.notice = QStringLiteral("ARCHIVIST_DB_PATH points outside the test profile %1, so this run is not isolated.")
                              .arg(QDir::toNativeSeparators(inputs.profileDirectory));
    } else if (location.source == QLatin1String("repository") && !location.unused.isEmpty()) {
        location.notice = QStringLiteral("Using the development database in this checkout. Another Archivist database at %1 is not used.")
                              .arg(QDir::toNativeSeparators(location.unused.join(QStringLiteral(", "))));
    } else if (location.source == QLatin1String("environment") && !location.unused.isEmpty()) {
        location.notice = QStringLiteral("Using ARCHIVIST_DB_PATH. The usual database at %1 is not used.")
                              .arg(QDir::toNativeSeparators(location.unused.join(QStringLiteral(", "))));
    }
    return location;
}
} // namespace DatabaseLocations
