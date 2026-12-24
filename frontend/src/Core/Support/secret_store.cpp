#include "secret_store.h"

#include "Core/Support/app_profile.h"
#include "Core/Support/credential_vault.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QSettings>

namespace
{
// Guarded by storeMutex().
bool &readOnly()
{
    static bool value = false;
    return value;
}

// The settings file holds the secret unencrypted, so only its owner may read
// it. QSettings creates it with the umask (usually 0644) and keeps whatever
// permissions it has when it rewrites it. On Windows QSettings uses the
// registry, under the user's own key, and there is no file to restrict.
void protectSettingsFile(const QSettings &settings)
{
    const QString path = settings.fileName();

    if (!QFileInfo(path).isFile()) {
        return;
    }

    const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;

    if ((QFile::permissions(path) & ~(ownerOnly | QFileDevice::ReadUser | QFileDevice::WriteUser)) != 0) {
        QFile::setPermissions(path, ownerOnly);
    }
}

// The app's settings file: where secrets live in a disposable test profile
// (ARCHIVIST_PROFILE_DIR), so a test run never reads or changes the
// person's own credentials, and where older builds left them unencrypted
// off macOS (read only to move them into protected storage).
QString settingsRead(const QString &account)
{
    const QSettings settings;
    const QString secret = settings.value(QStringLiteral("secrets/") + account).toString();

    // Older builds left the file readable by everyone.
    if (!secret.isEmpty() && !readOnly()) {
        protectSettingsFile(settings);
    }

    return secret;
}

bool settingsWrite(const QString &account, const QString &secret, QString *error)
{
    QSettings settings;
    const QString key = QStringLiteral("secrets/") + account;
    const QVariant previous = settings.value(key);
    settings.setValue(key, secret);
    settings.sync();
    protectSettingsFile(settings);

    if (settings.status() != QSettings::NoError) {
        // QSettings keeps a per-process cache: put the previous value back
        // so this run doesn't use a key that never reached the disk.
        if (previous.isValid()) {
            settings.setValue(key, previous);
        } else {
            settings.remove(key);
        }

        if (error) {
            *error = QStringLiteral("The app settings file could not be written.");
        }

        return false;
    }

    return true;
}

void settingsRemove(const QString &account)
{
    QSettings settings;
    settings.remove(QStringLiteral("secrets/") + account);
}
} // namespace

#if defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

namespace
{
// Owns a CoreFoundation reference.
template<typename T>
struct CFHandle
{
    T value = nullptr;
    explicit CFHandle(T created = nullptr) : value(created) {}
    ~CFHandle() { if (value) CFRelease(value); }
    CFHandle(const CFHandle &) = delete;
    CFHandle &operator=(const CFHandle &) = delete;
};

CFStringRef createString(const QString &value)
{
    return CFStringCreateWithCharacters(
        kCFAllocatorDefault,
        reinterpret_cast<const UniChar *>(value.utf16()),
        value.size()
    );
}

CFMutableDictionaryRef createQuery(const QString &account)
{
    CFMutableDictionaryRef query = CFDictionaryCreateMutable(
        kCFAllocatorDefault,
        0,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
    );
    CFHandle<CFStringRef> serviceName(createString(QStringLiteral("Archivist")));
    CFHandle<CFStringRef> accountName(createString(account));
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, serviceName.value);
    CFDictionarySetValue(query, kSecAttrAccount, accountName.value);
    return query;
}

QString statusMessage(OSStatus status)
{
    CFHandle<CFStringRef> message(SecCopyErrorMessageString(status, nullptr));

    if (!message.value) {
        return QStringLiteral("Keychain error %1.").arg(status);
    }

    const CFIndex length = CFStringGetLength(message.value);
    QString text(length, Qt::Uninitialized);
    CFStringGetCharacters(message.value, CFRangeMake(0, length), reinterpret_cast<UniChar *>(text.data()));
    return text;
}

class PlatformBackend final : public SecretStore::Backend
{
public:
    bool available() override { return true; }
    QString name() override { return QStringLiteral("macOS Keychain"); }

    QString read(const QString &account, bool *ok) override
    {
        CFHandle<CFMutableDictionaryRef> query(createQuery(account));
        CFDictionarySetValue(query.value, kSecReturnData, kCFBooleanTrue);
        CFDictionarySetValue(query.value, kSecMatchLimit, kSecMatchLimitOne);
        CFTypeRef result = nullptr;
        const OSStatus status = SecItemCopyMatching(query.value, &result);

        if (ok) {
            *ok = status == errSecSuccess || status == errSecItemNotFound;
        }

        if (status != errSecSuccess || !result) {
            return {};
        }

        CFHandle<CFDataRef> data(static_cast<CFDataRef>(result));
        return QString::fromUtf8(reinterpret_cast<const char *>(CFDataGetBytePtr(data.value)), CFDataGetLength(data.value));
    }

