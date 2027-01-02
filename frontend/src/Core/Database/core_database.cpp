#include "core_database.h"

#include "../core_error.h"

#include <algorithm>
#include <QDateTime>
#include <QThread>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QtDebug>
#include <sqlite3.h>

namespace
{
bool hasColumn(sqlite3 *database, const QString &table, const QString &column)
{
    sqlite3_stmt *statement = nullptr;
    const QByteArray sql = QStringLiteral("SELECT 1 FROM pragma_table_info(?1) WHERE name = ?2 COLLATE NOCASE").toUtf8();
    bool found = false;
    if (sqlite3_prepare_v2(database, sql.constData(), -1, &statement, nullptr) == SQLITE_OK) {
        const QByteArray t = table.toUtf8();
        const QByteArray c = column.toUtf8();
        sqlite3_bind_text(statement, 1, t.constData(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, c.constData(), -1, SQLITE_TRANSIENT);
        found = sqlite3_step(statement) == SQLITE_ROW;
    }
    sqlite3_finalize(statement);
    return found;
}

QString normalizedSql(QString sql)
{
    sql.remove(QRegularExpression(QStringLiteral("--[^\\n]*")));
    sql.remove(QRegularExpression(QStringLiteral("[\\s;\"`\\[\\]]")));
    return sql.toLower();
}

// True when the existing index `name` is defined exactly as `statement`.
bool sameIndex(sqlite3 *database, const QString &name, const QString &statement)
{
    sqlite3_stmt *query = nullptr;
    QString existing;
    if (sqlite3_prepare_v2(database, "SELECT sql FROM sqlite_master WHERE type = 'index' AND name = ?1", -1, &query, nullptr) == SQLITE_OK) {
        const QByteArray n = name.toUtf8();
        sqlite3_bind_text(query, 1, n.constData(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(query) == SQLITE_ROW) {
            existing = QString::fromUtf8(reinterpret_cast<const char *>(sqlite3_column_text(query, 0)));
        }
    }
    sqlite3_finalize(query);
    return !existing.isEmpty() && normalizedSql(existing) == normalizedSql(statement);
}

// Runs a migration one statement at a time. A statement that adds a column
// the table already has is skipped instead of failing the migration: some
// databases made by older development code (the old backend, early
// branches) already carry a column a later migration adds, and the rest of
// that migration (backfills guarded by "IS NULL") still applies. Every other
// error fails the migration as before.
void execMigration(sqlite3 *database, const QString &sql)
{
    static const QRegularExpression addColumn(
        QStringLiteral("^\\s*ALTER\\s+TABLE\\s+[\"`\\[]?(\\w+)[\"`\\]]?\\s+ADD\\s+(?:COLUMN\\s+)?[\"`\\[]?(\\w+)"),
        QRegularExpression::CaseInsensitiveOption
    );
    static const QRegularExpression createIndex(
        QStringLiteral("^\\s*CREATE\\s+(?:UNIQUE\\s+)?INDEX\\s+[\"`\\[]?(\\w+)"),
        QRegularExpression::CaseInsensitiveOption
    );
    const QByteArray utf8 = sql.toUtf8();
    const char *cursor = utf8.constData();
    while (cursor && *cursor) {
        sqlite3_stmt *statement = nullptr;
        const char *tail = nullptr;
        int code = sqlite3_prepare_v2(database, cursor, -1, &statement, &tail);
        if (code != SQLITE_OK) {
            // A failed prepare leaves tail where parsing stopped, which can
            // be inside the statement ("... TEXT NOT" of a column that
            // exists). Skip to the statement's real end, so a skipped
            // statement never leaves its rest to run as the next one.
            for (const char *end = cursor; *end; ++end) {
                if (*end == ';' && sqlite3_complete(QByteArray(cursor, int(end - cursor) + 1).constData())) {
                    tail = end + 1;
                    break;
                }
            }
        }
        const QString text = QString::fromUtf8(cursor, tail ? int(tail - cursor) : -1).trimmed();
        cursor = tail;
        if (code == SQLITE_OK && statement) {
            while ((code = sqlite3_step(statement)) == SQLITE_ROW) {
            }
            if (code == SQLITE_DONE) {
                code = SQLITE_OK;
            }
        }
        const QString message = QString::fromUtf8(sqlite3_errmsg(database));
        sqlite3_finalize(statement);
        if (code == SQLITE_OK) {
            continue;
        }
        // Comments before the statement are part of its text; skip them.
        QString bare = text;
        static const QRegularExpression leadingComments(QStringLiteral("^(?:\\s*--[^\\n]*\\n)+"));
        bare.remove(leadingComments);
        const QRegularExpressionMatch match = addColumn.match(bare);
        if (match.hasMatch() && message.startsWith(QStringLiteral("duplicate column name"), Qt::CaseInsensitive)
            && hasColumn(database, match.captured(1), match.captured(2))) {
            qWarning().noquote() << "[Core] Migration: column" << match.captured(1) + QLatin1Char('.') + match.captured(2)
                                 << "already exists; keeping it.";
            continue;
        }
        // The same for an index that older code already made on the same
        // table with the same definition.
        const QRegularExpressionMatch index = createIndex.match(bare);
        if (index.hasMatch() && message.contains(QStringLiteral("already exists"), Qt::CaseInsensitive)
            && sameIndex(database, index.captured(1), bare)) {
            qWarning().noquote() << "[Core] Migration: index" << index.captured(1) << "already exists; keeping it.";
            continue;
        }
        throw CoreError(QStringLiteral("SQLite exec failed (%1): %2 · %3").arg(code).arg(message, text.simplified().left(160)));
    }
}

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
    int version = 0;
    QString error;
    const auto readVersion = [&](const QByteArray &name, int flags) {
        sqlite3 *database = nullptr;
        error.clear();
        const int openCode = sqlite3_open_v2(name.constData(), &database, flags, nullptr);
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
    };
    readVersion(info.absoluteFilePath().toUtf8(), SQLITE_OPEN_READONLY);

    // A WAL database copied or restored without its -shm file can't be
    // opened read-only. With no write-ahead log holding newer pages, the
    // file itself is the whole database, so read it as immutable.
    const QFileInfo wal(info.absoluteFilePath() + QStringLiteral("-wal"));
    if (!error.isEmpty() && (!wal.exists() || wal.size() == 0)) {
        const QUrl uri = QUrl::fromLocalFile(info.absoluteFilePath());
        readVersion(uri.toEncoded() + "?immutable=1", SQLITE_OPEN_READONLY | SQLITE_OPEN_URI);
    }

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
    sqlite3_busy_timeout(m_database, defaultBusyTimeoutMs);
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

void CoreDatabase::setBusyTimeout(int milliseconds)
{
    if (m_database) {
        sqlite3_busy_timeout(m_database, std::max(0, milliseconds));
    }
}

bool CoreDatabase::isBusy(const std::exception &error)
{
    const auto *core = dynamic_cast<const CoreError *>(&error);
    const int code = core ? core->details().value(QStringLiteral("sqliteCode"), -1).toInt() : -1;
    return code == SQLITE_BUSY || code == SQLITE_LOCKED;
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
                .arg(message, sql.simplified().left(160)),
            {{QStringLiteral("sqliteCode"), resultCode & 0xff}}
        );
    }
}

qint64 CoreDatabase::beginTiming()
{
    m_timing = true;
    m_firstStatement.clear();
    return QDateTime::currentMSecsSinceEpoch();
}

void CoreDatabase::endTiming(qint64 started, bool committed)
{
    m_timing = false;
    const qint64 held = QDateTime::currentMSecsSinceEpoch() - started;

    if (held >= slowTransactionMs) {
        const QThread *thread = QThread::currentThread();
        qWarning().noquote() << QStringLiteral("[Core] Held the write lock for %1 ms (%2) on thread %3; first statement: %4")
                                    .arg(held)
                                    .arg(committed ? QStringLiteral("committed") : QStringLiteral("rolled back"))
                                    .arg(thread && !thread->objectName().isEmpty() ? thread->objectName() : QStringLiteral("unnamed"))
                                    .arg(m_firstStatement.isEmpty() ? QStringLiteral("none") : m_firstStatement);
    }
}

SqliteStatement CoreDatabase::prepare(const QString &sql)
{
    if (!m_database) {
        throw CoreError(QStringLiteral("The database is not open."));
    }

    if (m_timing && m_firstStatement.isEmpty()) {
        m_firstStatement = sql.simplified().left(120);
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
                execMigration(m_database, sql);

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
