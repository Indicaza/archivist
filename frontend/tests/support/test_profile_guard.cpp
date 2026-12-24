// Linked into every native test that uses the core. Before any test runs it
// puts the process in a disposable profile, so nothing reaches the person's
// own Keychain, Credential Manager, keyring, settings or AI key:
//
// - ARCHIVIST_PROFILE_DIR points at a temporary folder (SecretStore then
//   keeps OS-store secrets in that profile's settings file, never the OS
//   store; API keys always go to the vault in the test's own database);
// - QSettings write inside that folder;
// - OPENAI_API_KEY and OPENAI_BASE_URL from the developer's shell are
//   dropped, so a test only ever talks to the fake server it starts.
//
// A test that needs its own profile still sets ARCHIVIST_PROFILE_DIR itself.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEnvironmentVariables>

#include <cstdio>
#include <cstdlib>

namespace
{
void isolateTestProcess()
{
    qunsetenv("OPENAI_API_KEY");
    qunsetenv("OPENAI_BASE_URL");
    QStandardPaths::setTestModeEnabled(true);

    if (!qEnvironmentVariableIsEmpty("ARCHIVIST_PROFILE_DIR")) {
        return;
    }

    static QTemporaryDir profile;
    if (!profile.isValid()) {
        std::fputs("test-profile-guard: no temporary folder for a disposable profile; refusing to run.\n", stderr);
        std::exit(1);
    }

    qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(profile.path()));
    // Only QSettings here: AppProfile::isolateSettings() also pins the QML
    // and pipeline caches, which a test that makes its own profile expects
    // to set itself.
    const QString settings = QDir(profile.path()).filePath(QStringLiteral("settings"));
    if (!QDir().mkpath(settings)) {
        std::fputs("test-profile-guard: could not make a settings folder; refusing to run.\n", stderr);
        std::exit(1);
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings);
}
} // namespace

Q_COREAPP_STARTUP_FUNCTION(isolateTestProcess)