    bool write(const QString &account, const QString &secret, QString *error) override
    {
        const QByteArray bytes = secret.toUtf8();
        CFHandle<CFDataRef> data(CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(bytes.constData()), bytes.size()));
        CFHandle<CFMutableDictionaryRef> query(createQuery(account));
        CFHandle<CFMutableDictionaryRef> changes(CFDictionaryCreateMutable(
            kCFAllocatorDefault,
            0,
            &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks
        ));
        CFDictionarySetValue(changes.value, kSecValueData, data.value);
        OSStatus status = SecItemUpdate(query.value, changes.value);

        if (status == errSecItemNotFound) {
            CFDictionarySetValue(query.value, kSecValueData, data.value);
            CFDictionarySetValue(query.value, kSecAttrAccessible, kSecAttrAccessibleWhenUnlocked);
            status = SecItemAdd(query.value, nullptr);
        }

        if (status != errSecSuccess && error) {
            *error = statusMessage(status);
        }

        return status == errSecSuccess;
    }

    bool remove(const QString &account) override
    {
        CFHandle<CFMutableDictionaryRef> query(createQuery(account));
        const OSStatus status = SecItemDelete(query.value);
        return status == errSecSuccess || status == errSecItemNotFound;
    }
};
} // namespace

#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincred.h>

#include <string>

namespace
{
// Generic credentials named "Archivist/<account>", for the signed-in user
// only. Credential Manager encrypts them with the user's logon secret.
class PlatformBackend final : public SecretStore::Backend
{
public:
    bool available() override { return true; }
    QString name() override { return QStringLiteral("Windows Credential Manager"); }

    QString read(const QString &account, bool *ok) override
    {
        const std::wstring target = targetFor(account);
        PCREDENTIALW credential = nullptr;

        if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) {
            if (ok) {
                *ok = GetLastError() == ERROR_NOT_FOUND;
            }
            return {};
        }

        if (ok) {
            *ok = true;
        }

        const QString secret = QString::fromUtf8(reinterpret_cast<const char *>(credential->CredentialBlob),
                                                 static_cast<qsizetype>(credential->CredentialBlobSize));
        CredFree(credential);
        return secret;
    }

    bool write(const QString &account, const QString &secret, QString *error) override
    {
        std::wstring target = targetFor(account);
        std::wstring user = L"Archivist";
        QByteArray bytes = secret.toUtf8();
        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = target.data();
        credential.UserName = user.data();
        credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        const bool written = CredWriteW(&credential, 0);
        const DWORD code = written ? 0 : GetLastError();
        bytes.fill('\0');

        if (!written && error) {
            *error = QStringLiteral("Credential Manager error %1.").arg(code);
        }

        return written;
    }

    bool remove(const QString &account) override
    {
        const std::wstring target = targetFor(account);
        return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    }

private:
    static std::wstring targetFor(const QString &account)
    {
        return (QStringLiteral("Archivist/") + account).toStdWString();
    }
};
} // namespace

#elif defined(ARCHIVIST_HAVE_LIBSECRET)
// glib names a struct member `signals`, which Qt defines as a keyword.
#pragma push_macro("signals")
#undef signals
#include <libsecret/secret.h>
#pragma pop_macro("signals")

