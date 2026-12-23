#pragma once

#include "Core/Domains/Identity/account_identity.h"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>

// What a sign-in returns. The refresh token is the only long-lived secret;
// the account store keeps it in SecretStore, under the local profile.
struct AuthTokens
{
    QString idToken;
    QString accessToken;
    QString refreshToken;
    AccountIdentity identity;
};
Q_DECLARE_METATYPE(AuthTokens)

// Signs people in and keeps their session (see IDENTITY.md). AuthClient talks
// to Auth0; SimulatedAuth, only in development builds, answers from a file
// in a disposable profile so the flows can be tried without Auth0.
//
// This is authentication only. Signing in with GitHub proves who someone is;
// it grants Archivist no access to their repositories. Third-party API
// access will be a separate, explicit connection.
class AuthBackend : public QObject
{
    Q_OBJECT

public:
    struct SignInOptions
    {
        // Empty: the person picks on Auth0's page. Otherwise a connection
        // name from connectionFor().
        QString connection;
        // Ask for credentials again, even with a browser session.
        bool forceLogin = false;
        // A refresh token, to stay signed in across restarts.
        bool offlineAccess = true;
        // A Management API token limited to the signed-in user's own
        // identities, for linking. Never stored.
        bool linkingAccess = false;
    };

    using QObject::QObject;

    [[nodiscard]] virtual QString environment() const = 0;
    [[nodiscard]] virtual bool configured() const = 0;
    [[nodiscard]] virtual bool simulated() const { return false; }
    // "google", "github" or "email" to the connection that signs in with it.
    [[nodiscard]] virtual QString connectionFor(const QString &provider) const = 0;

    // One sign-in at a time; a new one cancels the last.
    virtual void signIn(const SignInOptions &options) = 0;
    virtual void cancel() = 0;
    virtual void refresh(const QString &refreshToken) = 0;
    // Best effort: the local copy is removed whatever the server says.
    virtual void revoke(const QString &refreshToken) = 0;
    // Links the secondary sign-in (its ID token, from a fresh sign-in) into
    // the primary user. Both must have just proven ownership.
    virtual void link(const QString &primaryAccessToken, const QString &primarySubject, const QString &secondaryIdToken) = 0;

    // The Auth0 backend, or in a development build the simulated one when
    // the disposable profile asks for it.
    static std::unique_ptr<AuthBackend> create();

signals:
    // The page to open in the system browser.
    void browserRequested(const QUrl &url);
    void signedIn(const AuthTokens &tokens);
    void signInFailed(const QString &error);
    void refreshed(const AuthTokens &tokens);
    // `sessionEnded` is true when the server refused the refresh token
    // (revoked or expired), false when it couldn't be reached.
    void refreshFailed(const QString &error, bool sessionEnded);
    void linked();
    void linkFailed(const QString &error);
};
