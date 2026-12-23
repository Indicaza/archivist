#include "Core/Domains/Identity/auth_client.h"

#include "Core/Domains/Identity/oidc.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>

namespace
{
constexpr int defaultTimeoutMs = 5 * 60 * 1000;
constexpr qsizetype maxRequestBytes = 16 * 1024;

QJsonObject replyObject(const QByteArray &body)
{
    const QJsonDocument document = QJsonDocument::fromJson(body);
    return document.isObject() ? document.object() : QJsonObject();
}

int statusOf(QNetworkReply *reply)
{
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

// The server's own words when it gave any, else a plain description.
QString errorText(QNetworkReply *reply, const QJsonObject &body)
{
    for (const QString &key : {QStringLiteral("error_description"), QStringLiteral("message"), QStringLiteral("error")}) {
        const QString text = body.value(key).toString();
        if (!text.isEmpty()) {
            return text;
        }
    }
    if (statusOf(reply) == 0) {
        return QStringLiteral("Archivist couldn't reach the sign-in service. Check your connection.");
    }
    return QStringLiteral("The sign-in service answered %1.").arg(statusOf(reply));
}

QByteArray page(const QString &title, const QString &message)
{
    const QByteArray body = QStringLiteral("<!doctype html><meta charset=\"utf-8\"><title>Archivist</title>"
                                           "<body style=\"font-family:system-ui,sans-serif;background:#16181d;color:#e6e6e6;"
                                           "display:flex;align-items:center;justify-content:center;height:90vh\">"
                                           "<div style=\"max-width:28em;text-align:center\"><h2>%1</h2><p>%2</p></div>")
                                .arg(title.toHtmlEscaped(), message.toHtmlEscaped())
                                .toUtf8();
    return "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: "
           + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}
} // namespace

AuthClient::AuthClient(AuthConfig config, QObject *parent)
    : AuthBackend(parent), m_config(std::move(config)), m_network(new QNetworkAccessManager(this))
{
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(defaultTimeoutMs);
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        failSignIn(QStringLiteral("Sign-in timed out. Try again when you're ready."));
    });
}

AuthClient::~AuthClient()
{
    stopListening();
}

QString AuthClient::connectionFor(const QString &provider) const
{
    if (provider == QLatin1String("google")) {
        return QStringLiteral("google-oauth2");
    }
    if (provider == QLatin1String("github")) {
        return QStringLiteral("github");
    }
    if (provider == QLatin1String("email")) {
        return m_config.emailConnection;
    }
    return {};
}

void AuthClient::signIn(const SignInOptions &options)
{
    cancel();
    if (!m_config.configured()) {
        emit signInFailed(QStringLiteral("Sign-in isn't set up in this build of Archivist."));
        return;
    }

    m_server = new QTcpServer(this);
    for (const quint16 port : std::as_const(m_config.redirectPorts)) {
        if (m_server->listen(QHostAddress::LocalHost, port)) {
            break;
        }
    }
    if (!m_server->isListening()) {
        stopListening();
        emit signInFailed(QStringLiteral("Archivist couldn't open a local port for the sign-in to return to. Close other copies of Archivist and try again."));
        return;
    }
    connect(m_server, &QTcpServer::newConnection, this, [this]() {
        while (m_server && m_server->hasPendingConnections()) {
            handleConnection(m_server->nextPendingConnection());
        }
    });

    m_signingIn = true;
    m_redirectUri = QStringLiteral("http://127.0.0.1:%1/callback").arg(m_server->serverPort());
    m_verifier = Oidc::randomToken(32);
    m_state = Oidc::randomToken(16);
    m_nonce = Oidc::randomToken(16);

    Oidc::AuthorizeRequest request;
    request.redirectUri = m_redirectUri;
    request.state = m_state;
    request.nonce = m_nonce;
    request.codeChallenge = Oidc::challengeFor(m_verifier);
    request.connection = options.connection;
    request.forceLogin = options.forceLogin;
    request.scope = QStringLiteral("openid profile email");
    if (options.offlineAccess) {
        request.scope += QStringLiteral(" offline_access");
    }
    if (options.linkingAccess) {
        request.audience = m_config.managementAudience();
        request.scope += QStringLiteral(" update:current_user_identities");
    }
    m_timeout.start();
    emit browserRequested(Oidc::authorizeUrl(m_config, request));
}

