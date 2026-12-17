#include "core_database.h"

#include "../core_error.h"

#include <algorithm>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <sqlite3.h>

namespace
{
struct MigrationEntry
{
    int version = 0;
    QString file;
    bool foreignKeysDisabled = false;
    bool checkForeignKeys = false;
};

// Reads and checks the manifest and that every SQL file it names can be
// read, before anything touches a database. Each problem is a CoreError that
// says what is wrong and where.
QList<MigrationEntry> readManifest(const QString &directory)
{
    const QDir dir(directory);
    const QString manifestPath = dir.filePath(QStringLiteral("migrations.json"));
    QFile manifestFile(manifestPath);

    if (!manifestFile.open(QIODevice::ReadOnly)) {
        throw CoreError(
            QStringLiteral("Missing migration manifest in %1").arg(directory)
        );
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(manifestFile.readAll(), &parseError);

    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        throw CoreError(
            QStringLiteral("The migration manifest %1 is not a valid JSON object (%2 at byte %3).")
                .arg(manifestPath, parseError.errorString())
                .arg(parseError.offset)
        );
    }

    const QJsonObject manifest = document.object();
    const QJsonValue list = manifest.value(QStringLiteral("migrations"));

    if (!list.isArray() || list.toArray().isEmpty()) {
        throw CoreError(
            QStringLiteral("The migration manifest %1 lists no migrations.").arg(manifestPath)
        );
    }

    QList<MigrationEntry> entries;
    QSet<int> seen;
    int position = 0;

    for (const QJsonValue &value : list.toArray()) {
        ++position;
        const QJsonObject object = value.toObject();
        const QJsonValue version = object.value(QStringLiteral("version"));
        const QString file = object.value(QStringLiteral("file")).toString();

        if (!version.isDouble() || version.toDouble() != double(version.toInt()) || version.toInt() < 1 || file.isEmpty()) {
            throw CoreError(
                QStringLiteral("Migration entry %1 in %2 needs a whole-number version of 1 or more and a file name.")
                    .arg(position)
                    .arg(manifestPath)
            );
        }

        if (seen.contains(version.toInt())) {
            throw CoreError(
                QStringLiteral("Migration version %1 is listed twice in %2.").arg(version.toInt()).arg(manifestPath)
            );
        }

        seen.insert(version.toInt());
        entries.append({
            version.toInt(),
            file,
            object.value(QStringLiteral("foreignKeysDisabled")).toBool(),
            object.value(QStringLiteral("checkForeignKeys")).toBool(),
        });
    }

    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
        return left.version < right.version;
    });

    for (qsizetype index = 0; index < entries.size(); ++index) {
        if (entries.at(index).version != index + 1) {
            throw CoreError(
                QStringLiteral("Migration version %1 is missing from %2: versions must run from 1 without gaps.")
                    .arg(index + 1)
                    .arg(manifestPath)
            );
        }
    }

    const QJsonValue latest = manifest.value(QStringLiteral("latestVersion"));

    if (latest.toInt(-1) != entries.last().version) {
        throw CoreError(
            QStringLiteral("The migration manifest %1 says latestVersion %2, but its last migration is version %3.")
                .arg(manifestPath, latest.isUndefined() ? QStringLiteral("(missing)") : QString::number(latest.toInt(-1)))
                .arg(entries.last().version)
        );
    }

    for (const MigrationEntry &entry : entries) {
        QFile sqlFile(dir.filePath(entry.file));

        if (!sqlFile.open(QIODevice::ReadOnly)) {
            throw CoreError(
                QStringLiteral("Migration %1 (%2) cannot be read from %3.")
                    .arg(entry.version)
                    .arg(entry.file, directory)
            );
        }
    }

    return entries;
}

QString newerDatabaseMessage(const QString &path, int databaseVersion, int supportedVersion)
{
    return QStringLiteral(
               "The database %1 is at schema version %2, but this build of Archivist only knows "
               "versions up to %3. A newer Archivist has probably opened it. Nothing was changed: "
               "open it with that newer build, or set ARCHIVIST_DB_PATH to another database."
           )
        .arg(path)
        .arg(databaseVersion)
        .arg(supportedVersion);
}
}

