#include "Core/Domains/Identity/local_profiles.h"

#include "Core/Support/app_profile.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>

#include <utility>

namespace
{
constexpr int registryVersion = 1;

LocalProfile defaultProfile()
{
    LocalProfile profile;
    profile.id = LocalProfiles::defaultId();
    profile.name = QStringLiteral("Local profile");
    return profile;
}
} // namespace

QVariantMap LocalProfile::toMap() const
{
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("createdAt"), createdAt},
        {QStringLiteral("accountEnvironment"), accountEnvironment},
        {QStringLiteral("accountId"), accountId},
        {QStringLiteral("hasAccount"), hasAccount()},
    };
}

LocalProfiles::LocalProfiles(QString root)
    : m_root(QDir::cleanPath(std::move(root))), m_activeId(defaultId()), m_profiles({defaultProfile()})
{
}

QString LocalProfiles::defaultId()
{
    return QStringLiteral("default");
}

bool LocalProfiles::validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

QString LocalProfiles::filePath() const
{
    return QDir(m_root).filePath(QStringLiteral("profiles.json"));
}

QString LocalProfiles::directoryFor(const QString &id) const
{
    if (id == defaultId() || !validId(id)) {
        return {};
    }
    return QDir(m_root).filePath(QStringLiteral("profiles/") + id);
}

bool LocalProfiles::load(QString *error)
{
    m_activeId = defaultId();
    m_profiles = {defaultProfile()};

    QFile file(filePath());
    if (!file.exists()) {
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("The profile list %1 could not be read.").arg(QDir::toNativeSeparators(filePath()));
        }
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) {
            *error = QStringLiteral("The profile list %1 is damaged.").arg(QDir::toNativeSeparators(filePath()));
        }
        return false;
    }

    const QJsonObject root = document.object();
    QList<LocalProfile> loaded = {defaultProfile()};
    QStringList accounts;
    for (const QJsonValue &value : root.value(QStringLiteral("profiles")).toArray()) {
        const QJsonObject entry = value.toObject();
        LocalProfile profile;
        profile.id = entry.value(QStringLiteral("id")).toString();
        if (!validId(profile.id)) {
            continue;
        }
        profile.name = entry.value(QStringLiteral("name")).toString().trimmed();
        profile.createdAt = entry.value(QStringLiteral("createdAt")).toString();
        const QJsonObject account = entry.value(QStringLiteral("account")).toObject();
        profile.accountEnvironment = account.value(QStringLiteral("environment")).toString();
        profile.accountId = account.value(QStringLiteral("id")).toString();
        if (profile.accountId.isEmpty() != profile.accountEnvironment.isEmpty()) {
            profile.accountId.clear();
            profile.accountEnvironment.clear();
        }
        // One profile per account: a second claim on the same account is
        // dropped rather than guessed between.
        const QString accountKey = profile.accountEnvironment + QLatin1Char('\n') + profile.accountId;
        if (profile.hasAccount()) {
            if (accounts.contains(accountKey)) {
                profile.accountId.clear();
                profile.accountEnvironment.clear();
            } else {
                accounts.append(accountKey);
            }
        }
        if (profile.id == defaultId()) {
            if (!profile.name.isEmpty()) {
                loaded[0].name = profile.name;
            }
            loaded[0].createdAt = profile.createdAt;
            loaded[0].accountEnvironment = profile.accountEnvironment;
            loaded[0].accountId = profile.accountId;
            continue;
        }
        bool duplicate = false;
        for (const LocalProfile &existing : std::as_const(loaded)) {
            duplicate = duplicate || existing.id == profile.id;
        }
        if (duplicate) {
            continue;
        }
        if (profile.name.isEmpty()) {
            profile.name = profile.id;
        }
        loaded.append(profile);
    }
    m_profiles = loaded;
    const QString active = root.value(QStringLiteral("activeProfileId")).toString();
    m_activeId = find(active) ? active : defaultId();
    return true;
}

