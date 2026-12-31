#include "turn_files.h"

#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>

namespace TurnFiles
{
namespace
{
QString localPath(const QString &value)
{
    const QUrl url(value);

    if (url.isLocalFile()) {
        return url.host().isEmpty() ? url.toLocalFile() : QString();
    }

    // A plain absolute path; anything with another scheme is refused.
    return url.scheme().size() > 1 || !QDir::isAbsolutePath(value) ? QString() : value;
}

QString kibibytes(qint64 bytes)
{
    return bytes >= 1024 * 1024 ? QStringLiteral("%1 MiB").arg(bytes / (1024 * 1024))
                                : QStringLiteral("%1 KiB").arg(bytes / 1024);
}
} // namespace

QString check(const QString &value, File *file)
{
    const QString path = localPath(value);
    const QFileInfo info(path);
    const QString name = info.fileName().isEmpty() ? value : info.fileName();

    if (path.isEmpty()) {
        return QStringLiteral("%1 isn't a file on this computer.").arg(name);
    }
    if (info.isSymLink()) {
        return QStringLiteral("%1 is a link. Attach the file it points to.").arg(name);
    }
    if (info.isDir()) {
        return QStringLiteral("%1 is a folder. Choose files from it instead.").arg(name);
    }
    if (!info.exists() || !info.isFile()) {
        return QStringLiteral("%1 no longer exists.").arg(name);
    }
    if (info.size() > maximumFileBytes) {
        return QStringLiteral("%1 is %2; one file can be at most %3.").arg(name, kibibytes(info.size()), kibibytes(maximumFileBytes));
    }

    QFile handle(info.canonicalFilePath());
    if (!handle.open(QIODevice::ReadOnly)) {
        return QStringLiteral("%1 can't be read: %2").arg(name, handle.errorString());
    }
    if (handle.read(4096).contains('\0')) {
        return QStringLiteral("%1 isn't a text file. Attach text, Markdown, code or CSV.").arg(name);
    }

    if (file) {
        file->name = name;
        file->path = info.canonicalFilePath();
        file->bytes = info.size();
    }
    return {};
}

QList<File> read(const QStringList &files)
{
    if (files.size() > maximumFiles) {
        throw CoreError(QStringLiteral("Attach at most %1 files to one message.").arg(maximumFiles));
    }

    QList<File> result;
    QSet<QString> seen;
    qint64 total = 0;

    for (const QString &value : files) {
        const QString path = localPath(value);
        const QFileInfo info(path);
        const QString name = info.fileName().isEmpty() ? value : info.fileName();

        if (path.isEmpty()) {
            throw CoreError(QStringLiteral("%1 isn't a file on this computer.").arg(name));
        }
        if (info.isSymLink()) {
            throw CoreError(QStringLiteral("%1 is a link. Attach the file it points to.").arg(name));
        }
        if (info.isDir()) {
            throw CoreError(QStringLiteral("%1 is a folder. Choose files from it instead.").arg(name));
        }
        if (!info.exists() || !info.isFile()) {
            throw CoreError(QStringLiteral("%1 no longer exists.").arg(name));
        }

        const QString canonical = info.canonicalFilePath();
        if (seen.contains(canonical)) {
            continue;
        }
        seen.insert(canonical);

        if (info.size() > maximumFileBytes) {
            throw CoreError(QStringLiteral("%1 is %2; one file can be at most %3.").arg(name, kibibytes(info.size()), kibibytes(maximumFileBytes)));
        }
        total += info.size();
        if (total > maximumTotalBytes) {
            throw CoreError(QStringLiteral("These files add up to more than %1. Attach fewer.").arg(kibibytes(maximumTotalBytes)));
        }

        QFile file(canonical);
        if (!file.open(QIODevice::ReadOnly)) {
            throw CoreError(QStringLiteral("%1 can't be read: %2").arg(name, file.errorString()));
        }
        QByteArray bytes = file.read(maximumFileBytes + 1);
        if (file.error() != QFileDevice::NoError || bytes.size() > maximumFileBytes) {
            throw CoreError(QStringLiteral("%1 can't be read: %2").arg(name, file.errorString()));
        }
        if (bytes.startsWith("\xEF\xBB\xBF")) {
            bytes.remove(0, 3);
        }
        if (bytes.contains('\0') || !QUtf8StringView(bytes).isValidUtf8()) {
            throw CoreError(QStringLiteral("%1 isn't a text file. Attach text, Markdown, code or CSV.").arg(name));
        }

        result.append({name, canonical, info.size(), QString::fromUtf8(bytes)});
    }

    return result;
}

int budgetTokens(int totalTokens, int responseReserve, int attachmentTokens)
{
    return std::max(attachmentTokens, std::max(0, totalTokens - responseReserve) / 2);
}

QList<Context::ContextItem> items(const QList<File> &files, const QString &chatId, const QString &messageId, int perFileTokens)
{
    QList<Context::ContextItem> result;
    const qsizetype maximumCharacters = static_cast<qsizetype>(std::max(0, perFileTokens)) * 4;

    for (qsizetype index = 0; index < files.size(); ++index) {
        const File &file = files.at(index);
        Context::ContextItem item;
        item.kind = Context::Kind::Attachment;
        item.trust = Context::Trust::Untrusted;
        item.ref.sourceType = QStringLiteral("turn-file");
        item.ref.sourceId = QStringLiteral("%1:%2").arg(messageId).arg(index);
        item.ref.relativePath = file.name;
        item.ref.chatId = chatId;
        item.ref.producer = QStringLiteral("turn-file");
        item.id = QStringLiteral("turn-file:") + item.ref.sourceId;
        item.dedupeKey = item.id;
        item.order = static_cast<int>(index);

        if (file.text.trimmed().isEmpty()) {
            item.content = QStringLiteral("(empty file)");
        } else if (file.text.size() > maximumCharacters) {
            item.content = file.text.left(maximumCharacters);
            item.truncatedNote = QStringLiteral("Only the first part of this file was sent (about %1 tokens).").arg(perFileTokens);
        } else {
            item.content = file.text;
        }

        result.append(item);
    }

    return result;
}

QVariantList metadata(const QList<File> &files)
{
    QVariantList result;

    for (const File &file : files) {
        result.append(QVariantMap{
            {QStringLiteral("name"), file.name},
            {QStringLiteral("path"), file.path},
            {QStringLiteral("bytes"), file.bytes},
        });
    }

    return result;
}
} // namespace TurnFiles