void AuthClient::cancel()
{
    m_signingIn = false;
    m_timeout.stop();
    stopListening();
    if (m_exchange) {
        m_exchange->abort();
    }
    m_verifier.clear();
    m_state.clear();
    m_nonce.clear();
}

void AuthClient::stopListening()
{
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
}

void AuthClient::failSignIn(const QString &error)
{
    if (!m_signingIn) {
        return;
    }
    cancel();
    emit signInFailed(error);
}

void AuthClient::handleConnection(QTcpSocket *socket)
{
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        QByteArray buffer = socket->property("request").toByteArray() + socket->readAll();
        if (buffer.size() > maxRequestBytes) {
            socket->abort();
            return;
        }
        if (!buffer.contains("\r\n\r\n")) {
            socket->setProperty("request", buffer);
            return;
        }
        const QList<QByteArray> requestLine = buffer.left(buffer.indexOf("\r\n")).split(' ');
        const QUrl target = requestLine.size() >= 2 ? QUrl(QStringLiteral("http://127.0.0.1") + QString::fromLatin1(requestLine.at(1))) : QUrl();
        if (requestLine.value(0) != "GET" || target.path() != QLatin1String("/callback") || !m_signingIn) {
            // Browsers also ask for /favicon.ico.
            socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
            return;
        }
        const Oidc::Callback callback = Oidc::parseCallback(target, m_state);
        socket->write(callback.error.isEmpty()
                          ? page(QStringLiteral("You're signed in"), QStringLiteral("You can close this tab and return to Archivist."))
                          : page(QStringLiteral("Sign-in didn't finish"), callback.error));
        socket->disconnectFromHost();
        // One answer per sign-in: nothing else may arrive on this port.
        stopListening();
        if (!callback.error.isEmpty()) {
            failSignIn(callback.error);
            return;
        }
        exchangeCode(callback.code);
    });
}

