#include "Core/Support/app_profile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QtEnvironmentVariables>

namespace
{
struct LocalSelection
{
    QString id;
    QString directory;
};

// Set once at startup, before other threads start (and by tests).
LocalSelection &localSelection()
{
    static LocalSelection selection;
    return selection;
}
} // namespace

namespace AppProfile
{
QString directory()
{
    const QString configured = qEnvironmentVariable("ARCHIVIST_PROFILE_DIR").trimmed();
    return configured.isEmpty() ? QString() : QDir::cleanPath(QDir(configured).absolutePath());
}

bool active()
{
    return !directory().isEmpty();
}

QString dataLocation()
{
    if (!localProfileDirectory().isEmpty()) {
        return localProfileDirectory();
    }
    return active() ? directory() : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

QString cacheLocation()
{
    if (!localProfileDirectory().isEmpty()) {
        return QDir(localProfileDirectory()).filePath(QStringLiteral("cache"));
    }
    return active() ? QDir(directory()).filePath(QStringLiteral("cache"))
                    : QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
}

QString profilesRoot()
{
    return active() ? directory() : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

void selectLocalProfile(const QString &id, const QString &directory)
{
    LocalSelection &selection = localSelection();
    if (id.isEmpty() || id == QLatin1String("default") || directory.isEmpty()) {
        selection = {};
        return;
    }
    selection.id = id;
    selection.directory = QDir::cleanPath(QDir(directory).absolutePath());
}

QString localProfileId()
{
    const QString &id = localSelection().id;
    return id.isEmpty() ? QStringLiteral("default") : id;
}

QString localProfileDirectory()
{
    return localSelection().directory;
}

QString secretAccount(const QString &account)
{
    const QString &id = localSelection().id;
    return id.isEmpty() ? account : QStringLiteral("profile/%1/%2").arg(id, account);
}

QString runtimeLocation()
{
    const QString explicitDirectory = qEnvironmentVariable("ARCHIVIST_RUNTIME_DIR").trimmed();
    if (!explicitDirectory.isEmpty()) {
        return QDir::cleanPath(QDir(explicitDirectory).absolutePath());
    }
    if (active()) {
        return QDir(directory()).filePath(QStringLiteral("runtime"));
    }
#ifdef ARCHIVIST_REPOSITORY_ROOT
    return QDir(QStringLiteral(ARCHIVIST_REPOSITORY_ROOT)).filePath(QStringLiteral("runtime"));
#else
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("runtime"));
#endif
}

bool isolateSettings()
{
    const QString local = localProfileDirectory();
    if (!active() && local.isEmpty()) {
        return true;
    }
    const QString settingsDir = QDir(local.isEmpty() ? directory() : local).filePath(QStringLiteral("settings"));
    if (!QDir().mkpath(settingsDir)) {
        return false;
    }
    if (!active()) {
        // A real local profile: its settings are its own, the shared QML and
        // pipeline caches hold no personal data.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir);
        return true;
    }
    // Compiled QML would otherwise land in the person's own cache folder.
    // Read when the first QML engine is made, so this runs before that.
    if (qEnvironmentVariableIsEmpty("QML_DISK_CACHE_PATH")) {
        const QString qmlCache = QDir(cacheLocation()).filePath(QStringLiteral("qml"));
        if (!QDir().mkpath(qmlCache)) {
            return false;
        }
        qputenv("QML_DISK_CACHE_PATH", QFile::encodeName(qmlCache));
    }
    // So would Qt Quick's graphics pipeline cache (qtpipelinecache-* under
    // CacheLocation, written with a real GPU or GL context). An explicit
    // cache file replaces the automatic one.
    if (qEnvironmentVariableIsEmpty("QSG_RHI_PIPELINE_CACHE_SAVE") && qEnvironmentVariableIsEmpty("QSG_RHI_PIPELINE_CACHE_LOAD")) {
        const QString pipelineCache = QDir(cacheLocation()).filePath(QStringLiteral("qt-pipeline-cache.bin"));
        qputenv("QSG_RHI_PIPELINE_CACHE_SAVE", QFile::encodeName(pipelineCache));
        qputenv("QSG_RHI_PIPELINE_CACHE_LOAD", QFile::encodeName(pipelineCache));
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDir);
    return true;
}

// Canonical form of a path that may not exist yet: its nearest existing
// ancestor resolved (macOS /var is /private/var), the rest appended.
static QString resolved(const QString &path)
{
    QString existing = QDir::cleanPath(QDir(path).absolutePath());
    QString rest;
    while (!QFileInfo::exists(existing)) {
        const QFileInfo info(existing);
        const QString parent = info.absolutePath();
        if (parent == existing) {
            break;
        }
        rest = QLatin1Char('/') + info.fileName() + rest;
        existing = parent;
    }
    const QString canonical = QFileInfo(existing).canonicalFilePath();
    return QDir::cleanPath((canonical.isEmpty() ? existing : canonical) + rest);
}

bool contains(const QString &path)
{
    if (!active() || path.isEmpty()) {
        return false;
    }
    const QString root = resolved(directory());
    const QString target = resolved(path);
    return target == root || target.startsWith(root + QLatin1Char('/'));
}
} // namespace AppProfile
