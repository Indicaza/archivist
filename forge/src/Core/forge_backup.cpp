#include "forge_backup.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QThread>
#include <QSaveFile>

#include <sqlite3.h>

namespace Forge
{
namespace Sqlite
{
Error backup(const QString &source, const QString &destination, int busyTimeoutMs)
{
    sqlite3 *from = nullptr;
    sqlite3 *to = nullptr;
    auto closeAll = [&]() {
        if (from) {
            sqlite3_close(from);
        }
        if (to) {
            sqlite3_close(to);
        }
    };
    if (sqlite3_open_v2(QFile::encodeName(source).constData(), &from, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        const Error e{Errors::storage, QStringLiteral("Can't open %1: %2").arg(source, QString::fromUtf8(sqlite3_errmsg(from)))};
        closeAll();
        return e;
    }
    sqlite3_busy_timeout(from, busyTimeoutMs);
    QFile::remove(destination);
    QDir().mkpath(QFileInfo(destination).absolutePath());
    if (sqlite3_open_v2(QFile::encodeName(destination).constData(), &to, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        const Error e{Errors::storage, QStringLiteral("Can't create %1.").arg(destination)};
        closeAll();
        return e;
    }
    sqlite3_backup *job = sqlite3_backup_init(to, "main", from, "main");
    if (!job) {
        const Error e{Errors::storage, QStringLiteral("Can't back up %1: %2").arg(source, QString::fromUtf8(sqlite3_errmsg(to)))};
        closeAll();
        return e;
    }
    int rc = SQLITE_OK;
    QElapsedTimer timer;
    timer.start();
    do {
        rc = sqlite3_backup_step(job, -1);
        if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
            if (timer.elapsed() > busyTimeoutMs) {
                break;
            }
            QThread::msleep(50);
        }
    } while (rc == SQLITE_OK || rc == SQLITE_BUSY || rc == SQLITE_LOCKED);
    sqlite3_backup_finish(job);
    const int finalCode = sqlite3_errcode(to);
    if (rc == SQLITE_DONE) {
        // The copy keeps the source's WAL flag. Make it a plain rollback-
        // journal file, so the backup is one self-contained file and opening
        // it read-only later leaves no -wal or -shm beside it. Archivist
        // turns WAL back on when it opens a restored database.
        sqlite3_exec(to, "PRAGMA journal_mode=DELETE", nullptr, nullptr, nullptr);
    }
    closeAll();
    if (rc != SQLITE_DONE) {
        QFile::remove(destination);
        return {Errors::storage, QStringLiteral("Backing up %1 stopped (SQLite %2); another program may be writing it.").arg(source).arg(rc == SQLITE_DONE ? finalCode : rc),
                QStringLiteral("Quit Archivist and retry.")};
    }
    return {};
}

static QString singleValue(const QString &path, const char *sql, bool *ok = nullptr)
{
    sqlite3 *db = nullptr;
    if (ok) {
        *ok = false;
    }
    if (sqlite3_open_v2(QFile::encodeName(path).constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return {};
    }
    QStringList rows;
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) == SQLITE_OK) {
        int rc;
        while ((rc = sqlite3_step(statement)) == SQLITE_ROW) {
            QStringList columns;
            for (int c = 0; c < sqlite3_column_count(statement); ++c) {
                columns.append(QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(statement, c))));
            }
            rows.append(columns.join(QLatin1Char(' ')));
        }
        if (ok) {
            *ok = rc == SQLITE_DONE;
        }
    }
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return rows.join(QLatin1Char('\n'));
}

int userVersion(const QString &path)
{
    bool ok = false;
    const QString value = singleValue(path, "PRAGMA user_version", &ok);
    bool numeric = false;
    const int version = value.toInt(&numeric);
    return ok && numeric ? version : -1;
}

QString check(const QString &path)
{
    bool ok = false;
    const QString integrity = singleValue(path, "PRAGMA integrity_check", &ok);
    if (!ok) {
        return QStringLiteral("can't open the database");
    }
    if (integrity != QLatin1String("ok")) {
        return integrity.left(400);
    }
    const QString foreign = singleValue(path, "PRAGMA foreign_key_check", &ok);
    return foreign.isEmpty() ? QString() : QStringLiteral("foreign key problems: ") + foreign.left(300);
}

bool isDatabase(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(16) == QByteArray("SQLite format 3\0", 16);
}
} // namespace Sqlite

