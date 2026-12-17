#include "Core/Support/app_assets.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QtEnvironmentVariables>

namespace AppAssets
{
QString repositoryRoot()
{
#ifdef ARCHIVIST_REPOSITORY_ROOT
    return QStringLiteral(ARCHIVIST_REPOSITORY_ROOT);
#else
    return {};
#endif
}

Location locate(
    const QString &name,
    const QString &marker,
    const QString &environmentVariable,
    const QString &repositoryRelativePath,
    const QString &applicationDir,
    const QString &repository
)
{
    Location location;
    const QString configured = environmentVariable.isEmpty() ? QString() : qEnvironmentVariable(environmentVariable.toUtf8().constData()).trimmed();

    if (!configured.isEmpty()) {
        location.path = QDir::cleanPath(QDir::current().absoluteFilePath(configured));
        location.source = QStringLiteral("environment");
        location.searched.append(location.path);
        return location;
    }

    const QDir app(applicationDir.isEmpty() ? QCoreApplication::applicationDirPath() : applicationDir);
    QList<QPair<QString, QString>> candidates{
        {QStringLiteral("bundle"), app.filePath(QStringLiteral("../Resources/") + name)},
        {QStringLiteral("staged"), app.filePath(QStringLiteral("resources/") + name)},
        {QStringLiteral("installed"), app.filePath(QStringLiteral("../share/archivist/") + name)},
    };
    const QString root = repository.isEmpty() ? repositoryRoot() : repository;

    if (!root.isEmpty() && !repositoryRelativePath.isEmpty()) {
        candidates.append({QStringLiteral("repository"), QDir(root).filePath(repositoryRelativePath)});
    }

    for (const auto &[source, path] : candidates) {
        const QString clean = QDir::cleanPath(path);
        location.searched.append(clean);

        if (QFileInfo(QDir(clean).filePath(marker)).isFile()) {
            location.path = clean;
            location.source = source;
            return location;
        }
    }

    return location;
}

QString describeSearch(const Location &location)
{
    return QStringLiteral("Looked in: ") + location.searched.join(QStringLiteral(", "));
}
} // namespace AppAssets
