#pragma once

#include "sqlite_statement.h"

#include <QString>
#include <QStringList>
#include <exception>
#include <type_traits>
#include <utility>

struct sqlite3;

// One SQLite connection to archivist.db with the same settings the Node
// backend uses (WAL, foreign keys, 5s busy timeout). Not thread-safe: each
// thread owns its own CoreDatabase.
class CoreDatabase final
{
public:
    static constexpr const char *migrationResourceDirectory = ":/archivist/core/migrations";

    CoreDatabase() = default;
    ~CoreDatabase();

    CoreDatabase(const CoreDatabase &) = delete;
    CoreDatabase &operator=(const CoreDatabase &) = delete;

    void open(const QString &path);
    void close();
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] const QString &path() const;
    [[nodiscard]] sqlite3 *handle() const;

    void exec(const QString &sql);
    [[nodiscard]] SqliteStatement prepare(const QString &sql);

    [[nodiscard]] int userVersion();
    // Rows changed by the most recent INSERT, UPDATE or DELETE.
    [[nodiscard]] int changes() const;
    // How long a statement waits for another connection's write lock
    // before failing with SQLITE_BUSY. Background workers wait longer than
    // the interface does (Preparation, the semantic index, the Wiki).
    static constexpr int defaultBusyTimeoutMs = 5000;
    static constexpr int backgroundBusyTimeoutMs = 30000;
    void setBusyTimeout(int milliseconds);
    // True when `error` is SQLite's "database is locked" (SQLITE_BUSY or
    // SQLITE_LOCKED): another connection held the write lock too long. Such
    // an error says nothing about the data; try again later.
    [[nodiscard]] static bool isBusy(const std::exception &error);

    // True while a transaction is open on this connection.
    [[nodiscard]] bool inTransaction() const;
    [[nodiscard]] bool hasCompileOption(const QString &option);
    [[nodiscard]] bool tableExists(const QString &name);

    // Checks, without writing anything, that the migrations in `directory`
    // are usable (valid manifest, versions 1..N without gaps or duplicates,
    // latestVersion matching, every SQL file readable) and that the database
    // at `path`, if it exists, is not newer than they are. Throws CoreError
    // with an actionable message otherwise.
    static void checkCompatibility(
        const QString &path,
        const QString &directory = QString::fromLatin1(migrationResourceDirectory)
    );

    // Applies every bundled migration newer than PRAGMA user_version and
    // returns how many ran. The manifest is checked first, and a database
    // newer than the manifest is refused. Each migration runs in its own
    // transaction: when one fails it rolls back, the ones before it stay,
    // and the error names the version the database is left at.
    int runMigrations(const QString &directory = QString::fromLatin1(migrationResourceDirectory));
    [[nodiscard]] static int latestBundledVersion(
        const QString &directory = QString::fromLatin1(migrationResourceDirectory)
    );

    // Runs `work` inside BEGIN IMMEDIATE ... COMMIT and rolls back on throw.
    template<typename Work>
    auto transaction(Work &&work) -> decltype(work())
    {
        exec(QStringLiteral("BEGIN IMMEDIATE"));

        try {
            if constexpr (std::is_void_v<decltype(work())>) {
                std::forward<Work>(work)();
                exec(QStringLiteral("COMMIT"));
            } else {
                auto result = std::forward<Work>(work)();
                exec(QStringLiteral("COMMIT"));
                return result;
            }
        } catch (...) {
            rollbackQuietly();
            throw;
        }
    }

private:
    void rollbackQuietly();

    sqlite3 *m_database = nullptr;
    QString m_path;
};