bool excludedFromBackup(const QString &relative)
{
    static const QStringList folders = {QStringLiteral("cache/"), QStringLiteral("runtime/"), QStringLiteral("observatory/"),
                                        QStringLiteral("QtWebEngine/")};
    for (const QString &folder : folders) {
        if (relative.startsWith(folder) || relative.contains(QLatin1Char('/') + folder)) {
            return true;
        }
    }
    return relative.endsWith(QStringLiteral("-wal")) || relative.endsWith(QStringLiteral("-shm"))
        || relative.endsWith(QStringLiteral("-journal")) || relative == QLatin1String("forge-maintenance.json")
        || relative == QLatin1String("forge-owner.json") || relative.endsWith(QStringLiteral(".lock"));
}

QJsonObject BackupManifest::toJson() const
{
    return {{QStringLiteral("format"), QStringLiteral("forge-backup/1")}, {QStringLiteral("id"), id},
            {QStringLiteral("createdAt"), createdAt}, {QStringLiteral("reason"), reason},
            {QStringLiteral("profileDirectory"), profileDirectory}, {QStringLiteral("settingsFile"), settingsFile},
            {QStringLiteral("settingsKind"), settingsKind}, {QStringLiteral("files"), files}, {QStringLiteral("schema"), schema},
            {QStringLiteral("protected"), protectedFromCleanup}, {QStringLiteral("installation"), installation}};
}

Result<BackupManifest> BackupManifest::fromJson(const QJsonObject &o)
{
    if (o.value(QStringLiteral("format")).toString() != QLatin1String("forge-backup/1") || !validId(o.value(QStringLiteral("id")).toString())) {
        return Result<BackupManifest>::fail(Errors::integrity, QStringLiteral("Unknown or damaged backup manifest."));
    }
    BackupManifest m;
    m.id = o.value(QStringLiteral("id")).toString();
    m.createdAt = o.value(QStringLiteral("createdAt")).toString();
    m.reason = o.value(QStringLiteral("reason")).toString();
    m.profileDirectory = o.value(QStringLiteral("profileDirectory")).toString();
    m.settingsFile = o.value(QStringLiteral("settingsFile")).toString();
    m.settingsKind = o.value(QStringLiteral("settingsKind")).toString();
    m.files = o.value(QStringLiteral("files")).toArray();
    m.schema = o.value(QStringLiteral("schema")).toInt(-1);
    m.protectedFromCleanup = o.value(QStringLiteral("protected")).toBool(true);
    m.installation = o.value(QStringLiteral("installation")).toString();
    for (const QJsonValue &v : m.files) {
        const QString path = v.toObject().value(QStringLiteral("path")).toString();
        if (QDir::cleanPath(path).compare(QStringLiteral("forge-owner.json"), Qt::CaseInsensitive) == 0
            || path.isEmpty() || QDir::isAbsolutePath(path) || path.contains(QStringLiteral(".."))) {
            return Result<BackupManifest>::fail(Errors::integrity, QStringLiteral("The backup manifest names a file outside the profile."));
        }
    }
    return Result<BackupManifest>::ok(m);
}

int BackupManifest::highestProfileSchema() const
{
    int highest = -1;
    for (const auto &file : files) {
        const auto entry = file.toObject();
        const QString path = entry.value(QStringLiteral("path")).toString();
        if (QFileInfo(path).fileName() != QLatin1String("archivist.db")) continue;
        const int version = entry.value(QStringLiteral("userVersion")).toInt(-1);
        if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("database") || version < 0) return -1;
        highest = qMax(highest, version);
    }
    return highest;
}

qint64 BackupManifest::bytes() const
{
    qint64 total = 0;
    for (const QJsonValue &v : files) {
        total += v.toObject().value(QStringLiteral("bytes")).toInteger();
    }
    return total;
}

Backups::Backups(Home home) : m_home(std::move(home)) {}

QString Backups::folder(const QString &id) const
{
    return QDir(m_home.backupsDir()).filePath(id);
}

