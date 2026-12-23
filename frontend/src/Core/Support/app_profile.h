#pragma once

#include <QString>

// A disposable application profile, for test runs (the Observatory UI Lab).
//
// When ARCHIVIST_PROFILE_DIR names a directory, everything Archivist keeps
// for the person lives under it instead: the database, QSettings (as an INI
// file), unsaved-edit recovery, imported themes and caches (document
// previews, the QML disk cache). Without it nothing
// changes. Isolation never falls back to the real profile: an unusable
// directory is reported, and the UI Lab refuses to run.
namespace AppProfile
{
// The profile directory, or empty when no test profile was asked for.
[[nodiscard]] QString directory();
[[nodiscard]] bool active();
// Where per-user app data goes: the selected local profile's folder, else
// the test profile, else the platform's AppDataLocation.
[[nodiscard]] QString dataLocation();
// Where per-user caches go: <local profile>/cache, else <test profile>/cache,
// else the platform's CacheLocation.
[[nodiscard]] QString cacheLocation();
// Points QSettings() at <profile>/settings (the selected local profile's
// folder when there is one) and, in a test profile, the QML disk cache at
// <profile>/cache/qml (unless QML_DISK_CACHE_PATH is already set). Call once, right after the
// application's name and organization are set and before any QSettings is
// made. Returns false when the profile directory can't be created.
bool isolateSettings();
// Where logs, PID files and traces go (M1 7e), the same rule as
// scripts/runtime-paths.mjs: ARCHIVIST_RUNTIME_DIR, else <profile>/runtime,
// else the checkout's runtime/ folder in a development build, else
// <AppDataLocation>/runtime.
[[nodiscard]] QString runtimeLocation();
// True when `path` is inside the profile directory.
[[nodiscard]] bool contains(const QString &path);

// Local profiles (see Core/Domains/Identity/local_profiles.h). A person can
// keep several on one computer, one per account or none; each has its own
// database, settings, caches, recovery files and saved secrets. The
// "default" profile is the one Archivist always had and keeps its existing
// locations, so nothing moves. Any other profile lives in its own folder,
// <profilesRoot>/profiles/<id>, and is chosen once at startup: switching
// profiles restarts the app, so no data from one is ever loaded in the other.
//
// Where the registry of profiles lives: the test profile when one is
// active, else the platform's AppDataLocation.
[[nodiscard]] QString profilesRoot();
// Chooses this run's local profile. Call before isolateSettings() and before
// anything opens the database. An empty directory or the id "default"
// selects the default profile.
void selectLocalProfile(const QString &id, const QString &directory);
// "default" unless another profile was selected.
[[nodiscard]] QString localProfileId();
// The selected profile's folder, or empty for the default profile.
[[nodiscard]] QString localProfileDirectory();
// The name SecretStore files `account` under for this run's profile: the
// account itself in the default profile (so existing keys stay where they
// are), "profile/<id>/<account>" in any other.
[[nodiscard]] QString secretAccount(const QString &account);
} // namespace AppProfile
