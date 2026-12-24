#include "credential_vault.h"

#include "Core/Database/core_database.h"
#include "Core/core_error.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>

#include <array>

#include "monocypher.h"

namespace
{
constexpr qsizetype masterKeySize = 32;
constexpr qsizetype nonceSize = 24;
constexpr qsizetype tagSize = 16;
constexpr qsizetype keyIdSize = 16;
constexpr int sealFormat = 1;
// The key file: this marker, then the 32 key bytes. Nothing else.
constexpr char keyFileMagic[] = "AVK1";
constexpr qsizetype keyFileMagicSize = 4;

const QString tableName = QStringLiteral("provider_credentials");

// Wipes the bytes it holds when it goes away, so a key or a plaintext
// credential doesn't linger in freed memory.
struct SecretBytes
{
    QByteArray bytes;
    SecretBytes() = default;
    explicit SecretBytes(QByteArray value) : bytes(std::move(value)) {}
    ~SecretBytes() { wipe(); }
    SecretBytes(const SecretBytes &) = delete;
    SecretBytes &operator=(const SecretBytes &) = delete;
    void wipe()
    {
        if (!bytes.isEmpty()) {
            // detach() first: a shared QByteArray would wipe someone else's copy.
            bytes.detach();
            crypto_wipe(bytes.data(), static_cast<size_t>(bytes.size()));
            bytes.clear();
        }
    }
    [[nodiscard]] const uint8_t *data() const { return reinterpret_cast<const uint8_t *>(bytes.constData()); }
};

QByteArray randomBytes(qsizetype size)
{
    QByteArray bytes(size, Qt::Uninitialized);
    // QRandomGenerator::system() reads the operating system's
    // cryptographically secure generator (getrandom, arc4random,
    // BCryptGenRandom).
    QRandomGenerator::system()->generate(reinterpret_cast<quint32 *>(bytes.data()),
                                         reinterpret_cast<quint32 *>(bytes.data() + size));
    return bytes;
}

// Bound to every sealed credential, so a row copied under another account
// fails authentication instead of handing one provider another's key.
QByteArray associatedData(const QString &account)
{
    return QByteArray("archivist-credential-vault:v1:") + account.toUtf8();
}

// Names the master key without revealing it, so a credential sealed under
// another key reports "wrong master key" instead of "tampered".
QString keyIdFor(const SecretBytes &key)
{
    static const QByteArray label("archivist-credential-vault key-id v1");
    std::array<uint8_t, keyIdSize> id{};
    crypto_blake2b_keyed(id.data(), id.size(), key.data(), masterKeySize, reinterpret_cast<const uint8_t *>(label.constData()),
                         static_cast<size_t>(label.size()));
    return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(id.data()), keyIdSize).toHex());
}

enum class KeyLoad { Loaded, Missing, Invalid };

KeyLoad loadMasterKey(const QString &path, SecretBytes *key)
{
    QFile file(path);
    if (!file.exists()) {
        return KeyLoad::Missing;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return KeyLoad::Invalid;
    }
    SecretBytes contents(file.read(keyFileMagicSize + masterKeySize + 1));
    if (contents.bytes.size() != keyFileMagicSize + masterKeySize || !contents.bytes.startsWith(keyFileMagic)) {
        return KeyLoad::Invalid;
    }
    key->bytes = contents.bytes.mid(keyFileMagicSize);
    return KeyLoad::Loaded;
}

// Makes the master key file, readable and writable by its owner only. On
// Windows the file inherits the per-user ACL of the profile folder.
// O_EXCL-style creation means two processes can't each write a different
// key: the second one finds the first one's file and uses it.
bool createMasterKey(const QString &path, QString *error)
{
    QFile file(path);
    SecretBytes contents(QByteArray(keyFileMagic, keyFileMagicSize) + randomBytes(masterKeySize));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        if (file.exists()) {
            return true;
        }
        if (error) {
            *error = QStringLiteral("Archivist couldn't create its key vault file (%1).").arg(file.errorString());
        }
        return false;
    }
    const bool written = file.write(contents.bytes) == contents.bytes.size() && file.flush();
    file.close();
    if (!written) {
        file.remove();
        if (error) {
            *error = QStringLiteral("Archivist couldn't write its key vault file.");
        }
        return false;
    }
    // Some file systems ignore the creation mode; insist.
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

// The vault's database, or nothing when it doesn't exist or predates
// migration 33. Never creates a database.
bool openVault(const QString &databasePath, CoreDatabase &database)
{
    if (databasePath.isEmpty() || !QFileInfo(databasePath).isFile()) {
        return false;
    }
    database.open(databasePath);
    return database.tableExists(tableName);
}

QString unavailableMessage()
{
    return QStringLiteral("Archivist's database isn't ready to keep keys yet. Restart Archivist and try again.");
}
} // namespace

