#include "Core/Domains/Identity/account_identity.h"

QString AccountIdentity::accountIdClaim()
{
    return QStringLiteral("https://archivist.local/account_id");
}

QString AccountIdentity::connectionType() const
{
    const qsizetype bar = subject.indexOf(QLatin1Char('|'));
    return bar > 0 ? subject.left(bar) : QString();
}

QString AccountIdentity::providerLabel() const
{
    const QString type = connectionType();
    if (type == QLatin1String("google-oauth2")) {
        return QStringLiteral("Google");
    }
    if (type == QLatin1String("github")) {
        return QStringLiteral("GitHub");
    }
    if (type == QLatin1String("auth0") || type == QLatin1String("email")) {
        return QStringLiteral("Email");
    }
    return type.isEmpty() ? QStringLiteral("Account") : type;
}

QVariantMap AccountIdentity::toMap() const
{
    return {
        {QStringLiteral("accountId"), accountId},
        {QStringLiteral("subject"), subject},
        {QStringLiteral("email"), email},
        {QStringLiteral("emailVerified"), emailVerified},
        {QStringLiteral("name"), name},
        {QStringLiteral("pictureUrl"), pictureUrl},
        {QStringLiteral("provider"), providerLabel()},
    };
}

AccountIdentity AccountIdentity::fromMap(const QVariantMap &map)
{
    AccountIdentity identity;
    identity.accountId = map.value(QStringLiteral("accountId")).toString();
    identity.subject = map.value(QStringLiteral("subject")).toString();
    identity.email = map.value(QStringLiteral("email")).toString();
    identity.emailVerified = map.value(QStringLiteral("emailVerified")).toBool();
    identity.name = map.value(QStringLiteral("name")).toString();
    identity.pictureUrl = map.value(QStringLiteral("pictureUrl")).toString();
    return identity;
}

AccountIdentity AccountIdentity::fromClaims(const QJsonObject &claims)
{
    AccountIdentity identity;
    identity.accountId = claims.value(accountIdClaim()).toString().trimmed();
    identity.subject = claims.value(QStringLiteral("sub")).toString();
    identity.email = claims.value(QStringLiteral("email")).toString();
    identity.emailVerified = claims.value(QStringLiteral("email_verified")).toBool();
    identity.name = claims.value(QStringLiteral("name")).toString();
    if (identity.name.isEmpty() || identity.name == identity.email) {
        const QString nickname = claims.value(QStringLiteral("nickname")).toString();
        identity.name = nickname.isEmpty() ? identity.name : nickname;
    }
    identity.pictureUrl = claims.value(QStringLiteral("picture")).toString();
    return identity;
}
