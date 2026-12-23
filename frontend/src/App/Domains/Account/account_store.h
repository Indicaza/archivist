#pragma once

#include "Core/Domains/Identity/auth_backend.h"
#include "Core/Domains/Identity/local_profiles.h"

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

class QSettings;

// Sign-in, the local profile this run uses, and switching between them
// (QML singleton "Account"; see Core/Domains/Identity/IDENTITY.md).
//
// Archivist works fully without an account: a profile with no account is
// "local". Signing in associates the account with a local profile, once and
// only with the person's say-so; after that the profile's session survives
// restarts (the refresh token is in SecretStore, under this profile).
// Switching to another profile or account restarts Archivist, so the
// previous profile's data is never loaded alongside the next one's.
class AccountStore final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool configured READ configured CONSTANT)
    Q_PROPERTY(bool simulated READ simulated CONSTANT)
    Q_PROPERTY(QString environment READ environment CONSTANT)
    // "local"      no account on this profile
    // "signed-in"  account and a saved session
    // "signed-out" account, no session (signed out, or it ended)
    // "signing-in" waiting for the browser
    // "choose"     a new account signed in: use this profile or start one
    // "elsewhere"  the account that signed in has another local profile
    // "linking"    proving both sign-ins before linking them
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QVariantMap account READ account NOTIFY changed)
    Q_PROPERTY(QVariantMap pendingAccount READ pendingAccount NOTIFY changed)
    Q_PROPERTY(QVariantMap pendingProfile READ pendingProfile NOTIFY changed)
    // In "choose": false when this profile already belongs to another
    // account, so only a new profile is offered.
    Q_PROPERTY(bool canUseThisProfile READ canUseThisProfile NOTIFY changed)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY changed)
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)

public:
    // settings: this profile's QSettings; null uses the app's. Not owned.
    AccountStore(std::unique_ptr<AuthBackend> backend, QString profilesRoot, QString profileId, QSettings *settings = nullptr,
                 QObject *parent = nullptr);
    ~AccountStore() override;

    // Opens a URL in the system browser (QDesktopServices in the app).
    void setUrlOpener(std::function<void(const QUrl &)> opener) { m_openUrl = std::move(opener); }
    // Restarts Archivist in the profile now marked active.
    void setRestartHandler(std::function<void()> restart) { m_restart = std::move(restart); }
    // Checks the saved session in the background. Offline, the person stays
    // signed in; a session the server ended is signed out.
    void start();

    [[nodiscard]] bool configured() const;
    [[nodiscard]] bool simulated() const;
    [[nodiscard]] QString environment() const;
    [[nodiscard]] QString state() const { return m_state; }
    [[nodiscard]] QVariantMap account() const;
    [[nodiscard]] QVariantMap pendingAccount() const;
    [[nodiscard]] QVariantMap pendingProfile() const;
    [[nodiscard]] bool canUseThisProfile() const;
    [[nodiscard]] QVariantMap profile() const;
    [[nodiscard]] QVariantList profiles() const;
    [[nodiscard]] QString message() const { return m_message; }

    Q_INVOKABLE void signIn();
    // Signs in with credentials even when the browser remembers someone.
    Q_INVOKABLE void signInAsSomeoneElse();
    Q_INVOKABLE void cancel();
    // Ends the session here and revokes it. The profile, its data and its
    // association with the account stay.
    Q_INVOKABLE void signOut();
    // In "choose": associate the account with this profile. Nothing moves.
    Q_INVOKABLE void useThisProfile();
    // In "choose": a new, empty profile for the account, then restart.
    Q_INVOKABLE void startNewProfile();
    // In "elsewhere": restart in the account's own profile.
    Q_INVOKABLE void switchToPendingProfile();
    Q_INVOKABLE void switchProfile(const QString &profileId);
    // A new local-only profile, then restart in it.
    Q_INVOKABLE void createLocalProfile(const QString &name);
    // "google", "github" or "email": prove the current sign-in and the new
    // one, then link them so either opens the same Archivist account.
    Q_INVOKABLE void linkMethod(const QString &provider);
    Q_INVOKABLE void dismissMessage();

signals:
    void changed();

private:
    enum class Flow { None, SignIn, LinkPrimary, LinkSecondary };

    void handleSignedIn(const AuthTokens &tokens);
    void handleSignInFailed(const QString &error);
    void handleRefreshed(const AuthTokens &tokens);
    void handleRefreshFailed(const QString &error, bool sessionEnded);
    void beginSignIn(const AuthBackend::SignInOptions &options, Flow flow);
    void adopt(const AuthTokens &tokens);
    void restartInto(const QString &profileId);
    void settle(const QString &message = QString());
    void setState(const QString &state, const QString &message = QString());
    [[nodiscard]] QString refreshTokenKey() const;
    [[nodiscard]] QString connectionOf(const AccountIdentity &identity) const;
    [[nodiscard]] std::optional<LocalProfile> currentProfile() const;
    void saveIdentity(const AccountIdentity &identity);
    [[nodiscard]] AccountIdentity loadIdentity() const;
    bool saveRegistry();

    std::unique_ptr<AuthBackend> m_backend;
    LocalProfiles m_registry;
    QString m_profileId;
    QSettings *m_settings = nullptr;
    std::function<void(const QUrl &)> m_openUrl;
    std::function<void()> m_restart;

    QString m_state = QStringLiteral("local");
    QString m_message;
    Flow m_flow = Flow::None;
    AccountIdentity m_identity;
    // A sign-in waiting for the person's choice. Held in memory only.
    std::optional<AuthTokens> m_pending;
    std::optional<LocalProfile> m_pendingProfile;
    QString m_linkConnection;
    QString m_linkAccessToken;
};