namespace CredentialVault
{
QString masterKeyPath(const QString &databasePath)
{
    return QFileInfo(databasePath).dir().filePath(QStringLiteral("credential-vault.key"));
}

QString locationName()
{
    return QStringLiteral("encrypted key vault");
}

ReadResult read(const QString &databasePath, const QString &account)
{
    ReadResult result;
    const auto fail = [&](Status status, const QString &message) {
        result.status = status;
        result.error = message;
        return result;
    };

    QByteArray nonce;
    QByteArray ciphertext;
    QByteArray tag;
    QString keyId;
    int format = 0;
    try {
        CoreDatabase database;
        if (!openVault(databasePath, database)) {
            return fail(Status::Unavailable, unavailableMessage());
        }
        auto statement = database.prepare(QStringLiteral("SELECT format, key_id, nonce, ciphertext, tag FROM provider_credentials WHERE account = ?"));
        statement.bind(1, account);
        if (!statement.step()) {
            result.status = Status::NotFound;
            return result;
        }
        format = statement.value(0).toInt();
        keyId = statement.value(1).toString();
        nonce = statement.value(2).toByteArray();
        ciphertext = statement.value(3).toByteArray();
        tag = statement.value(4).toByteArray();
    } catch (const CoreError &failure) {
        return fail(Status::StorageError, QStringLiteral("Archivist couldn't read its key vault: %1").arg(failure.message()));
    }

    const QString reenter = QStringLiteral(" Enter the key again in Settings to replace it.");
    if (format != sealFormat || nonce.size() != nonceSize || tag.size() != tagSize) {
        return fail(Status::Tampered, QStringLiteral("The saved key is damaged and can't be used.") + reenter);
    }

    SecretBytes key;
    switch (loadMasterKey(masterKeyPath(databasePath), &key)) {
    case KeyLoad::Missing:
        return fail(Status::MissingMasterKey, QStringLiteral("The saved key can't be unlocked: its vault key file is missing.") + reenter);
    case KeyLoad::Invalid:
        return fail(Status::WrongMasterKey, QStringLiteral("The saved key can't be unlocked: its vault key file is unreadable.") + reenter);
    case KeyLoad::Loaded:
        break;
    }
    if (keyIdFor(key) != keyId) {
        return fail(Status::WrongMasterKey, QStringLiteral("The saved key was locked with a different vault key file.") + reenter);
    }

    const QByteArray ad = associatedData(account);
    SecretBytes plain(QByteArray(ciphertext.size(), Qt::Uninitialized));
    const int opened = crypto_aead_unlock(reinterpret_cast<uint8_t *>(plain.bytes.data()), reinterpret_cast<const uint8_t *>(tag.constData()),
                                          key.data(), reinterpret_cast<const uint8_t *>(nonce.constData()),
                                          reinterpret_cast<const uint8_t *>(ad.constData()), static_cast<size_t>(ad.size()),
                                          reinterpret_cast<const uint8_t *>(ciphertext.constData()), static_cast<size_t>(ciphertext.size()));
    if (opened != 0) {
        return fail(Status::Tampered, QStringLiteral("The saved key failed its integrity check and can't be used.") + reenter);
    }
    result.secret = QString::fromUtf8(plain.bytes);
    result.status = Status::Ok;
    return result;
}

bool write(const QString &databasePath, const QString &account, const QString &secret, QString *error)
{
    const auto fail = [&](const QString &message) {
        if (error) {
            *error = message;
        }
        return false;
    };

    try {
        CoreDatabase database;
        if (!openVault(databasePath, database)) {
            return fail(unavailableMessage());
        }

        const QString keyPath = masterKeyPath(databasePath);
        SecretBytes key;
        KeyLoad load = loadMasterKey(keyPath, &key);
        if (load == KeyLoad::Missing) {
            QString created;
            if (!createMasterKey(keyPath, &created)) {
                return fail(created);
            }
            load = loadMasterKey(keyPath, &key);
        }
        if (load != KeyLoad::Loaded) {
            // Never replace a key file that exists: it may still open other
            // credentials, and the person can fix its permissions.
            return fail(QStringLiteral("Archivist couldn't read its key vault file %1.").arg(QDir::toNativeSeparators(keyPath)));
        }

        const QByteArray nonce = randomBytes(nonceSize);
        const QByteArray ad = associatedData(account);
        SecretBytes plain(secret.toUtf8());
        QByteArray ciphertext(plain.bytes.size(), Qt::Uninitialized);
        QByteArray tag(tagSize, Qt::Uninitialized);
        crypto_aead_lock(reinterpret_cast<uint8_t *>(ciphertext.data()), reinterpret_cast<uint8_t *>(tag.data()), key.data(),
                         reinterpret_cast<const uint8_t *>(nonce.constData()), reinterpret_cast<const uint8_t *>(ad.constData()),
                         static_cast<size_t>(ad.size()), plain.data(), static_cast<size_t>(plain.bytes.size()));
        plain.wipe();

        const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        // One statement: the previous credential is replaced only when the
        // new one is stored.
        auto statement = database.prepare(QStringLiteral(
            "INSERT INTO provider_credentials (account, format, key_id, nonce, ciphertext, tag, created_at, updated_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(account) DO UPDATE SET format = excluded.format, key_id = excluded.key_id, nonce = excluded.nonce, "
            "ciphertext = excluded.ciphertext, tag = excluded.tag, updated_at = excluded.updated_at"));
        statement.bindAll({account, sealFormat, keyIdFor(key), nonce, ciphertext, tag, now, now});
        statement.run();
    } catch (const CoreError &failure) {
        return fail(QStringLiteral("Archivist couldn't save to its key vault: %1").arg(failure.message()));
    }

    // Prove a restart would find it.
    const ReadResult stored = read(databasePath, account);
    if (!stored.ok() || stored.secret != secret) {
        return fail(stored.error.isEmpty() ? QStringLiteral("The key vault did not return the saved key.") : stored.error);
    }
    return true;
}

bool remove(const QString &databasePath, const QString &account, QString *error)
{
    try {
        CoreDatabase database;
        if (!openVault(databasePath, database)) {
            // No vault, so nothing is saved in it.
            return true;
        }
        auto statement = database.prepare(QStringLiteral("DELETE FROM provider_credentials WHERE account = ?"));
        statement.bind(1, account);
        statement.run();
        auto check = database.prepare(QStringLiteral("SELECT 1 FROM provider_credentials WHERE account = ?"));
        check.bind(1, account);
        return !check.step();
    } catch (const CoreError &failure) {
        if (error) {
            *error = QStringLiteral("Archivist couldn't remove the key from its key vault: %1").arg(failure.message());
        }
        return false;
    }
}
} // namespace CredentialVault