void CoreDatabase::checkCompatibility(const QString &path, const QString &directory)
{
    const QList<MigrationEntry> entries = readManifest(directory);
    const QFileInfo info(path);

    if (!info.exists()) {
        return; // a new database starts at version 0
    }

    // Read-only, so a database this build must refuse is left byte for byte
    // as it was (opening it normally would switch it to WAL first).
    sqlite3 *database = nullptr;
    const QByteArray utf8Path = info.absoluteFilePath().toUtf8();
    const int openCode = sqlite3_open_v2(utf8Path.constData(), &database, SQLITE_OPEN_READONLY, nullptr);
    int version = 0;
    QString error;

    if (openCode == SQLITE_OK) {
        sqlite3_stmt *statement = nullptr;
        if (sqlite3_prepare_v2(database, "PRAGMA user_version", -1, &statement, nullptr) == SQLITE_OK
            && sqlite3_step(statement) == SQLITE_ROW) {
            version = sqlite3_column_int(statement, 0);
        } else {
            error = QString::fromUtf8(sqlite3_errmsg(database));
        }
        sqlite3_finalize(statement);
    } else {
        error = database ? QString::fromUtf8(sqlite3_errmsg(database)) : QStringLiteral("out of memory");
    }

    sqlite3_close_v2(database);

    if (!error.isEmpty()) {
        throw CoreError(QStringLiteral("Could not read the schema version of %1: %2").arg(path, error));
    }

    if (version > entries.last().version) {
        throw CoreError(newerDatabaseMessage(path, version, entries.last().version));
    }
}

CoreDatabase::~CoreDatabase()
{
    close();
}

void CoreDatabase::open(const QString &path)
{
    close();

    const QFileInfo info(path);
    QDir().mkpath(info.absolutePath());

    const QByteArray utf8Path = info.absoluteFilePath().toUtf8();
    const int resultCode = sqlite3_open_v2(
        utf8Path.constData(),
        &m_database,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX,
        nullptr
    );

    if (resultCode != SQLITE_OK) {
        const QString message = m_database
            ? QString::fromUtf8(sqlite3_errmsg(m_database))
            : QStringLiteral("out of memory");
        close();
        throw CoreError(QStringLiteral("Could not open %1: %2").arg(path, message));
    }

    m_path = info.absoluteFilePath();
    sqlite3_busy_timeout(m_database, 5000);
    exec(QStringLiteral("PRAGMA foreign_keys = ON"));
    exec(QStringLiteral("PRAGMA journal_mode = WAL"));
}

void CoreDatabase::close()
{
    if (m_database) {
        sqlite3_close_v2(m_database);
        m_database = nullptr;
    }

    m_path.clear();
}

bool CoreDatabase::isOpen() const
{
    return m_database != nullptr;
}

const QString &CoreDatabase::path() const
{
    return m_path;
}

sqlite3 *CoreDatabase::handle() const
{
    return m_database;
}

void CoreDatabase::exec(const QString &sql)
{
    if (!m_database) {
        throw CoreError(QStringLiteral("The database is not open."));
    }

    char *error = nullptr;
    const QByteArray utf8 = sql.toUtf8();
    const int resultCode = sqlite3_exec(m_database, utf8.constData(), nullptr, nullptr, &error);

    if (resultCode != SQLITE_OK) {
        const QString message = error
            ? QString::fromUtf8(error)
            : QString::fromUtf8(sqlite3_errmsg(m_database));
        sqlite3_free(error);
        throw CoreError(
            QStringLiteral("SQLite exec failed (%1): %2 · %3")
                .arg(resultCode)
                .arg(message, sql.simplified().left(160))
        );
    }
}

