#include "harness_profile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>

namespace HarnessProfile
{
bool isDisposable(const QString &directory)
{
    return QFileInfo(QDir(directory).filePath(markerFile)).isFile();
}

std::optional<QString> prepare(const QString &requested, QString *error)
{
    const auto fail = [&](const QString &message) -> std::optional<QString> {
        if (error) {
            *error = message;
        }
        return std::nullopt;
    };
    if (requested.trimmed().isEmpty()) {
        return fail(QStringLiteral("Name a profile folder, or let the tool make a temporary one."));
    }
    const QString path = QDir::cleanPath(QDir(requested).absolutePath());
    const QFileInfo info(path);

    if (info.exists() && !info.isDir()) {
        return fail(QStringLiteral("%1 isn't a folder.").arg(QDir::toNativeSeparators(path)));
    }
    if (info.exists() && isDisposable(path)) {
        return path;
    }
    if (info.exists()) {
        const QDir folder(path);
        if (folder.exists(QStringLiteral("archivist.db"))) {
            return fail(QStringLiteral("%1 holds an Archivist database and no %2 marker: it looks like a real profile, so a "
                                       "harness won't run in it. Use an empty folder or a temporary one.")
                            .arg(QDir::toNativeSeparators(path), markerFile));
        }
        if (!folder.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).isEmpty()) {
            return fail(QStringLiteral("%1 isn't empty and wasn't made for harness runs (no %2 marker).")
                            .arg(QDir::toNativeSeparators(path), markerFile));
        }
    }
    if (!QDir().mkpath(path)) {
        return fail(QStringLiteral("Can't create %1.").arg(QDir::toNativeSeparators(path)));
    }
    QFile marker(QDir(path).filePath(markerFile));
    if (!marker.open(QIODevice::WriteOnly)) {
        return fail(QStringLiteral("Can't mark %1 as a harness profile.").arg(QDir::toNativeSeparators(path)));
    }
    marker.write("A disposable Archivist profile for harness experiments. Safe to delete.\n");
    return path;
}

QStringList scrubAmbientCredentials()
{
    QStringList removed;
    for (const char *name : {"OPENAI_API_KEY", "OPENAI_BASE_URL"}) {
        if (qEnvironmentVariableIsSet(name)) {
            removed.append(QString::fromLatin1(name));
            qunsetenv(name);
        }
    }
    return removed;
}
}
