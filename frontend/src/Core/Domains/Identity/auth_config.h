#pragma once

#include <QList>
#include <QString>
#include <QUrl>

// Which Auth0 tenant and application Archivist signs in with (see
// IDENTITY.md). Only public values: a native app has no client secret, and
// no Management API credentials ever ship in the app.
//
// Release builds use ARCHIVIST_AUTH0_DOMAIN and ARCHIVIST_AUTH0_CLIENT_ID,
// fixed at configure time, against the production tenant. Development
// builds (ARCHIVIST_DEV_TOOLS) use the ARCHIVIST_AUTH0_DEV_* values against a
// separate development tenant, and the environment variables
// ARCHIVIST_AUTH0_DOMAIN and ARCHIVIST_AUTH0_CLIENT_ID override them.
struct AuthConfig
{
    // "production" or "development". Accounts from different environments
    // are never mixed (LocalProfile::accountEnvironment).
    QString environment;
    // The tenant's domain, such as archivist.us.auth0.com.
    QString domain;
    QString clientId;
    // The connection "Continue with email" links (database connection).
    QString emailConnection = QStringLiteral("Username-Password-Authentication");
    // Loopback ports for the redirect, tried in order. Each must be listed
    // in the application's Allowed Callback URLs as
    // http://127.0.0.1:<port>/callback (Auth0 has no wildcard ports). 0
    // means any free port, for tests only.
    QList<quint16> redirectPorts{47821, 47822, 47823};

    [[nodiscard]] bool configured() const { return !domain.isEmpty() && !clientId.isEmpty(); }
    // https://<domain>/. Plain http only for a loopback address (tests).
    [[nodiscard]] QUrl issuer() const;
    [[nodiscard]] QUrl endpoint(const QString &path) const;
    // The Management API audience, for user-initiated account linking.
    [[nodiscard]] QString managementAudience() const;

    static AuthConfig current();
};