SqliteStatement CoreDatabase::prepare(const QString &sql)
{
    if (!m_database) {
        throw CoreError(QStringLiteral("The database is not open."));
    }

    return SqliteStatement(m_database, sql);
}

int CoreDatabase::changes() const
{
    return m_database ? sqlite3_changes(m_database) : 0;
}

bool CoreDatabase::inTransaction() const
{
    return m_database && sqlite3_get_autocommit(m_database) == 0;
}

int CoreDatabase::userVersion()
{
    return prepare(QStringLiteral("PRAGMA user_version")).scalar().toInt();
}

bool CoreDatabase::hasCompileOption(const QString &option)
{
    return prepare(QStringLiteral("SELECT sqlite_compileoption_used(?)"))
        .bind(1, option)
        .scalar()
        .toInt() == 1;
}

bool CoreDatabase::tableExists(const QString &name)
{
    return prepare(QStringLiteral(
               "SELECT 1 FROM sqlite_master WHERE type IN ('table', 'view') AND name = ? LIMIT 1"
           ))
        .bind(1, name)
        .one()
        .has_value();
}

int CoreDatabase::latestBundledVersion(const QString &directory)
{
    const QList<MigrationEntry> entries = readManifest(directory);
    return entries.isEmpty() ? 0 : entries.last().version;
}

int CoreDatabase::runMigrations(const QString &directory)
{
    const QList<MigrationEntry> entries = readManifest(directory);
    const int currentVersion = userVersion();
    int applied = 0;

    if (currentVersion > entries.last().version) {
        throw CoreError(newerDatabaseMessage(m_path, currentVersion, entries.last().version));
    }

    for (const MigrationEntry &entry : entries) {
        if (entry.version <= currentVersion) {
            continue;
        }

        QFile sqlFile(QDir(directory).filePath(entry.file));

        if (!sqlFile.open(QIODevice::ReadOnly)) {
            throw CoreError(QStringLiteral("Missing migration %1").arg(entry.file));
        }

        const QString sql = QString::fromUtf8(sqlFile.readAll());
        const bool foreignKeysWereEnabled =
            prepare(QStringLiteral("PRAGMA foreign_keys")).scalar().toInt() == 1;
        const bool disableForeignKeys = entry.foreignKeysDisabled && foreignKeysWereEnabled;

        // PRAGMA foreign_keys is a no-op inside a transaction, so it is
        // switched around the migration like the Node runner does.
        if (disableForeignKeys) {
            exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        }

        try {
            transaction([&]() {
                exec(sql);

                if (entry.checkForeignKeys) {
                    const QList<QVariantMap> violations =
                        prepare(QStringLiteral("PRAGMA foreign_key_check")).all();

                    if (!violations.isEmpty()) {
                        throw CoreError(
                            QStringLiteral("Migration %1 produced %2 foreign-key violation(s).")
                                .arg(entry.version)
                                .arg(violations.size())
                        );
                    }
                }

                exec(QStringLiteral("PRAGMA user_version = %1").arg(entry.version));
            });
        } catch (const CoreError &error) {
            if (disableForeignKeys) {
                exec(QStringLiteral("PRAGMA foreign_keys = ON"));
            }

            // The migration's own transaction rolled back; earlier ones in
            // this run stay committed, so the database is at a known version.
            throw CoreError(
                QStringLiteral("Migration %1 failed and was rolled back; the database stays at schema version %2. %3")
                    .arg(entry.version)
                    .arg(userVersion())
                    .arg(error.message())
            );
        } catch (...) {
            if (disableForeignKeys) {
                exec(QStringLiteral("PRAGMA foreign_keys = ON"));
            }

            throw;
        }

        if (disableForeignKeys) {
            exec(QStringLiteral("PRAGMA foreign_keys = ON"));
        }

        ++applied;
    }

    return applied;
}

void CoreDatabase::rollbackQuietly()
{
    if (m_database && !sqlite3_get_autocommit(m_database)) {
        sqlite3_exec(m_database, "ROLLBACK", nullptr, nullptr, nullptr);
    }
}