bool LocalProfiles::save(QString *error) const
{
    QJsonArray profiles;
    for (const LocalProfile &profile : m_profiles) {
        QJsonObject entry{
            {QStringLiteral("id"), profile.id},
            {QStringLiteral("name"), profile.name},
            {QStringLiteral("createdAt"), profile.createdAt},
        };
        if (profile.hasAccount()) {
            entry.insert(QStringLiteral("account"), QJsonObject{
                {QStringLiteral("environment"), profile.accountEnvironment},
                {QStringLiteral("id"), profile.accountId},
            });
        }
        profiles.append(entry);
    }
    const QJsonObject root{
        {QStringLiteral("version"), registryVersion},
        {QStringLiteral("activeProfileId"), m_activeId},
        {QStringLiteral("profiles"), profiles},
    };

    if (!QDir().mkpath(m_root)) {
        if (error) {
            *error = QStringLiteral("The folder %1 could not be created.").arg(QDir::toNativeSeparators(m_root));
        }
        return false;
    }
    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0 || !file.commit()) {
        if (error) {
            *error = QStringLiteral("The profile list %1 could not be saved.").arg(QDir::toNativeSeparators(filePath()));
        }
        return false;
    }
    return true;
}

std::optional<LocalProfile> LocalProfiles::find(const QString &id) const
{
    for (const LocalProfile &profile : m_profiles) {
        if (profile.id == id) {
            return profile;
        }
    }
    return std::nullopt;
}

std::optional<LocalProfile> LocalProfiles::forAccount(const QString &environment, const QString &accountId) const
{
    if (accountId.isEmpty()) {
        return std::nullopt;
    }
    for (const LocalProfile &profile : m_profiles) {
        if (profile.accountId == accountId && profile.accountEnvironment == environment) {
            return profile;
        }
    }
    return std::nullopt;
}

bool LocalProfiles::setActive(const QString &id, QString *error)
{
    if (!find(id)) {
        if (error) {
            *error = QStringLiteral("There is no local profile %1.").arg(id);
        }
        return false;
    }
    m_activeId = id;
    return true;
}

std::optional<LocalProfile> LocalProfiles::create(const QString &name, QString *error)
{
    LocalProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    profile.name = name.trimmed().isEmpty() ? QStringLiteral("Profile %1").arg(m_profiles.size() + 1) : name.trimmed();
    profile.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    if (!QDir().mkpath(directoryFor(profile.id))) {
        if (error) {
            *error = QStringLiteral("The folder for the new profile could not be created.");
        }
        return std::nullopt;
    }
    m_profiles.append(profile);
    return profile;
}

bool LocalProfiles::associate(const QString &profileId, const QString &environment, const QString &accountId, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) {
            *error = message;
        }
        return false;
    };
    if (accountId.isEmpty() || environment.isEmpty()) {
        return fail(QStringLiteral("No account to associate."));
    }
    const std::optional<LocalProfile> owner = forAccount(environment, accountId);
    if (owner && owner->id != profileId) {
        return fail(QStringLiteral("This account already has the local profile \"%1\".").arg(owner->name));
    }
    for (LocalProfile &profile : m_profiles) {
        if (profile.id != profileId) {
            continue;
        }
        if (profile.hasAccount() && (profile.accountId != accountId || profile.accountEnvironment != environment)) {
            return fail(QStringLiteral("The profile \"%1\" belongs to another account.").arg(profile.name));
        }
        profile.accountEnvironment = environment;
        profile.accountId = accountId;
        return true;
    }
    return fail(QStringLiteral("There is no local profile %1.").arg(profileId));
}

bool LocalProfiles::selectActiveAtStartup(QString *error)
{
    LocalProfiles registry(AppProfile::profilesRoot());
    const bool loaded = registry.load(error);
    const QString id = registry.activeId();
    const QString directory = registry.directoryFor(id);
    if (!directory.isEmpty() && !QDir().mkpath(directory)) {
        if (error) {
            *error = QStringLiteral("The folder of the local profile %1 could not be created.").arg(id);
        }
        AppProfile::selectLocalProfile(QString(), QString());
        return false;
    }
    AppProfile::selectLocalProfile(id, directory);
    return loaded;
}
