#pragma once

#include <QString>

// Archivist's encrypted, passwordless vault for provider credentials (API
// keys). See CREDENTIAL_VAULT.md beside this file for the design and its
// trade-offs.
//
// Each profile's database (archivist.db) holds the sealed credentials in the
// provider_credentials table (migration 33). The 256-bit master key that
// opens them lives outside SQLite, in an owner-only file beside the
// database (credential-vault.key), made on the first save. Every credential
// is sealed with XChaCha20-Poly1305 (Monocypher) under a fresh random nonce,
// with its account name as associated data.
//
// Nothing here prompts, talks to an OS credential store, logs or caches a
// plaintext key: each read decrypts on demand into memory owned by the
// caller. Every call opens its own SQLite connection, so any thread may use
// it.
namespace CredentialVault
{
enum class Status {
    Ok,
    // No credential is saved under that account.
    NotFound,
    // The database doesn't exist or isn't upgraded to the vault yet.
    Unavailable,
    // A credential is saved but its master key file is gone.
    MissingMasterKey,
    // The master key file is unreadable, malformed, or not the key the
    // credential was sealed with.
    WrongMasterKey,
    // The sealed credential failed authentication: it was changed.
    Tampered,
    // SQLite or the file system failed.
    StorageError,
};

struct ReadResult
{
    QString secret;
    Status status = Status::NotFound;
    // A sentence for the person when status is neither Ok nor NotFound.
    // Never contains a secret.
    QString error;

    [[nodiscard]] bool ok() const { return status == Status::Ok; }
};

// The master key file for the vault of `databasePath`.
[[nodiscard]] QString masterKeyPath(const QString &databasePath);

[[nodiscard]] ReadResult read(const QString &databasePath, const QString &account);

// Seals `secret` and stores it under `account`, replacing what was there in
// one transaction, so the previous credential stays until its replacement
// is stored. Makes the master key file the first time. Returns false and
// sets `error` when nothing changed.
bool write(const QString &databasePath, const QString &account, const QString &secret, QString *error = nullptr);

// Removes the credential saved under `account`. True when none remains.
bool remove(const QString &databasePath, const QString &account, QString *error = nullptr);

// For messages: "encrypted key vault".
[[nodiscard]] QString locationName();
} // namespace CredentialVault