QNetworkReply *AuthClient::postForm(const QString &path, const QList<QPair<QString, QString>> &fields)
{
    QUrlQuery form;
    for (const auto &[key, value] : fields) {
        form.addQueryItem(key, QString::fromLatin1(QUrl::toPercentEncoding(value)));
    }
    QNetworkRequest request(m_config.endpoint(path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    request.setTransferTimeout(30000);
    return m_network->post(request, form.toString(QUrl::FullyEncoded).toUtf8());
}

void AuthClient::exchangeCode(const QString &code)
{
    QNetworkReply *reply = postForm(QStringLiteral("oauth/token"), {
        {QStringLiteral("grant_type"), QStringLiteral("authorization_code")},
        {QStringLiteral("client_id"), m_config.clientId},
        {QStringLiteral("code"), code},
        {QStringLiteral("code_verifier"), QString::fromLatin1(m_verifier)},
        {QStringLiteral("redirect_uri"), m_redirectUri},
    });
    m_exchange = reply;
    const QByteArray nonce = m_nonce;
    connect(reply, &QNetworkReply::finished, this, [this, reply, nonce]() {
        reply->deleteLater();
        if (!m_signingIn) {
            return;
        }
        const QJsonObject body = replyObject(reply->readAll());
        if (reply->error() != QNetworkReply::NoError || statusOf(reply) != 200) {
            failSignIn(errorText(reply, body));
            return;
        }
        AuthTokens tokens;
        tokens.idToken = body.value(QStringLiteral("id_token")).toString();
        tokens.accessToken = body.value(QStringLiteral("access_token")).toString();
        tokens.refreshToken = body.value(QStringLiteral("refresh_token")).toString();
        QString error;
        const QJsonObject claims = Oidc::verifyIdToken(tokens.idToken, m_config, nonce, QDateTime::currentSecsSinceEpoch(), &error);
        if (claims.isEmpty()) {
            failSignIn(error);
            return;
        }
        tokens.identity = AccountIdentity::fromClaims(claims);
        if (!tokens.identity.valid()) {
            failSignIn(QStringLiteral("The sign-in service didn't return an Archivist account ID. Its post-login Action isn't set up yet (see IDENTITY.md)."));
            return;
        }
        m_signingIn = false;
        m_timeout.stop();
        m_verifier.clear();
        emit signedIn(tokens);
    });
}

void AuthClient::refresh(const QString &refreshToken)
{
    if (!m_config.configured() || refreshToken.isEmpty()) {
        emit refreshFailed(QStringLiteral("There is no session to refresh."), true);
        return;
    }
    QNetworkReply *reply = postForm(QStringLiteral("oauth/token"), {
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("client_id"), m_config.clientId},
        {QStringLiteral("refresh_token"), refreshToken},
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, refreshToken]() {
        reply->deleteLater();
        const QJsonObject body = replyObject(reply->readAll());
        const int status = statusOf(reply);
        if (status != 200) {
            // 400/401/403 with invalid_grant: revoked, expired or rotated away.
            const bool ended = status >= 400 && status < 500;
            emit refreshFailed(errorText(reply, body), ended);
            return;
        }
        AuthTokens tokens;
        tokens.idToken = body.value(QStringLiteral("id_token")).toString();
        tokens.accessToken = body.value(QStringLiteral("access_token")).toString();
        // With rotation on, every refresh returns a new token.
        tokens.refreshToken = body.value(QStringLiteral("refresh_token")).toString();
        if (tokens.refreshToken.isEmpty()) {
            tokens.refreshToken = refreshToken;
        }
        QString error;
        const QJsonObject claims = Oidc::verifyIdToken(tokens.idToken, m_config, QByteArray(), QDateTime::currentSecsSinceEpoch(), &error);
        tokens.identity = AccountIdentity::fromClaims(claims);
        if (claims.isEmpty() || !tokens.identity.valid()) {
            emit refreshFailed(error.isEmpty() ? QStringLiteral("The refreshed session had no Archivist account ID.") : error, true);
            return;
        }
        emit refreshed(tokens);
    });
}

void AuthClient::revoke(const QString &refreshToken)
{
    if (!m_config.configured() || refreshToken.isEmpty()) {
        return;
    }
    QNetworkRequest request(m_config.endpoint(QStringLiteral("oauth/revoke")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setTransferTimeout(15000);
    const QJsonObject body{{QStringLiteral("client_id"), m_config.clientId}, {QStringLiteral("token"), refreshToken}};
    QNetworkReply *reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void AuthClient::link(const QString &primaryAccessToken, const QString &primarySubject, const QString &secondaryIdToken)
{
    if (!m_config.configured() || primaryAccessToken.isEmpty() || primarySubject.isEmpty() || secondaryIdToken.isEmpty()) {
        emit linkFailed(QStringLiteral("Both sign-ins are needed to link them."));
        return;
    }
    const QString path = QStringLiteral("api/v2/users/%1/identities").arg(QString::fromLatin1(QUrl::toPercentEncoding(primarySubject)));
    QNetworkRequest request(m_config.issuer().resolved(QUrl(path, QUrl::StrictMode)));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + primaryAccessToken.toUtf8());
    request.setTransferTimeout(30000);
    const QJsonObject body{{QStringLiteral("link_with"), secondaryIdToken}};
    QNetworkReply *reply = m_network->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        const QJsonObject body = replyObject(reply->readAll());
        const int status = statusOf(reply);
        if (status == 200 || status == 201) {
            emit linked();
            return;
        }
        emit linkFailed(errorText(reply, body));
    });
}