Result<BackupManifest> Backups::create(const ProfileLocation &profile, const QString &reason, const QString &installation)
{
    BackupManifest m;
    m.id = QStringLiteral("bk-%1-%2").arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss")), randomToken(4));
    m.createdAt = nowIso();
    m.reason = reason;
    m.profileDirectory = QDir::cleanPath(profile.dataDirectory);
    m.installation = installation;
    const QString root = folder(m.id);
    const QString data = root + QStringLiteral("/profile");
    if (!QDir().mkpath(data)) {
        return Result<BackupManifest>::fail(Errors::storage, QStringLiteral("Can't create the backup folder."));
    }
    QFile::setPermissions(root, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    const qint64 needed = QFileInfo(profile.dataDirectory).isDir() ? directorySize(profile.dataDirectory) : 0;
    if (freeBytes(root) < needed * 2 + 64 * 1024 * 1024) {
        removeManaged(m_home, m_home.backupsDir(), root);
        return Result<BackupManifest>::fail(Errors::storage, QStringLiteral("Not enough free space to back up the profile (%1 MB needed).").arg(needed * 2 / 1048576 + 64),
                                            QStringLiteral("Free some space (Storage lists what Forge can remove), then retry."));
    }

    auto fail = [&](const Error &e) {
        removeManaged(m_home, m_home.backupsDir(), root);
        return Result<BackupManifest>::fail(e);
    };

    if (QFileInfo(profile.dataDirectory).isDir()) {
        const QDir base(profile.dataDirectory);
        QDirIterator it(profile.dataDirectory, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo info = it.fileInfo();
            const QString relative = base.relativeFilePath(info.filePath());
            if (info.isSymLink() || excludedFromBackup(relative)) {
                continue;
            }
            const QString destination = QDir(data).filePath(relative);
            QJsonObject entry{{QStringLiteral("path"), relative}};
            if (Sqlite::isDatabase(info.filePath())) {
                const Error e = Sqlite::backup(info.filePath(), destination);
                if (e.isError()) {
                    return fail(e);
                }
                entry.insert(QStringLiteral("kind"), QStringLiteral("database"));
                const int version = Sqlite::userVersion(destination);
                entry.insert(QStringLiteral("userVersion"), version);
                if (relative == QLatin1String("archivist.db")) {
                    m.schema = version;
                }
            } else {
                QDir().mkpath(QFileInfo(destination).absolutePath());
                if (!QFile::copy(info.filePath(), destination)) {
                    return fail({Errors::storage, QStringLiteral("Can't copy %1 into the backup.").arg(relative)});
                }
                entry.insert(QStringLiteral("kind"), QStringLiteral("file"));
            }
            QFile::setPermissions(destination, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            const Result<QString> hash = hashFile(destination);
            if (!hash.ok()) {
                return fail(hash.error);
            }
            entry.insert(QStringLiteral("sha256"), *hash.value);
            entry.insert(QStringLiteral("bytes"), QFileInfo(destination).size());
            m.files.append(entry);
        }
    }

    // Settings kept outside the profile folder (the system profile's
    // QSettings): a file on macOS and Linux, the registry on Windows.
    m.settingsKind = QStringLiteral("none");
    if (!profile.settingsFile.isEmpty()) {
        if (profile.settingsFile.startsWith(QStringLiteral("\\HKEY")) || profile.settingsFile.startsWith(QStringLiteral("HKEY"))) {
#ifdef Q_OS_WIN
            QString key = profile.settingsFile;
            key.remove(0, key.startsWith(QLatin1Char('\\')) ? 1 : 0);
            key.replace(QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKCU"));
            QProcess reg;
            reg.start(QStringLiteral("reg"), {QStringLiteral("export"), key, QDir::toNativeSeparators(root + QStringLiteral("/settings.reg")), QStringLiteral("/y")});
            reg.waitForFinished(30000);
            if (reg.exitCode() == 0) {
                m.settingsKind = QStringLiteral("registry");
                m.settingsFile = key;
            }
#endif
        } else if (QFileInfo::exists(profile.settingsFile)) {
            if (!QFile::copy(profile.settingsFile, root + QStringLiteral("/settings.file"))) {
                return fail({Errors::storage, QStringLiteral("Can't copy the settings file into the backup.")});
            }
            m.settingsKind = QStringLiteral("file");
            m.settingsFile = profile.settingsFile;
        }
    }

    QString error;
    if (!writeJson(root + QStringLiteral("/backup.json"), m.toJson(), &error, true)) {
        return fail({Errors::storage, error});
    }
    return Result<BackupManifest>::ok(m);
}

Result<BackupManifest> Backups::load(const QString &id) const
{
    if (!validId(id)) {
        return Result<BackupManifest>::fail(Errors::invalidArgument, QStringLiteral("\"%1\" is not a backup id.").arg(id));
    }
    const QString path = folder(id) + QStringLiteral("/backup.json");
    if (!QFileInfo::exists(path)) {
        return Result<BackupManifest>::fail(Errors::notFound, QStringLiteral("Backup %1 is missing.").arg(id));
    }
    const Result<QJsonObject> read = readJson(path);
    if (!read.ok()) {
        return Result<BackupManifest>::fail(read.error);
    }
    Result<BackupManifest> m = BackupManifest::fromJson(*read.value);
    if (m.ok() && m.value->id != id) {
        return Result<BackupManifest>::fail(Errors::integrity, QStringLiteral("Backup %1's manifest names another backup.").arg(id));
    }
    return m;
}

QList<BackupManifest> Backups::list() const
{
    QList<BackupManifest> list;
    for (const QString &id : QDir(m_home.backupsDir()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed)) {
        Result<BackupManifest> m = load(id);
        if (m.ok()) {
            list.append(*m.value);
        }
    }
    return list;
}

QString Backups::verify(const BackupManifest &m) const
{
    const QString data = folder(m.id) + QStringLiteral("/profile");
    for (const QJsonValue &v : m.files) {
        const QJsonObject entry = v.toObject();
        const QString path = QDir(data).filePath(entry.value(QStringLiteral("path")).toString());
        const Result<QString> hash = hashFile(path);
        if (!hash.ok() || *hash.value != entry.value(QStringLiteral("sha256")).toString()) {
            return QStringLiteral("%1 is missing or changed in backup %2.").arg(entry.value(QStringLiteral("path")).toString(), m.id);
        }
    }
    return {};
}

Error Backups::materialize(const BackupManifest &m, const QString &destination) const
{
    const QString damaged = verify(m);
    if (!damaged.isEmpty()) {
        return {Errors::integrity, damaged};
    }
    QString error;
    if (!copyTree(folder(m.id) + QStringLiteral("/profile"), destination, &error)) {
        return {Errors::storage, error};
    }
    return {};
}

Error replaceProfileFile(const QString &source, const QString &destination, bool database)
{
    QFile input(source);
    QSaveFile output(destination);
    if (!input.open(QIODevice::ReadOnly) || !QDir().mkpath(QFileInfo(destination).absolutePath())
        || !output.open(QIODevice::WriteOnly) || !output.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        return {Errors::storage, QStringLiteral("Cannot stage %1.").arg(destination)};
    }
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    for (;;) {
        const qint64 n = input.read(buffer.data(), buffer.size());
        if (n < 0 || output.write(buffer.constData(), n) != n) {
            return {Errors::storage, QStringLiteral("Cannot copy %1.").arg(destination)};
        }
        if (!n) break;
    }
    if (database) {
        for (const QString &suffix : {QStringLiteral("-wal"), QStringLiteral("-shm"), QStringLiteral("-journal")}) {
            const QString path = destination + suffix;
            if (QFileInfo::exists(path) && !QFile::remove(path)) {
                return {Errors::storage, QStringLiteral("Cannot clear %1.").arg(path)};
            }
        }
    }
    if (!output.commit()) {
        return {Errors::storage, QStringLiteral("Cannot replace %1: %2").arg(destination, output.errorString())};
    }
    return {};
}

Error Backups::restore(const BackupManifest &m, const ProfileLocation &profile) const
{
    const QString damaged = verify(m);
    if (!damaged.isEmpty()) {
        return {Errors::integrity, damaged, QStringLiteral("Choose another backup.")};
    }
    const QString data = folder(m.id) + QStringLiteral("/profile");
    const QString target = profile.dataDirectory;
    if (target.isEmpty() || !QDir::isAbsolutePath(target)) {
        return {Errors::invalidArgument, QStringLiteral("The profile folder to restore into is unknown.")};
    }
    QDir().mkpath(target);
    // Write every file to a temporary name first, then replace: an
    // interrupted restore leaves either the old or the new file, never half.
    QSet<QString> kept;
    for (const QJsonValue &v : m.files) {
        const QJsonObject entry = v.toObject();
        const QString relative = entry.value(QStringLiteral("path")).toString();
        kept.insert(relative);
        const QString destination = QDir(target).filePath(relative);
        const Error result = replaceProfileFile(QDir(data).filePath(relative), destination,
                                                entry.value(QStringLiteral("kind")).toString() == QLatin1String("database"));
        if (result.isError()) return result;
    }
    // Files that appeared after the backup (they are in the backup of the
    // newer state the caller took first).
    const QDir base(target);
    QDirIterator it(target, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    QStringList extra;
    while (it.hasNext()) {
        it.next();
        const QString relative = base.relativeFilePath(it.filePath());
        if (!excludedFromBackup(relative) && !kept.contains(relative) && !it.fileInfo().isSymLink()) {
            extra.append(it.filePath());
        }
    }
    for (const QString &file : extra) {
        if (!QFile::remove(file)) {
            return {Errors::storage, QStringLiteral("Cannot remove %1 during restore.").arg(file)};
        }
    }
    if (m.settingsKind == QLatin1String("file") && !profile.settingsFile.isEmpty()) {
        return replaceProfileFile(folder(m.id) + QStringLiteral("/settings.file"), profile.settingsFile);
    }
#ifdef Q_OS_WIN
    if (m.settingsKind == QLatin1String("registry")) {
        QProcess reg;
        reg.start(QStringLiteral("reg"), {QStringLiteral("import"), QDir::toNativeSeparators(folder(m.id) + QStringLiteral("/settings.reg"))});
        if (!reg.waitForFinished(30000) || reg.exitStatus() != QProcess::NormalExit || reg.exitCode() != 0) {
            return {Errors::storage, QStringLiteral("Cannot restore Windows settings.")};
        }
    }
#endif
    return {};
}
} // namespace Forge
