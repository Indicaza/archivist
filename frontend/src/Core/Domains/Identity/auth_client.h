#pragma once

#include "Core/Domains/Identity/auth_backend.h"
#include "Core/Domains/Identity/auth_config.h"

#include <QByteArray>
#include <QPointer>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpServer;
class QTcpSocket;

// Auth0 through the system browser: authorization code with PKCE and a
// loopback redirect on 127.0.0.1 (RFC 8252). No client secret, no embedded
// web view, nothing listening beyond the one redirect.
class AuthClient final : public AuthBackend
{
    Q_OBJECT

public:
    explicit AuthClient(AuthConfig config, QObject *parent = nullptr);
    ~AuthClient() override;

    [[nodiscard]] QString environment() const override { return m_config.environment; }
    [[nodiscard]] bool configured() const override { return m_config.configured(); }
    [[nodiscard]] QString connectionFor(const QString &provider) const override;

    void signIn(const SignInOptions &options) override;
    void cancel() override;
    void refresh(const QString &refreshToken) override;
    void revoke(const QString &refreshToken) override;
    void link(const QString &primaryAccessToken, const QString &primarySubject, const QString &secondaryIdToken) override;

    // How long the browser has to come back. Tests shorten it.
    void setSignInTimeout(int milliseconds) { m_timeout.setInterval(milliseconds); }

private:
    void handleConnection(QTcpSocket *socket);
    void exchangeCode(const QString &code);
    void failSignIn(const QString &error);
    void stopListening();
    QNetworkReply *postForm(const QString &path, const QList<QPair<QString, QString>> &fields);

    AuthConfig m_config;
    QNetworkAccessManager *m_network;
    QTcpServer *m_server = nullptr;
    QTimer m_timeout;
    QString m_redirectUri;
    QByteArray m_verifier;
    QByteArray m_state;
    QByteArray m_nonce;
    QPointer<QNetworkReply> m_exchange;
    bool m_signingIn = false;
};
