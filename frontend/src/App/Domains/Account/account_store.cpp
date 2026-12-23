#include "App/Domains/Account/account_store.h"

#include "Core/Support/secret_store.h"

#include <QSettings>

namespace
{
const QString identityKey = QStringLiteral("account/identity");
} // namespace

AccountStore::AccountStore(std::unique_ptr<AuthBackend> backend, QString profilesRoot, QString profileId, QSettings *settings,
                           QObject *parent)
    : QObject(parent), m_backend(std::move(backend)), m_registry(std::move(profilesRoot)), m_profileId(std::move(profileId)),
      m_settings(settings)
{
    QString error;
    if (!m_registry.load(&error)) {
        m_message = error;
    }
    if (!m_registry.find(m_profileId)) {
        m_profileId = LocalProfiles::defaultId();
    }

    connect(m_backend.get(), &AuthBackend::browserRequested, this, [this](const QUrl &url) {
        if (m_openUrl) {
            m_openUrl(url);
        }
    });
    connect(m_backend.get(), &AuthBackend::signedIn, this, &AccountStore::handleSignedIn);
    connect(m_backend.get(), &AuthBackend::signInFailed, this, &AccountStore::handleSignInFailed);
    connect(m_backend.get(), &AuthBackend::refreshed, this, &AccountStore::handleRefreshed);
    connect(m_backend.get(), &AuthBackend::refreshFailed, this, &AccountStore::handleRefreshFailed);
    connect(m_backend.get(), &AuthBackend::linked, this, [this]() {
        m_linkAccessToken.clear();
        m_flow = Flow::None;
        setState(QStringLiteral("signed-in"), QStringLiteral("Linked. Either sign-in method now opens this Archivist account."));
    });
    connect(m_backend.get(), &AuthBackend::linkFailed, this, [this](const QString &error) {
        m_linkAccessToken.clear();
        m_flow = Flow::None;
        setState(QStringLiteral("signed-in"), QStringLiteral("The sign-ins weren't linked: %1").arg(error));
    });

    // What this profile was left as.
    const std::optional<LocalProfile> profile = currentProfile();
    if (profile && profile->hasAccount()) {
        const AccountIdentity cached = loadIdentity();
        if (cached.accountId == profile->accountId) {
            m_identity = cached;
        }
        const bool sameTenant = profile->accountEnvironment == m_backend->environment();
        const bool hasSession = sameTenant && !SecretStore::read(refreshTokenKey()).isEmpty();
        m_state = hasSession ? QStringLiteral("signed-in") : QStringLiteral("signed-out");
        if (!sameTenant && m_message.isEmpty()) {
            m_message = QStringLiteral("This profile's account is from the %1 sign-in service, and this build uses %2.")
                            .arg(profile->accountEnvironment, m_backend->environment());
        }
    }
}

AccountStore::~AccountStore() = default;

void AccountStore::start()
{
    if (m_state != QLatin1String("signed-in")) {
        return;
    }
    m_backend->refresh(SecretStore::read(refreshTokenKey()));
}

bool AccountStore::configured() const
{
    return m_backend->configured();
}

bool AccountStore::simulated() const
{
    return m_backend->simulated();
}

QString AccountStore::environment() const
{
    return m_backend->environment();
}

QVariantMap AccountStore::account() const
{
    return m_identity.valid() ? m_identity.toMap() : QVariantMap();
}

QVariantMap AccountStore::pendingAccount() const
{
    return m_pending ? m_pending->identity.toMap() : QVariantMap();
}

QVariantMap AccountStore::pendingProfile() const
{
    return m_pendingProfile ? m_pendingProfile->toMap() : QVariantMap();
}

bool AccountStore::canUseThisProfile() const
{
    const std::optional<LocalProfile> profile = currentProfile();
    return profile && !profile->hasAccount();
}

QVariantMap AccountStore::profile() const
{
    const std::optional<LocalProfile> profile = currentProfile();
    return profile ? profile->toMap() : QVariantMap();
}

