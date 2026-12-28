#pragma once

#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <functional>

// Which profile a packaged Archivist installation may open (Forge,
// forge/FORGE.md#installation-identity).
//
// Archivist Forge installs each build in its own folder and writes an
// identity file beside the app:
//
//   <installation>/archivist-installation.json
//   <installation>/app/            the install prefix (the verified artifact)
//
// The file names the installation's channel (stable, preview or
// experimental) and its profile: "system" (the operating system's own
// Archivist folder, Stable only) or a directory of its own. It is read
// once at startup, before anything resolves a profile, a database or a
// runtime folder, and turned into the same environment variables a person
// would set by hand (ARCHIVIST_PROFILE_DIR, ARCHIVIST_OBSERVATORY_DIR).
//
// Fail-safe rules, deterministic and independent of how the app was
// started (from Forge, a shortcut, a terminal or a file manager):
//   - An identity file that exists but is unreadable or invalid refuses.
//   - Preview and Experimental always run in their own profile. They never
//     fall back to the system profile, never take ARCHIVIST_DB_PATH,
//     ARCHIVIST_RUNTIME_DIR or ARCHIVIST_MCP_CONFIG from outside that
//     profile, and never inherit provider credentials from the environment.
//   - A build compiled with ARCHIVIST_INSTALLATION_GUARD (every build Forge
//     makes) refuses to start without an identity file unless a disposable
//     test profile (ARCHIVIST_PROFILE_DIR) was given, so a candidate copied
//     or launched from its build folder can't open the person's own data.
//   - A profile Forge is upgrading carries forge-maintenance.json; while the
//     Forge process named there is alive, no guarded build opens it.
// Ordinary development builds (no guard, no identity file) are unchanged.
namespace InstallationIdentity
{
enum class Outcome {
    Unmanaged, // no identity file, no guard: nothing changes
    Applied,   // identity applied (or a test profile accepted)
    Refused,   // the app must not start; `message` says why
};

struct Decision
{
    Outcome outcome = Outcome::Unmanaged;
    QString identityFile;
    QString installationId;
    QString channel;
    QString profileMode; // "system", "directory" or "test-profile"
    QString profileDirectory;
    QString message;
    // Environment changes to apply, in order: name -> value (empty = unset).
    QList<QPair<QString, QString>> environment;
    QStringList removedVariables;

    [[nodiscard]] QJsonObject toJson() const;
};

struct Inputs
{
    bool guardCompiled = false;
    bool inspectionOnly = false;
    bool upgradeDatabase = false;
    QString identityFile;      // where the file would be
    bool identityExists = false;
    QByteArray identityBytes;  // its contents when it exists
    QProcessEnvironment environment;
    // QStandardPaths::AppDataLocation: the system profile's folder.
    QString systemDataDirectory;
    // Whether the Forge process that wrote a maintenance marker is alive.
    std::function<bool(qint64 pid)> processAlive;
};

// Where the identity file sits for an app whose executable is in
// `applicationDirectory` (macOS: inside X.app/Contents/MacOS).
[[nodiscard]] QString identityPathFor(const QString &applicationDirectory);

// Pure decision, for tests: reads nothing but `inputs`.
[[nodiscard]] Decision decide(const Inputs &inputs);

// True when this binary was compiled with ARCHIVIST_INSTALLATION_GUARD.
[[nodiscard]] bool guardCompiled();

// Reads the identity file beside the running app, decides, applies the
// environment changes to this process and returns the decision. Call once,
// after QCoreApplication exists and before LocalProfiles or anything else
// reads a profile, database or runtime location.
Decision applyAtStartup();

// The decision applyAtStartup() made in this process.
[[nodiscard]] const Decision &current();

// The file name of the maintenance marker Forge writes into a profile.
inline constexpr const char *maintenanceMarker = "forge-maintenance.json";
// Set by Forge on the one process it runs while it holds the marker (the
// migration of the profile it is upgrading): the marker's operation id.
inline constexpr char maintenanceVariable[] = "ARCHIVIST_FORGE_MAINTENANCE";
} // namespace InstallationIdentity
