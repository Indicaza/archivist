#pragma once

#include <QList>
#include <QString>
#include <QVariantMap>

#include <optional>

// The local profiles on this computer and which one is active (see
// IDENTITY.md). A local profile owns the person's data: database, settings,
// caches, recovery files and secrets. An account is only an identity that a
// profile may be associated with: at most one account per profile and one
// profile per account, so signing in as someone else can never open another
// person's data.
//
// The registry is <AppProfile::profilesRoot()>/profiles.json. Without that
// file there is one profile, "default", which uses the locations Archivist
// always used; associating it with an account moves and deletes nothing.
struct LocalProfile
{
    QString id;
    QString name;
    QString createdAt;
    // The associated account, empty for a local-only profile. The
    // environment ("production", "development", "simulated") keeps accounts
    // from different Auth0 tenants apart.
    QString accountEnvironment;
    QString accountId;

    [[nodiscard]] bool hasAccount() const { return !accountId.isEmpty(); }
    [[nodiscard]] QVariantMap toMap() const;
};

class LocalProfiles
{
public:
    explicit LocalProfiles(QString root);

    static QString defaultId();
    // Lowercase letters, digits and dashes: safe as a folder name.
    static bool validId(const QString &id);

    // A missing file is not an error: there is just the default profile. An
    // unreadable or malformed file is reported and leaves the default
    // profile active, so a damaged registry never opens the wrong data.
    bool load(QString *error = nullptr);
    // Written atomically.
    bool save(QString *error = nullptr) const;

    [[nodiscard]] QString root() const { return m_root; }
    [[nodiscard]] QString filePath() const;
    [[nodiscard]] QList<LocalProfile> profiles() const { return m_profiles; }
    [[nodiscard]] std::optional<LocalProfile> find(const QString &id) const;
    [[nodiscard]] std::optional<LocalProfile> forAccount(const QString &environment, const QString &accountId) const;
    [[nodiscard]] QString activeId() const { return m_activeId; }
    // The folder a profile keeps its data in. Empty for the default profile,
    // which uses the usual locations (AppProfile).
    [[nodiscard]] QString directoryFor(const QString &id) const;

    bool setActive(const QString &id, QString *error = nullptr);
    // A new, empty, local-only profile. Its folder is created.
    std::optional<LocalProfile> create(const QString &name, QString *error = nullptr);
    // Fails when the profile already belongs to another account, or the
    // account already has another profile.
    bool associate(const QString &profileId, const QString &environment, const QString &accountId, QString *error = nullptr);

    // Reads the registry under AppProfile::profilesRoot() and selects its
    // active profile for this run (AppProfile::selectLocalProfile). Call at
    // startup, before settings are isolated and the database is opened.
    static bool selectActiveAtStartup(QString *error = nullptr);

private:
    QString m_root;
    QString m_activeId;
    QList<LocalProfile> m_profiles;
};