QVariantList AccountStore::profiles() const
{
    QVariantList list;
    for (const LocalProfile &profile : m_registry.profiles()) {
        QVariantMap entry = profile.toMap();
        entry.insert(QStringLiteral("current"), profile.id == m_profileId);
        list.append(entry);
    }
    return list;
}

std::optional<LocalProfile> AccountStore::currentProfile() const
{
    return m_registry.find(m_profileId);
}

QString AccountStore::refreshTokenKey() const
{
    // SecretStore files it under this profile (AppProfile::secretAccount).
    return QStringLiteral("auth/%1/refresh-token").arg(m_backend->environment());
}

QString AccountStore::connectionOf(const AccountIdentity &identity) const
{
    const QString type = identity.connectionType();
    if (type == QLatin1String("google-oauth2")) {
        return m_backend->connectionFor(QStringLiteral("google"));
    }
    if (type == QLatin1String("github")) {
        return m_backend->connectionFor(QStringLiteral("github"));
    }
    if (type == QLatin1String("auth0") || type == QLatin1String("email")) {
        return m_backend->connectionFor(QStringLiteral("email"));
    }
    return type;
}

void AccountStore::saveIdentity(const AccountIdentity &identity)
{
    QSettings fallback;
    QSettings &settings = m_settings ? *m_settings : fallback;
    settings.setValue(identityKey, identity.toMap());
    settings.sync();
}

AccountIdentity AccountStore::loadIdentity() const
{
    QSettings fallback;
    const QSettings &settings = m_settings ? *m_settings : fallback;
    return AccountIdentity::fromMap(settings.value(identityKey).toMap());
}

bool AccountStore::saveRegistry()
{
    QString error;
    if (!m_registry.save(&error)) {
        m_message = error;
        return false;
    }
    return true;
}

void AccountStore::setState(const QString &state, const QString &message)
{
    m_state = state;
    m_message = message;
    emit changed();
}

// Back to what the profile is when no flow is running.
void AccountStore::settle(const QString &message)
{
    m_flow = Flow::None;
    m_pending.reset();
    m_pendingProfile.reset();
    const std::optional<LocalProfile> profile = currentProfile();
    QString state = QStringLiteral("local");
    if (profile && profile->hasAccount()) {
        state = SecretStore::read(refreshTokenKey()).isEmpty() ? QStringLiteral("signed-out") : QStringLiteral("signed-in");
    }
    setState(state, message);
}

void AccountStore::beginSignIn(const AuthBackend::SignInOptions &options, Flow flow)
{
    if (!m_backend->configured()) {
        settle(QStringLiteral("Sign-in isn't set up in this build. You can keep using Archivist locally."));
        return;
    }
    m_flow = flow;
    m_backend->signIn(options);
}

void AccountStore::signIn()
{
    AuthBackend::SignInOptions options;
    // Signed out of a known account: go straight to that account's method.
    if (m_identity.valid() && m_state == QLatin1String("signed-out")) {
        options.connection = connectionOf(m_identity);
    }
    m_pending.reset();
    m_pendingProfile.reset();
    setState(QStringLiteral("signing-in"));
    beginSignIn(options, Flow::SignIn);
}

void AccountStore::signInAsSomeoneElse()
{
    m_pending.reset();
    m_pendingProfile.reset();
    setState(QStringLiteral("signing-in"));
    AuthBackend::SignInOptions options;
    options.forceLogin = true;
    beginSignIn(options, Flow::SignIn);
}

void AccountStore::cancel()
{
    m_backend->cancel();
    m_linkAccessToken.clear();
    if (m_pending && !m_pending->refreshToken.isEmpty()) {
        m_backend->revoke(m_pending->refreshToken);
    }
    settle();
}

void AccountStore::signOut()
{
    m_backend->cancel();
    const QString token = SecretStore::read(refreshTokenKey());
    m_backend->revoke(token);
    SecretStore::remove(refreshTokenKey());
    settle(QStringLiteral("Signed out. Your local data stays on this computer."));
}

