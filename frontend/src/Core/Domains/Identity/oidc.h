#pragma once

#include "Core/Domains/Identity/auth_config.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QUrl>

// The pieces of OAuth 2.0 / OpenID Connect a native app needs (RFC 8252,
// RFC 7636): the authorization code flow with PKCE through the system
// browser and a loopback redirect. Pure functions, so they can be tested
// without a network.
namespace Oidc
{
// URL-safe base64 without padding of `bytes` random bytes.
[[nodiscard]] QByteArray randomToken(int bytes = 32);
// S256: base64url(SHA-256(verifier)).
[[nodiscard]] QByteArray challengeFor(const QByteArray &verifier);

struct AuthorizeRequest
{
    QString redirectUri;
    QByteArray state;
    QByteArray nonce;
    QByteArray codeChallenge;
    QString scope = QStringLiteral("openid profile email offline_access");
    // Empty: Universal Login offers every enabled connection.
    QString connection;
    QString audience;
    // Ask for credentials even when the browser has an Auth0 session:
    // required to prove ownership again before linking, and to sign in as
    // someone else.
    bool forceLogin = false;
};
[[nodiscard]] QUrl authorizeUrl(const AuthConfig &config, const AuthorizeRequest &request);

struct Callback
{
    QString code;
    QString error;
};
// What the browser brought back to the loopback redirect. A wrong or
// missing state is an error: the response wasn't for this request.
[[nodiscard]] Callback parseCallback(const QUrl &target, const QByteArray &expectedState);

// The claims of a JWT, decoded without checking the signature.
[[nodiscard]] QJsonObject decodeJwtClaims(const QString &token, bool *ok = nullptr);

// Checks an ID token received straight from the token endpoint over TLS
// (OpenID Connect Core 3.1.3.7: the TLS connection authenticates the
// issuer, so the signature is not checked here): issuer, audience,
// authorized party, expiry and nonce. A sign-in always passes the nonce it
// sent; a refresh passes none (refreshed ID tokens carry no nonce). Returns
// the claims, or an empty object and `error`.
[[nodiscard]] QJsonObject verifyIdToken(const QString &idToken, const AuthConfig &config, const QByteArray &expectedNonce,
                                        qint64 nowSeconds, QString *error);
} // namespace Oidc
