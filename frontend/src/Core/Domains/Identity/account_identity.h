#pragma once

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

// Who signed in, as Archivist sees it (see IDENTITY.md).
//
// accountId is the stable Archivist account ID: a UUID the tenant's
// post-login Action mints once per Auth0 user and returns in the ID token as
// the custom claim below. It doesn't change when the person signs in with
// another linked method (Google, GitHub, email), so everything Archivist
// keys to an account uses it, never `subject` or the email address.
struct AccountIdentity
{
    QString accountId;
    // The Auth0 user ID of this sign-in ("google-oauth2|123", "github|45",
    // "auth0|abc"). After linking it is always the primary user's.
    QString subject;
    QString email;
    bool emailVerified = false;
    QString name;
    QString pictureUrl;

    static QString accountIdClaim();

    [[nodiscard]] bool valid() const { return !accountId.isEmpty() && !subject.isEmpty(); }
    // The connection named by the subject's prefix: "google-oauth2",
    // "github", "auth0" (email and password) or "email" (passwordless).
    [[nodiscard]] QString connectionType() const;
    // "Google", "GitHub", "Email", for people.
    [[nodiscard]] QString providerLabel() const;

    [[nodiscard]] QVariantMap toMap() const;
    static AccountIdentity fromMap(const QVariantMap &map);
    // From verified ID token claims. Invalid without the account ID claim.
    static AccountIdentity fromClaims(const QJsonObject &claims);
};