void AccountStore::adopt(const AuthTokens &tokens)
{
    m_identity = tokens.identity;
    saveIdentity(m_identity);
    QString error;
    if (!tokens.refreshToken.isEmpty() && !SecretStore::write(refreshTokenKey(), tokens.refreshToken, &error)) {
        // Signed in for this run only rather than saving it in plain text.
        SecretStore::setSessionSecret(refreshTokenKey(), tokens.refreshToken);
        settle(QStringLiteral("Signed in for this session only: %1").arg(error));
        return;
    }
    settle();
}

void AccountStore::handleSignedIn(const AuthTokens &tokens)
{
    const AccountIdentity &signedIn = tokens.identity;
    const QString environment = m_backend->environment();

    if (m_flow == Flow::LinkPrimary) {
        // Proof that the person here still controls this account.
        if (signedIn.subject != m_identity.subject || signedIn.accountId != m_identity.accountId) {
            m_flow = Flow::None;
            setState(QStringLiteral("signed-in"), QStringLiteral("That wasn't the account signed in here, so nothing was linked."));
            return;
        }
        m_linkAccessToken = tokens.accessToken;
        m_flow = Flow::LinkSecondary;
        AuthBackend::SignInOptions options;
        options.connection = m_linkConnection;
        options.forceLogin = true;
        options.offlineAccess = false;
        m_backend->signIn(options);
        return;
    }

    if (m_flow == Flow::LinkSecondary) {
        QString problem;
        const std::optional<LocalProfile> owner = m_registry.forAccount(environment, signedIn.accountId);
        if (signedIn.subject == m_identity.subject) {
            problem = QStringLiteral("That's the sign-in you already use.");
        } else if (signedIn.accountId == m_identity.accountId) {
            problem = QStringLiteral("That sign-in is already linked to this account.");
        } else if (owner) {
            // Linking would strand that profile's account; the person can
            // move what they need first.
            problem = QStringLiteral("That sign-in has its own local profile, \"%1\", so Archivist won't merge it into this account.").arg(owner->name);
        }
        if (!problem.isEmpty()) {
            m_linkAccessToken.clear();
            m_flow = Flow::None;
            setState(QStringLiteral("signed-in"), problem);
            return;
        }
        m_backend->link(m_linkAccessToken, m_identity.subject, tokens.idToken);
        return;
    }

    m_flow = Flow::None;
    const std::optional<LocalProfile> profile = currentProfile();
    const std::optional<LocalProfile> owner = m_registry.forAccount(environment, signedIn.accountId);
    if (owner && owner->id == m_profileId) {
        adopt(tokens);
        return;
    }
    if (owner) {
        // Another profile's account: its session belongs there, not here.
        m_backend->revoke(tokens.refreshToken);
        AuthTokens pending = tokens;
        pending.refreshToken.clear();
        pending.accessToken.clear();
        m_pending = pending;
        m_pendingProfile = owner;
        setState(QStringLiteral("elsewhere"));
        return;
    }
    m_pending = tokens;
    m_pendingProfile.reset();
    if (profile && profile->hasAccount()) {
        // This profile belongs to someone else: only a new profile will do.
        m_backend->revoke(tokens.refreshToken);
        m_pending->refreshToken.clear();
    }
    setState(QStringLiteral("choose"));
}

void AccountStore::handleSignInFailed(const QString &error)
{
    const bool linking = m_flow == Flow::LinkPrimary || m_flow == Flow::LinkSecondary;
    m_linkAccessToken.clear();
    settle(linking ? QStringLiteral("Nothing was linked: %1").arg(error) : error);
}

void AccountStore::handleRefreshed(const AuthTokens &tokens)
{
    const std::optional<LocalProfile> profile = currentProfile();
    if (!profile || tokens.identity.accountId != profile->accountId) {
        // Never keep a session for an account this profile isn't associated with.
        m_backend->revoke(tokens.refreshToken);
        SecretStore::remove(refreshTokenKey());
        settle(QStringLiteral("The saved session was for another account, so it was signed out."));
        return;
    }
    m_identity = tokens.identity;
    saveIdentity(m_identity);
    if (tokens.refreshToken != SecretStore::read(refreshTokenKey())) {
        QString error;
        if (!SecretStore::write(refreshTokenKey(), tokens.refreshToken, &error)) {
            SecretStore::setSessionSecret(refreshTokenKey(), tokens.refreshToken);
        }
    }
    if (m_flow == Flow::None) {
        settle(m_message);
    }
}

