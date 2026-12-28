#pragma once

// Installing a packaged build, the manifest that describes it, the identity
// that pins its profile, launching and stopping it, and the desktop
// shortcut for Stable (FORGE.md#installations).

#include "forge_records.h"

namespace Forge
{
// Where the executable sits inside an installation folder.
[[nodiscard]] QString executableRelativePath();
[[nodiscard]] Error checkProfileOwner(const Home &home, const QString &profile, bool claim = false);
// The installation identity Archivist reads at startup
// (frontend/src/Core/Support/installation_identity.h).
[[nodiscard]] QJsonObject identityFor(const Installation &installation);
inline const QString identityFileName = QStringLiteral("archivist-installation.json");
inline const QString manifestFileName = QStringLiteral("manifest.json");

// Moves a staged installation (<staging>/app holding the artifact) into
// installs/<id>, writes its manifest and identity, hashes the artifact and
// records it. The folder becomes read-only to Forge from here on.
struct InstallRequest
{
    QString stagingDirectory; // contains app/
    QString channel;
    QString label;
    QString buildOperation;
    QString promotedFrom;
    QJsonObject manifest;     // filled in further here (artifact, installation)
    QString profileMode;      // empty: the channel's default
    QString profilePath;
    QString id;               // empty: minted
};
Result<Installation> install(const Home &home, const InstallRequest &request, const Settings &settings);

// Re-hashes the artifact and compares it with the record and the manifest.
// Empty when intact; otherwise what changed.
QString checkIntegrity(const Home &home, const Installation &installation);

// Runtime state, read from the processes actually running the
// installation's executable (so a launch from a shortcut is seen too).
struct RuntimeState
{
    QList<qint64> pids;
    QString launchedAt;       // from Forge's own launch record, when it launched it
    [[nodiscard]] bool running() const { return !pids.isEmpty(); }
    [[nodiscard]] QJsonObject toJson() const;
};
RuntimeState runtimeState(const Home &home, const Installation &installation);

struct LaunchResult
{
    qint64 pid = 0;
    QStringList removedVariables;
    QJsonObject installationInfo; // what the app said about its identity
};
// Starts the app detached (it outlives Forge) with a scrubbed environment,
// after checking its integrity and asking it, without opening anything,
// which profile it would use (--installation-info).
Result<LaunchResult> launch(const Home &home, Installation installation, const Registry &registry);
// Asks every process of the installation to quit, then ends it.
Error stop(const Home &home, const Installation &installation, int graceMs = 10000);

// `<executable> --installation-info`: the app's own account of its build
// schema and profile resolution, with the same scrubbed environment a
// launch gets. Extra variables (a test profile) can be added.
Result<QJsonObject> installationInfo(const Installation &installation, const Home &home, const QProcessEnvironment &extra = {});

// The desktop entry for the current Stable installation (macOS: an alias in
// ~/Applications; Linux: a .desktop file; Windows: a Start menu and desktop
// shortcut). Rewritten when Stable changes.
Error updateStableShortcut(const Home &home, const Installation *stable);
} // namespace Forge
