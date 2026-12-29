#pragma once

// Recoverable copies of an Archivist profile (FORGE.md#backups).
//
// A profile is a folder: archivist.db (and one database per local
// profile under profiles/<id>/), credential-vault.key beside each database,
// settings, themes, unsaved-edit recovery and the local profile registry.
// Databases are copied with SQLite's online backup API, so the copy is
// consistent even with a WAL and concurrent readers; every other file is
// copied byte for byte. Caches, runtime logs and Observatory records are
// left out. Each backup has a manifest with every file's SHA-256 and each
// database's schema version, and is owner-only: it holds credentials.

#include "forge_support.h"

#include <QJsonArray>

namespace Forge
{
Error replaceProfileFile(const QString &source, const QString &destination, bool database = false);

namespace Sqlite
{
// Consistent copy of a live database with sqlite3_backup_*. Retries while
// the source is busy, up to `busyTimeoutMs`.
Error backup(const QString &source, const QString &destination, int busyTimeoutMs = 10000);
// PRAGMA user_version, or -1.
int userVersion(const QString &path);
// PRAGMA integrity_check (and foreign_key_check); empty when healthy.
QString check(const QString &path);
[[nodiscard]] bool isDatabase(const QString &path);
} // namespace Sqlite

struct BackupManifest
{
    QString id;
    QString createdAt;
    QString reason;          // "before promoting X", "newer data kept before rollback"
    QString profileDirectory;
    QString settingsFile;    // copied QSettings file, when the profile has one outside its folder
    QString settingsKind;    // none | file | registry
    QJsonArray files;        // {path, kind: database|file, sha256, bytes, userVersion}
    int schema = -1;         // the main database's schema version
    bool protectedFromCleanup = true;
    QString installation;    // the Stable installation this data belonged to

    [[nodiscard]] QJsonObject toJson() const;
    static Result<BackupManifest> fromJson(const QJsonObject &object);
    [[nodiscard]] int highestProfileSchema() const;
    [[nodiscard]] qint64 bytes() const;
};

struct ProfileLocation
{
    QString dataDirectory;   // the profile folder
    QString settingsFile;    // QSettings file outside the folder (system profile), or empty
};

class Backups
{
public:
    explicit Backups(Home home);
    [[nodiscard]] QString folder(const QString &id) const;

    // Copies the profile into a new backup. Refuses when free space is
    // short of twice the profile's size.
    Result<BackupManifest> create(const ProfileLocation &profile, const QString &reason, const QString &installation);
    Result<BackupManifest> load(const QString &id) const;
    QList<BackupManifest> list() const;
    // Re-hashes every file; empty when the backup is intact.
    QString verify(const BackupManifest &manifest) const;

    // Makes the profile folder match the backup: databases replaced (their
    // -wal and -shm removed), files restored, files the backup doesn't have
    // removed. Call only after the current state was backed up, with every
    // writer stopped.
    Error restore(const BackupManifest &manifest, const ProfileLocation &profile) const;

    // A working copy of a backup in `destination` (for a trial migration).
    Error materialize(const BackupManifest &manifest, const QString &destination) const;

private:
    Home m_home;
};

// Files and folders a backup never includes, relative to the profile.
[[nodiscard]] bool excludedFromBackup(const QString &relativePath);
} // namespace Forge
