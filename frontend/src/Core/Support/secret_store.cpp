#include "secret_store.h"

#include "Core/Support/app_profile.h"

#include <QFile>
#include <QFileInfo>
#include <QSettings>

namespace
{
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

// The app's settings file: where secrets live off macOS, and in a disposable
// test profile (ARCHIVIST_PROFILE_DIR) everywhere, so a test run never reads
// or changes the person's own Keychain items.
QString settingsRead(const QString &account)
{
    const QSettings settings;
    const QString secret = settings.value(QStringLiteral("secrets/") + account).toString();

    // Older builds left the file readable by everyone.
    if (!secret.isEmpty()) {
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
const QString service = QStringLiteral("Archivist");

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
    CFHandle<CFStringRef> serviceName(createString(service));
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
}

namespace SecretStore
{
QString read(const QString &account)
{
    if (AppProfile::active()) {
        return settingsRead(account);
    }

    CFHandle<CFMutableDictionaryRef> query(createQuery(account));
    CFDictionarySetValue(query.value, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query.value, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = nullptr;

    if (SecItemCopyMatching(query.value, &result) != errSecSuccess || !result) {
        return {};
    }

    CFHandle<CFDataRef> data(static_cast<CFDataRef>(result));
    return QString::fromUtf8(reinterpret_cast<const char *>(CFDataGetBytePtr(data.value)), CFDataGetLength(data.value));
}

bool write(const QString &account, const QString &secret, QString *error)
{
    if (AppProfile::active()) {
        return settingsWrite(account, secret, error);
    }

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

void remove(const QString &account)
{
    if (AppProfile::active()) {
        settingsRemove(account);
        return;
    }

    CFHandle<CFMutableDictionaryRef> query(createQuery(account));
    SecItemDelete(query.value);
}

QString locationName()
{
    return AppProfile::active() ? QStringLiteral("test profile settings") : QStringLiteral("macOS Keychain");
}
}

#else

namespace SecretStore
{
QString read(const QString &account)
{
    return settingsRead(account);
}

bool write(const QString &account, const QString &secret, QString *error)
{
    return settingsWrite(account, secret, error);
}

void remove(const QString &account)
{
    settingsRemove(account);
}

QString locationName()
{
    if (AppProfile::active()) {
        return QStringLiteral("test profile settings");
    }
#if defined(Q_OS_WIN)
    return QStringLiteral("Windows registry (unencrypted, your account only)");
#else
    return QStringLiteral("app settings file (unencrypted, readable only by you)");
#endif
}
}

#endif
