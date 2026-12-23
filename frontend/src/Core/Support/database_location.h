#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

// Which archivist.db the app opens, and why (M1 7f).
//
// First match wins:
//   1. ARCHIVIST_DB_PATH                         source "environment"
//   2. <local profile>/archivist.db, when a profile other than the default
//      one was chosen (AppProfile::selectLocalProfile)
//                                                 source "local-profile"
//   3. <ARCHIVIST_PROFILE_DIR>/archivist.db       source "profile"
//   4. <checkout>/backend/data/archivist.db, only in a development build
//      (ARCHIVIST_USE_REPOSITORY_PATHS) and only when the file already
//      exists                                     source "repository"
//   5. <AppDataLocation>/archivist.db             source "app-data"
//
// A local or test profile never falls through to 4 or 5. The rule never moves,
// copies or deletes a database, and never copies secrets; when another
// Archivist database sits where the rule didn't look first, `notice` says
// so instead of switching silently.
//
// The OpenAI key and base URL may also come from `envFile`: the file `.env`
// one folder above the database's folder (backend/.env for the repository
// database). That lookup predates this rule and is kept as it was.
struct DatabaseLocation
{
    QString path;
    QString source;
    QString envFile;
    // Archivist databases that exist but are not used.
    QStringList unused;
    // Empty unless something about the choice deserves a look.
    QString notice;

    [[nodiscard]] QVariantMap toMap() const;
};

// Everything the rule depends on, so tests can supply fixtures.
struct DatabaseLocationInputs
{
    QString explicitPath;      // ARCHIVIST_DB_PATH
    QString localProfileDirectory; // AppProfile::localProfileDirectory()
    QString profileDirectory;  // ARCHIVIST_PROFILE_DIR, cleaned
    QString repositoryRoot;    // empty outside a development build
    QString appDataDirectory;  // QStandardPaths::AppDataLocation
};

namespace DatabaseLocations
{
[[nodiscard]] DatabaseLocationInputs current();
[[nodiscard]] DatabaseLocation resolve(const DatabaseLocationInputs &inputs);
// The .env file read beside a database (see above).
[[nodiscard]] QString envFileFor(const QString &databasePath);
} // namespace DatabaseLocations