void AccountStore::handleRefreshFailed(const QString &error, bool sessionEnded)
{
    if (!sessionEnded) {
        // Offline: stay signed in; the session is checked again next start.
        return;
    }
    SecretStore::remove(refreshTokenKey());
    if (m_flow == Flow::None) {
        settle(QStringLiteral("Your session ended (%1). Sign in again to reconnect your account; your local data is unaffected.").arg(error));
    }
}

void AccountStore::useThisProfile()
{
    if (m_state != QLatin1String("choose") || !m_pending || !canUseThisProfile()) {
        return;
    }
    QString error;
    if (!m_registry.associate(m_profileId, m_backend->environment(), m_pending->identity.accountId, &error)) {
        settle(error);
        return;
    }
    if (!saveRegistry()) {
        m_registry.load();
        settle(m_message);
        return;
    }
    const AuthTokens tokens = *m_pending;
    adopt(tokens);
}

void AccountStore::startNewProfile()
{
    if (m_state != QLatin1String("choose") || !m_pending) {
        return;
    }
    const AccountIdentity identity = m_pending->identity;
    // The session stays behind: the new profile signs in for itself.
    m_backend->revoke(m_pending->refreshToken);
    QString error;
    const std::optional<LocalProfile> created = m_registry.create(identity.name.isEmpty() ? identity.email : identity.name, &error);
    if (!created || !m_registry.associate(created->id, m_backend->environment(), identity.accountId, &error)) {
        m_registry.load();
        settle(error);
        return;
    }
    restartInto(created->id);
}

void AccountStore::switchToPendingProfile()
{
    if (m_state != QLatin1String("elsewhere") || !m_pendingProfile) {
        return;
    }
    restartInto(m_pendingProfile->id);
}

void AccountStore::switchProfile(const QString &profileId)
{
    if (profileId == m_profileId || !m_registry.find(profileId)) {
        return;
    }
    restartInto(profileId);
}

void AccountStore::createLocalProfile(const QString &name)
{
    QString error;
    const std::optional<LocalProfile> created = m_registry.create(name, &error);
    if (!created) {
        settle(error);
        return;
    }
    restartInto(created->id);
}

void AccountStore::restartInto(const QString &profileId)
{
    QString error;
    if (!m_registry.setActive(profileId, &error) || !saveRegistry()) {
        m_registry.load();
        settle(error.isEmpty() ? m_message : error);
        return;
    }
    m_backend->cancel();
    m_pending.reset();
    m_pendingProfile.reset();
    if (!m_restart) {
        setState(m_state, QStringLiteral("Restart Archivist to open the other profile."));
        return;
    }
    m_restart();
}

void AccountStore::linkMethod(const QString &provider)
{
    if (m_state != QLatin1String("signed-in") || !m_identity.valid()) {
        return;
    }
    const QString connection = m_backend->connectionFor(provider);
    if (connection.isEmpty()) {
        return;
    }
    if (connection == connectionOf(m_identity)) {
        setState(m_state, QStringLiteral("That's the sign-in you already use."));
        return;
    }
    m_linkConnection = connection;
    setState(QStringLiteral("linking"), QStringLiteral("First sign in again as yourself, then with the method to link."));
    AuthBackend::SignInOptions options;
    options.connection = connectionOf(m_identity);
    options.forceLogin = true;
    options.offlineAccess = false;
    options.linkingAccess = true;
    beginSignIn(options, Flow::LinkPrimary);
}

void AccountStore::dismissMessage()
{
    if (!m_message.isEmpty()) {
        m_message.clear();
        emit changed();
    }
}
