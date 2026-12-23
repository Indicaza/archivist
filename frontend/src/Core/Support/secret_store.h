#pragma once

#include <QString>

#include <memory>

// Small secrets such as API keys, kept in the operating system's protected
// storage:
//
//   macOS    the login Keychain (service "Archivist")
//   Windows  Credential Manager (generic credentials "Archivist/<account>")
//   Linux    the Secret Service (GNOME Keyring, KWallet...) through
//            libsecret, when the build found libsecret and a keyring runs
//
// When protected storage isn't available nothing is written in plain text:
// write() fails and the caller may offer setSessionSecret(), which keeps the
// secret in memory until the app quits.
//
// Older builds kept secrets unencrypted in the app's settings
// ("secrets/<account>"). read() still finds such a copy, and moves it into
// protected storage when it can: the new copy is written and read back
// before the old one is removed.
//
// Each local profile has its own secrets (AppProfile::secretAccount): the
// default profile files them under the account name as it always did, any
// other profile under "profile/<id>/<account>", so one profile never reads
// another's keys or sign-in.
//
// In a disposable test profile (ARCHIVIST_PROFILE_DIR) secrets always go to
// the profile's settings file and never reach the OS stores.
// OPENAI_API_KEY in the environment needs no storage at all (see
// AIProvider::openAIConfig).
namespace SecretStore
{
[[nodiscard]] QString read(const QString &account);
// Returns false and sets `error` when the secret could not be saved. The
// previous secret, if any, is unchanged then.
bool write(const QString &account, const QString &secret, QString *error = nullptr);
// Removes every copy: session, protected storage and any older plain copy.
void remove(const QString &account);
// Where saved secrets go, for messages: "macOS Keychain", "Windows
// Credential Manager", "system keyring", or "test profile settings".
[[nodiscard]] QString locationName();
// False when write() can't persist anything (no keyring on Linux).
[[nodiscard]] bool persistentAvailable();

// Session-only use: kept in this process's memory, never written. Wins over
// a stored copy until the app quits or remove() is called.
void setSessionSecret(const QString &account, const QString &secret);
[[nodiscard]] bool hasSessionSecret(const QString &account);

// For a tool that borrows the person's saved keys without being the app
// (archivist-harness): from now on this process can only read. write() and
// remove() refuse, and read() uses an older plain copy where it is instead
// of moving it. Can't be undone.
void setReadOnly();

// Tests replace the OS store with a fake so they never touch the person's
// own credentials. Outside a test nothing calls this.
class Backend
{
public:
    virtual ~Backend() = default;
    [[nodiscard]] virtual bool available() = 0;
    [[nodiscard]] virtual QString name() = 0;
    // Sets `ok` false when the store couldn't be asked (as opposed to
    // having no such secret).
    virtual QString read(const QString &account, bool *ok) = 0;
    virtual bool write(const QString &account, const QString &secret, QString *error) = 0;
    virtual bool remove(const QString &account) = 0;
};
void setBackendForTesting(std::unique_ptr<Backend> backend);
void clearReadOnlyForTesting();
}