namespace
{
const SecretSchema *archivistSchema()
{
    static const SecretSchema schema = {
        "app.archivist.Secret",
        SECRET_SCHEMA_NONE,
        {
            {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &schema;
}

// The Secret Service (GNOME Keyring, KWallet, KeePassXC...) over D-Bus.
class PlatformBackend final : public SecretStore::Backend
{
public:
    bool available() override
    {
        // Asked once per run: whether a keyring answers on the session bus.
        if (m_available < 0) {
            GError *error = nullptr;
            gchar *probe = secret_password_lookup_sync(archivistSchema(), nullptr, &error, "account", "archivist-availability-probe", nullptr);
            m_available = error ? 0 : 1;
            secret_password_free(probe);
            g_clear_error(&error);
        }
        return m_available == 1;
    }

    QString name() override { return QStringLiteral("system keyring"); }

    QString read(const QString &account, bool *ok) override
    {
        GError *error = nullptr;
        const QByteArray name = account.toUtf8();
        gchar *secret = secret_password_lookup_sync(archivistSchema(), nullptr, &error, "account", name.constData(), nullptr);

        if (ok) {
            *ok = !error;
        }

        g_clear_error(&error);
        const QString value = secret ? QString::fromUtf8(secret) : QString();
        secret_password_free(secret);
        return value;
    }

    bool write(const QString &account, const QString &secret, QString *error) override
    {
        GError *failure = nullptr;
        const QByteArray name = account.toUtf8();
        QByteArray bytes = secret.toUtf8();
        const QByteArray label = QStringLiteral("Archivist: %1").arg(account).toUtf8();
        const gboolean stored = secret_password_store_sync(archivistSchema(), SECRET_COLLECTION_DEFAULT, label.constData(), bytes.constData(),
                                                           nullptr, &failure, "account", name.constData(), nullptr);
        bytes.fill('\0');

        if (!stored && error) {
            *error = failure && failure->message ? QString::fromUtf8(failure->message) : QStringLiteral("The keyring refused the key.");
        }

        g_clear_error(&failure);
        return stored;
    }

    bool remove(const QString &account) override
    {
        GError *error = nullptr;
        const QByteArray name = account.toUtf8();
        secret_password_clear_sync(archivistSchema(), nullptr, &error, "account", name.constData(), nullptr);
        const bool removed = !error;
        g_clear_error(&error);
        return removed;
    }

private:
    int m_available = -1;
};
} // namespace

#else

namespace
{
// Built without libsecret: nothing can be stored securely.
class PlatformBackend final : public SecretStore::Backend
{
public:
    bool available() override { return false; }
    QString name() override { return QStringLiteral("system keyring"); }
    QString read(const QString &, bool *ok) override
    {
        if (ok) {
            *ok = false;
        }
        return {};
    }
    bool write(const QString &, const QString &, QString *error) override
    {
        if (error) {
            *error = QStringLiteral("This build of Archivist has no system keyring support.");
        }
        return false;
    }
    bool remove(const QString &) override { return true; }
};
} // namespace

#endif

namespace
{
QMutex &storeMutex()
{
    static QMutex mutex;
    return mutex;
}

// Secrets chosen for this session only. Never written anywhere.
QHash<QString, QString> &sessionSecrets()
{
    static QHash<QString, QString> secrets;
    return secrets;
}

// What protected storage returned this run, so a chat doesn't ask the
// keyring (and maybe the person) for the key on every request.
QHash<QString, QString> &readCache()
{
    static QHash<QString, QString> cache;
    return cache;
}

std::unique_ptr<SecretStore::Backend> &testBackend()
{
    static std::unique_ptr<SecretStore::Backend> backend;
    return backend;
}

// The protected store in use, or nullptr in a test profile (which keeps
// secrets in its own settings file).
SecretStore::Backend *protectedStore()
{
    if (testBackend()) {
        return testBackend().get();
    }

    if (AppProfile::active()) {
        return nullptr;
    }

    static PlatformBackend platform;
    return &platform;
}

QString unavailableMessage()
{
    return QStringLiteral("No system keyring is available, so Archivist won't save the key in plain text. "
                          "Start your desktop's keyring (GNOME Keyring or KWallet), or use the key for this session only.");
}
} // namespace

namespace SecretStore
{
QString read(const QString &name)
{
    const QMutexLocker locker(&storeMutex());
    const QString account = AppProfile::secretAccount(name);

    if (sessionSecrets().contains(account)) {
        return sessionSecrets().value(account);
    }

    Backend *store = protectedStore();

    if (!store) {
        return settingsRead(account);
    }

    if (readCache().contains(account)) {
        return readCache().value(account);
    }

    bool asked = true;
    const QString secret = store->read(account, &asked);

    if (!secret.isEmpty()) {
        readCache().insert(account, secret);
        return secret;
    }

    // A copy an older build left in the settings file. Keep using it, and
    // move it into protected storage when that works: the old copy goes only
    // once the new one reads back.
    const QString legacy = settingsRead(account);

    if (legacy.isEmpty()) {
        return {};
    }

    if (!readOnly() && asked && store->available()) {
        QString error;
        bool verified = false;

        if (store->write(account, legacy, &error)) {
            bool readBack = true;
            verified = store->read(account, &readBack) == legacy;
        }

        if (verified) {
            settingsRemove(account);
        }
    }

    readCache().insert(account, legacy);
    return legacy;
}

bool write(const QString &name, const QString &secret, QString *error)
{
    const QMutexLocker locker(&storeMutex());
    if (readOnly()) {
        if (error) {
            *error = QStringLiteral("This process may only read saved keys.");
        }
        return false;
    }
    const QString account = AppProfile::secretAccount(name);
    Backend *store = protectedStore();

    if (!store) {
        return settingsWrite(account, secret, error);
    }

    if (!store->available()) {
        if (error) {
            *error = unavailableMessage();
        }
        return false;
    }

    if (!store->write(account, secret, error)) {
        return false;
    }

    bool asked = true;

    if (store->read(account, &asked) != secret) {
        if (error) {
            *error = QStringLiteral("The %1 did not return the saved key.").arg(store->name());
        }
        // Whatever the store holds now is what a restart would see.
        readCache().remove(account);
        return false;
    }

    readCache().insert(account, secret);
    sessionSecrets().remove(account);
    // An older plain copy is now redundant.
    settingsRemove(account);
    return true;
}

void setReadOnly()
{
    const QMutexLocker locker(&storeMutex());
    readOnly() = true;
}

void clearReadOnlyForTesting()
{
    const QMutexLocker locker(&storeMutex());
    readOnly() = false;
}

void remove(const QString &name)
{
    const QMutexLocker locker(&storeMutex());
    if (readOnly()) {
        return;
    }
    const QString account = AppProfile::secretAccount(name);
    sessionSecrets().remove(account);
    readCache().remove(account);

    if (Backend *store = protectedStore()) {
        store->remove(account);
    }

    settingsRemove(account);
}

QString locationName()
{
    const QMutexLocker locker(&storeMutex());
    Backend *store = protectedStore();
    return store ? store->name() : QStringLiteral("test profile settings");
}

bool persistentAvailable()
{
    const QMutexLocker locker(&storeMutex());
    Backend *store = protectedStore();
    return !store || store->available();
}

QString readProviderKey(const QString &databasePath, const QString &name, QString *problem)
{
    const QString account = AppProfile::secretAccount(name);
    {
        const QMutexLocker locker(&storeMutex());
        if (sessionSecrets().contains(account)) {
            return sessionSecrets().value(account);
        }
    }
    // The vault is keyed by the profile's own database, so it files keys
    // under their plain name.
    const CredentialVault::ReadResult stored = CredentialVault::read(databasePath, name);
    // A vault that doesn't exist yet holds nothing; that is no problem.
    if (problem) {
        *problem = stored.status == CredentialVault::Status::Unavailable ? QString() : stored.error;
    }
    return stored.ok() ? stored.secret : QString();
}

bool writeProviderKey(const QString &databasePath, const QString &name, const QString &secret, QString *error)
{
    const QMutexLocker locker(&storeMutex());
    if (readOnly()) {
        if (error) {
            *error = QStringLiteral("This process may only read saved keys.");
        }
        return false;
    }
    if (!CredentialVault::write(databasePath, name, secret, error)) {
        return false;
    }
    const QString account = AppProfile::secretAccount(name);
    sessionSecrets().remove(account);
    // Only now that the vault holds the key: a plain copy an older build
    // (or an older test profile) left in the settings file is obsolete.
    settingsRemove(account);
    return true;
}

bool removeProviderKey(const QString &databasePath, const QString &name, QString *error)
{
    const QMutexLocker locker(&storeMutex());
    if (readOnly()) {
        if (error) {
            *error = QStringLiteral("This process may only read saved keys.");
        }
        return false;
    }
    const QString account = AppProfile::secretAccount(name);
    sessionSecrets().remove(account);
    settingsRemove(account);
    return CredentialVault::remove(databasePath, name, error);
}

QString providerKeyLocationName()
{
    return CredentialVault::locationName();
}

void setSessionSecret(const QString &name, const QString &secret)
{
    const QMutexLocker locker(&storeMutex());
    const QString account = AppProfile::secretAccount(name);

    if (secret.isEmpty()) {
        sessionSecrets().remove(account);
    } else {
        sessionSecrets().insert(account, secret);
    }
}

bool hasSessionSecret(const QString &name)
{
    const QMutexLocker locker(&storeMutex());
    const QString account = AppProfile::secretAccount(name);
    return sessionSecrets().contains(account);
}

void setBackendForTesting(std::unique_ptr<Backend> backend)
{
    const QMutexLocker locker(&storeMutex());
    testBackend() = std::move(backend);
    readCache().clear();
}
} // namespace SecretStore
