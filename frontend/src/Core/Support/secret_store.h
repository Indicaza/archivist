#pragma once

#include <QString>

// Small secrets such as API keys. On macOS they live in the login Keychain
// (service "Archivist"). Elsewhere they are stored unencrypted in the app's
// settings: the registry under the user's own key on Windows, and on Linux a
// settings file limited to its owner (0600). In a disposable test profile
// (ARCHIVIST_PROFILE_DIR) they always go to the profile's settings file,
// never the Keychain. OPENAI_API_KEY in the environment needs no storage at
// all (see AIProvider::openAIConfig).
namespace SecretStore
{
[[nodiscard]] QString read(const QString &account);
// Returns false and sets `error` when the secret could not be saved.
bool write(const QString &account, const QString &secret, QString *error = nullptr);
void remove(const QString &account);
// Where saved secrets go, for messages: "macOS Keychain", the settings
// location with "unencrypted" spelled out, or "test profile settings".
[[nodiscard]] QString locationName();
}
