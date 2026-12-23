#include "Core/Domains/Identity/oidc.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QUrlQuery>

namespace
{
constexpr auto base64Url = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;
// Clocks drift; tokens are short-lived anyway.
constexpr qint64 clockSkewSeconds = 120;
} // namespace

namespace Oidc
{
QByteArray randomToken(int bytes)
{
    QByteArray buffer(bytes, Qt::Uninitialized);
    QRandomGenerator *generator = QRandomGenerator::system();
    for (int index = 0; index < bytes; ++index) {
        buffer[index] = static_cast<char>(generator->bounded(256));
    }
    return buffer.toBase64(base64Url);
}

QByteArray challengeFor(const QByteArray &verifier)
{
    return QCryptographicHash::hash(verifier, QCryptographicHash::Sha256).toBase64(base64Url);
}

QUrl authorizeUrl(const AuthConfig &config, const AuthorizeRequest &request)
{
    QUrl url = config.endpoint(QStringLiteral("authorize"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    query.addQueryItem(QStringLiteral("client_id"), config.clientId);
    query.addQueryItem(QStringLiteral("redirect_uri"), request.redirectUri);
    query.addQueryItem(QStringLiteral("scope"), request.scope);
    query.addQueryItem(QStringLiteral("state"), QString::fromLatin1(request.state));
    query.addQueryItem(QStringLiteral("nonce"), QString::fromLatin1(request.nonce));
    query.addQueryItem(QStringLiteral("code_challenge"), QString::fromLatin1(request.codeChallenge));
    query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    if (!request.connection.isEmpty()) {
        query.addQueryItem(QStringLiteral("connection"), request.connection);
    }
    if (!request.audience.isEmpty()) {
        query.addQueryItem(QStringLiteral("audience"), request.audience);
    }
    if (request.forceLogin) {
        query.addQueryItem(QStringLiteral("prompt"), QStringLiteral("login"));
        query.addQueryItem(QStringLiteral("max_age"), QStringLiteral("0"));
    }
    // Encode everything that isn't unreserved, so a + or & in a value can't
    // change the request.
    QString encoded;
    for (const auto &[key, value] : query.queryItems(QUrl::FullyDecoded)) {
        if (!encoded.isEmpty()) {
            encoded += QLatin1Char('&');
        }
        encoded += QString::fromLatin1(QUrl::toPercentEncoding(key)) + QLatin1Char('=') + QString::fromLatin1(QUrl::toPercentEncoding(value));
    }
    url.setQuery(encoded, QUrl::StrictMode);
    return url;
}

Callback parseCallback(const QUrl &target, const QByteArray &expectedState)
{
    Callback callback;
    const QUrlQuery query(target);
    const QString state = query.queryItemValue(QStringLiteral("state"), QUrl::FullyDecoded);
    if (expectedState.isEmpty() || state.toLatin1() != expectedState) {
        callback.error = QStringLiteral("The sign-in response didn't match this request. Try signing in again.");
        return callback;
    }
    const QString error = query.queryItemValue(QStringLiteral("error"), QUrl::FullyDecoded);
    if (!error.isEmpty()) {
        const QString description = query.queryItemValue(QStringLiteral("error_description"), QUrl::FullyDecoded);
        callback.error = error == QLatin1String("access_denied") && description.isEmpty()
                             ? QStringLiteral("Sign-in was cancelled.")
                             : (description.isEmpty() ? error : description);
        return callback;
    }
    callback.code = query.queryItemValue(QStringLiteral("code"), QUrl::FullyDecoded);
    if (callback.code.isEmpty()) {
        callback.error = QStringLiteral("The sign-in response had no authorization code.");
    }
    return callback;
}

QJsonObject decodeJwtClaims(const QString &token, bool *ok)
{
    const QStringList parts = token.split(QLatin1Char('.'));
    QJsonObject claims;
    if (parts.size() == 3) {
        const auto decoded = QByteArray::fromBase64Encoding(parts.at(1).toLatin1(), base64Url | QByteArray::AbortOnBase64DecodingErrors);
        if (decoded) {
            const QJsonDocument document = QJsonDocument::fromJson(*decoded);
            claims = document.isObject() ? document.object() : QJsonObject();
        }
    }
    if (ok) {
        *ok = !claims.isEmpty();
    }
    return claims;
}

QJsonObject verifyIdToken(const QString &idToken, const AuthConfig &config, const QByteArray &expectedNonce, qint64 nowSeconds,
                          QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) {
            *error = QStringLiteral("The sign-in token was rejected: %1").arg(message);
        }
        return QJsonObject();
    };
    bool ok = false;
    const QJsonObject claims = decodeJwtClaims(idToken, &ok);
    if (!ok) {
        return fail(QStringLiteral("it could not be read."));
    }
    if (claims.value(QStringLiteral("iss")).toString() != config.issuer().toString()) {
        return fail(QStringLiteral("it came from another issuer."));
    }
    const QJsonValue audience = claims.value(QStringLiteral("aud"));
    QStringList audiences;
    if (audience.isArray()) {
        for (const QJsonValue &value : audience.toArray()) {
            audiences.append(value.toString());
        }
    } else {
        audiences.append(audience.toString());
    }
    if (!audiences.contains(config.clientId)) {
        return fail(QStringLiteral("it was issued to another application."));
    }
    if (audiences.size() > 1 && claims.value(QStringLiteral("azp")).toString() != config.clientId) {
        return fail(QStringLiteral("it was issued to another application."));
    }
    const qint64 expires = static_cast<qint64>(claims.value(QStringLiteral("exp")).toDouble());
    if (expires <= 0 || expires + clockSkewSeconds < nowSeconds) {
        return fail(QStringLiteral("it has expired."));
    }
    const qint64 issued = static_cast<qint64>(claims.value(QStringLiteral("iat")).toDouble());
    if (issued > nowSeconds + clockSkewSeconds) {
        return fail(QStringLiteral("it was issued in the future. Check this computer's clock."));
    }
    if (!expectedNonce.isEmpty() && claims.value(QStringLiteral("nonce")).toString().toLatin1() != expectedNonce) {
        return fail(QStringLiteral("it wasn't issued for this sign-in."));
    }
    if (claims.value(QStringLiteral("sub")).toString().isEmpty()) {
        return fail(QStringLiteral("it names no user."));
    }
    return claims;
}
} // namespace Oidc
