// Identity foundation: local profiles and what they scope, the OpenID
// Connect pieces, and the Auth0 client against a fake tenant on 127.0.0.1.
// Every case runs in a disposable profile (test_profile_guard.cpp) with a
// fake secret store; nothing reaches Auth0 or the person's own keychain.

#include "Core/Domains/Identity/account_identity.h"
#include "Core/Domains/Identity/auth_client.h"
#include "Core/Domains/Identity/auth_config.h"
#include "Core/Domains/Identity/local_profiles.h"
#include "Core/Domains/Identity/oidc.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/database_location.h"
#include "Core/Support/secret_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

#include <memory>

namespace
{
constexpr auto clientId = "archivist-test-client";

class FakeStore final : public SecretStore::Backend
{
public:
    QHash<QString, QString> *items;
    explicit FakeStore(QHash<QString, QString> *store) : items(store) {}
    bool available() override { return true; }
    QString name() override { return QStringLiteral("fake keyring"); }
    QString read(const QString &account, bool *ok) override
    {
        if (ok) {
            *ok = true;
        }
        return items->value(account);
    }
    bool write(const QString &account, const QString &secret, QString *) override
    {
        items->insert(account, secret);
        return true;
    }
    bool remove(const QString &account) override
    {
        items->remove(account);
        return true;
    }
};

QString jwt(const QJsonObject &claims)
{
    const auto encode = [](const QJsonObject &object) {
        return QJsonDocument(object).toJson(QJsonDocument::Compact).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    };
    return QString::fromLatin1(encode({{QStringLiteral("alg"), QStringLiteral("RS256")}}) + '.' + encode(claims) + ".c2ln");
}

// A tiny Auth0 tenant: /oauth/token, /oauth/revoke and the Management API's
// link endpoint. It records what it was sent.
class FakeTenant final : public QObject
{
public:
    struct Request
    {
        QByteArray method;
        QString path;
        QHash<QByteArray, QByteArray> headers;
        QByteArray body;
    };

    QTcpServer server;
    QList<Request> requests;
    QByteArray nonce;
    bool includeAccountClaim = true;
    int refreshStatus = 200;
    int linkStatus = 201;

    FakeTenant()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() { read(socket); });
            }
        });
        server.listen(QHostAddress::LocalHost);
    }

    QString domain() const { return QStringLiteral("127.0.0.1:%1").arg(server.serverPort()); }

    AuthConfig config() const
    {
        AuthConfig config;
        config.environment = QStringLiteral("test");
        config.domain = domain();
        config.clientId = QString::fromLatin1(clientId);
        config.redirectPorts = {0};
        return config;
    }

    QString idToken(const QByteArray &withNonce) const
    {
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        QJsonObject claims{
            {QStringLiteral("iss"), QStringLiteral("http://%1/").arg(domain())},
            {QStringLiteral("aud"), QString::fromLatin1(clientId)},
            {QStringLiteral("sub"), QStringLiteral("github|4242")},
            {QStringLiteral("email"), QStringLiteral("ada@example.test")},
            {QStringLiteral("email_verified"), true},
            {QStringLiteral("name"), QStringLiteral("Ada")},
            {QStringLiteral("iat"), now},
            {QStringLiteral("exp"), now + 600},
        };
        if (!withNonce.isEmpty()) {
            claims.insert(QStringLiteral("nonce"), QString::fromLatin1(withNonce));
        }
        if (includeAccountClaim) {
            claims.insert(AccountIdentity::accountIdClaim(), QStringLiteral("acct-ada"));
        }
        return jwt(claims);
    }

private:
    void read(QTcpSocket *socket)
    {
        QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
        const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            socket->setProperty("buffer", buffer);
            return;
        }
        Request request;
        const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
        const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
        request.method = requestLine.value(0);
        request.path = QString::fromLatin1(requestLine.value(1));
        for (qsizetype index = 1; index < lines.size(); ++index) {
            const qsizetype colon = lines.at(index).indexOf(':');
            if (colon > 0) {
                request.headers.insert(lines.at(index).left(colon).trimmed().toLower(), lines.at(index).mid(colon + 1).trimmed());
            }
        }
        const int length = request.headers.value("content-length").toInt();
        request.body = buffer.mid(headerEnd + 4);
        if (request.body.size() < length) {
            socket->setProperty("buffer", buffer);
            return;
        }
        requests.append(request);
        int status = 200;
        QByteArray body = "{}";
        if (request.path == QLatin1String("/oauth/token")) {
            const QUrlQuery form(QString::fromUtf8(request.body));
            if (form.queryItemValue(QStringLiteral("grant_type")) == QLatin1String("refresh_token")) {
                status = refreshStatus;
                body = status == 200 ? QJsonDocument(QJsonObject{
                                           {QStringLiteral("id_token"), idToken(QByteArray())},
                                           {QStringLiteral("access_token"), QStringLiteral("access-2")},
                                           {QStringLiteral("refresh_token"), QStringLiteral("refresh-2")},
                                       }).toJson(QJsonDocument::Compact)
                                     : QByteArray(R"({"error":"invalid_grant","error_description":"Unknown or invalid refresh token."})");
            } else {
                body = QJsonDocument(QJsonObject{
                           {QStringLiteral("id_token"), idToken(nonce)},
                           {QStringLiteral("access_token"), QStringLiteral("access-1")},
                           {QStringLiteral("refresh_token"), QStringLiteral("refresh-1")},
                       }).toJson(QJsonDocument::Compact);
            }
        } else if (request.path.startsWith(QLatin1String("/api/v2/users/"))) {
            status = linkStatus;
            body = status == 201 ? QByteArray("[]") : QByteArray(R"({"message":"Insufficient scope"})");
        }
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
};

// The browser coming back to the loopback redirect.
void visit(const QUrl &url)
{
    auto *socket = new QTcpSocket;
    QObject::connect(socket, &QTcpSocket::connected, socket, [socket, url]() {
        socket->write("GET " + url.path(QUrl::FullyEncoded).toLatin1() + '?' + url.query(QUrl::FullyEncoded).toLatin1()
                      + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    });
    QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    socket->connectToHost(QHostAddress::LocalHost, static_cast<quint16>(url.port()));
}
} // namespace

class CoreIdentityTest final : public QObject
{
    Q_OBJECT

    QHash<QString, QString> m_secrets;
    std::unique_ptr<QTemporaryDir> m_root;

private slots:
    void init()
    {
        m_root = std::make_unique<QTemporaryDir>();
        QVERIFY(m_root->isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_root->path()));
        qunsetenv("ARCHIVIST_DB_PATH");
        AppProfile::selectLocalProfile(QString(), QString());
        m_secrets.clear();
        SecretStore::setBackendForTesting(std::make_unique<FakeStore>(&m_secrets));
    }

    void cleanup()
    {
        AppProfile::selectLocalProfile(QString(), QString());
    }

    // --- Local profiles --------------------------------------------------

    void withoutARegistryThereIsOnlyTheDefaultProfile()
    {
        LocalProfiles registry(m_root->path());
        QVERIFY(registry.load());
        QCOMPARE(registry.profiles().size(), 1);
        QCOMPARE(registry.activeId(), LocalProfiles::defaultId());
        QVERIFY(registry.directoryFor(LocalProfiles::defaultId()).isEmpty());
        QVERIFY(LocalProfiles::selectActiveAtStartup());
        QCOMPARE(AppProfile::localProfileId(), QStringLiteral("default"));
        QVERIFY(AppProfile::localProfileDirectory().isEmpty());
        QCOMPARE(DatabaseLocations::resolve(DatabaseLocations::current()).source, QStringLiteral("profile"));
    }

    void oneAccountPerProfileAndOneProfilePerAccount()
    {
        LocalProfiles registry(m_root->path());
        QVERIFY(registry.load());
        const auto second = registry.create(QStringLiteral("Work"));
        QVERIFY(second);
        QVERIFY(QFileInfo(registry.directoryFor(second->id)).isDir());

        QVERIFY(registry.associate(LocalProfiles::defaultId(), QStringLiteral("production"), QStringLiteral("acct-1")));
        QString error;
        QVERIFY(!registry.associate(second->id, QStringLiteral("production"), QStringLiteral("acct-1"), &error));
        QVERIFY(error.contains(QStringLiteral("already has")));
        QVERIFY(!registry.associate(LocalProfiles::defaultId(), QStringLiteral("production"), QStringLiteral("acct-2"), &error));
        QVERIFY(error.contains(QStringLiteral("another account")));
        // The same account ID from another tenant is another account.
        QVERIFY(registry.associate(second->id, QStringLiteral("development"), QStringLiteral("acct-1")));

        QVERIFY(registry.setActive(second->id));
        QVERIFY(registry.save());
        LocalProfiles reloaded(m_root->path());
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.activeId(), second->id);
        QCOMPARE(reloaded.forAccount(QStringLiteral("production"), QStringLiteral("acct-1"))->id, LocalProfiles::defaultId());
        QCOMPARE(reloaded.forAccount(QStringLiteral("development"), QStringLiteral("acct-1"))->id, second->id);
    }

    void aDamagedOrHostileRegistryOpensTheDefaultProfile()
    {
        QFile file(QDir(m_root->path()).filePath(QStringLiteral("profiles.json")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{ not json");
        file.close();
        LocalProfiles damaged(m_root->path());
        QString error;
        QVERIFY(!damaged.load(&error));
        QVERIFY(error.contains(QStringLiteral("damaged")));
        QCOMPARE(damaged.activeId(), LocalProfiles::defaultId());

        // An id that would leave the profiles folder is ignored, and so is a
        // second profile claiming the same account.
        const QJsonObject hostile{
            {QStringLiteral("activeProfileId"), QStringLiteral("../../elsewhere")},
            {QStringLiteral("profiles"), QJsonArray{
                QJsonObject{{QStringLiteral("id"), QStringLiteral("../../elsewhere")}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("a1")},
                            {QStringLiteral("account"), QJsonObject{{QStringLiteral("environment"), QStringLiteral("production")},
                                                                    {QStringLiteral("id"), QStringLiteral("acct")}}}},
                QJsonObject{{QStringLiteral("id"), QStringLiteral("b2")},
                            {QStringLiteral("account"), QJsonObject{{QStringLiteral("environment"), QStringLiteral("production")},
                                                                    {QStringLiteral("id"), QStringLiteral("acct")}}}},
            }},
        };
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(hostile).toJson());
        file.close();
        LocalProfiles registry(m_root->path());
        QVERIFY(registry.load());
        QCOMPARE(registry.activeId(), LocalProfiles::defaultId());
        QVERIFY(!registry.find(QStringLiteral("../../elsewhere")));
        QVERIFY(registry.directoryFor(QStringLiteral("../../elsewhere")).isEmpty());
        QCOMPARE(registry.forAccount(QStringLiteral("production"), QStringLiteral("acct"))->id, QStringLiteral("a1"));
        QVERIFY(!registry.find(QStringLiteral("b2"))->hasAccount());
    }

    // The active profile owns the database, settings, caches and secrets.
    void theActiveProfileScopesItsData()
    {
        LocalProfiles registry(m_root->path());
        QVERIFY(registry.load());
        const auto other = registry.create(QStringLiteral("Second"));
        QVERIFY(other);
        QVERIFY(registry.setActive(other->id));
        QVERIFY(registry.save());

        // The default profile's key, as every earlier build saved it.
        QVERIFY(SecretStore::write(QStringLiteral("openai-api-key"), QStringLiteral("sk-default")));
        QCOMPARE(m_secrets.value(QStringLiteral("openai-api-key")), QStringLiteral("sk-default"));

        QVERIFY(LocalProfiles::selectActiveAtStartup());
        const QString folder = registry.directoryFor(other->id);
        QCOMPARE(AppProfile::localProfileId(), other->id);
        QCOMPARE(AppProfile::dataLocation(), QDir::cleanPath(folder));
        QVERIFY(AppProfile::cacheLocation().startsWith(QDir::cleanPath(folder) + QLatin1Char('/')));
        const DatabaseLocation database = DatabaseLocations::resolve(DatabaseLocations::current());
        QCOMPARE(database.source, QStringLiteral("local-profile"));
        QCOMPARE(database.path, QDir(folder).filePath(QStringLiteral("archivist.db")));
        QVERIFY(database.unused.isEmpty());

        // Another profile never sees the default profile's secrets.
        QVERIFY(SecretStore::read(QStringLiteral("openai-api-key")).isEmpty());
        QVERIFY(SecretStore::write(QStringLiteral("openai-api-key"), QStringLiteral("sk-second")));
        QCOMPARE(m_secrets.value(QStringLiteral("profile/%1/openai-api-key").arg(other->id)), QStringLiteral("sk-second"));
        SecretStore::setSessionSecret(QStringLiteral("session-only"), QStringLiteral("held"));

        AppProfile::selectLocalProfile(QString(), QString());
        QCOMPARE(SecretStore::read(QStringLiteral("openai-api-key")), QStringLiteral("sk-default"));
        QVERIFY(!SecretStore::hasSessionSecret(QStringLiteral("session-only")));
    }

    // --- OpenID Connect --------------------------------------------------

    void pkceUsesS256()
    {
        QCOMPARE(Oidc::challengeFor("archivist-test-verifier-0123456789abcdefghijklmnop"),
                 QByteArray("RILx4VUd-1Fkv7hTbW53jLB3ZKobC2fHnVcBwmi5wwI"));
        const QByteArray verifier = Oidc::randomToken(32);
        QCOMPARE(verifier.size(), 43);
        QVERIFY(QRegularExpression(QStringLiteral("^[A-Za-z0-9_-]+$")).match(QString::fromLatin1(verifier)).hasMatch());
        QVERIFY(verifier != Oidc::randomToken(32));
    }

    void authorizeUrlCarriesTheWholeRequest()
    {
        AuthConfig config;
        config.domain = QStringLiteral("archivist-dev.example.auth0.com");
        config.clientId = QString::fromLatin1(clientId);
        Oidc::AuthorizeRequest request;
        request.redirectUri = QStringLiteral("http://127.0.0.1:47821/callback");
        request.state = "state+1";
        request.nonce = "nonce&2";
        request.codeChallenge = "challenge";
        request.connection = QStringLiteral("github");
        request.forceLogin = true;
        request.audience = config.managementAudience();
        const QUrl url = Oidc::authorizeUrl(config, request);
        QCOMPARE(url.scheme(), QStringLiteral("https"));
        QCOMPARE(url.path(), QStringLiteral("/authorize"));
        const QUrlQuery query(url);
        QCOMPARE(query.queryItemValue(QStringLiteral("response_type")), QStringLiteral("code"));
        QCOMPARE(query.queryItemValue(QStringLiteral("code_challenge_method")), QStringLiteral("S256"));
        QCOMPARE(query.queryItemValue(QStringLiteral("state"), QUrl::FullyDecoded), QStringLiteral("state+1"));
        QCOMPARE(query.queryItemValue(QStringLiteral("nonce"), QUrl::FullyDecoded), QStringLiteral("nonce&2"));
        QCOMPARE(query.queryItemValue(QStringLiteral("prompt")), QStringLiteral("login"));
        QCOMPARE(query.queryItemValue(QStringLiteral("audience"), QUrl::FullyDecoded),
                 QStringLiteral("https://archivist-dev.example.auth0.com/api/v2/"));
        QVERIFY(!query.hasQueryItem(QStringLiteral("client_secret")));
    }

    void callbackMustAnswerThisRequest()
    {
        const QUrl good(QStringLiteral("http://127.0.0.1/callback?code=abc&state=s1"));
        QCOMPARE(Oidc::parseCallback(good, "s1").code, QStringLiteral("abc"));
        QVERIFY(!Oidc::parseCallback(good, "s2").error.isEmpty());
        QVERIFY(Oidc::parseCallback(good, "s2").code.isEmpty());
        QVERIFY(!Oidc::parseCallback(good, QByteArray()).error.isEmpty());
        const QUrl denied(QStringLiteral("http://127.0.0.1/callback?error=access_denied&state=s1"));
        QCOMPARE(Oidc::parseCallback(denied, "s1").error, QStringLiteral("Sign-in was cancelled."));
    }

    void idTokenChecks()
    {
        AuthConfig config;
        config.domain = QStringLiteral("tenant.example.auth0.com");
        config.clientId = QString::fromLatin1(clientId);
        const qint64 now = 1'800'000'000;
        const QJsonObject base{
            {QStringLiteral("iss"), QStringLiteral("https://tenant.example.auth0.com/")},
            {QStringLiteral("aud"), QString::fromLatin1(clientId)},
            {QStringLiteral("sub"), QStringLiteral("google-oauth2|1")},
            {QStringLiteral("nonce"), QStringLiteral("n1")},
            {QStringLiteral("iat"), now - 5},
            {QStringLiteral("exp"), now + 600},
            {AccountIdentity::accountIdClaim(), QStringLiteral("acct-1")},
        };
        QString error;
        const QJsonObject claims = Oidc::verifyIdToken(jwt(base), config, "n1", now, &error);
        QVERIFY2(!claims.isEmpty(), qPrintable(error));
        const AccountIdentity identity = AccountIdentity::fromClaims(claims);
        QCOMPARE(identity.accountId, QStringLiteral("acct-1"));
        QCOMPARE(identity.providerLabel(), QStringLiteral("Google"));

        auto rejected = [&](QJsonObject changed, const QByteArray &nonce) {
            QString why;
            return Oidc::verifyIdToken(jwt(changed), config, nonce, now, &why).isEmpty() && !why.isEmpty();
        };
        QJsonObject other = base;
        other.insert(QStringLiteral("iss"), QStringLiteral("https://evil.example/"));
        QVERIFY(rejected(other, "n1"));
        other = base;
        other.insert(QStringLiteral("aud"), QStringLiteral("someone-else"));
        QVERIFY(rejected(other, "n1"));
        other = base;
        other.insert(QStringLiteral("aud"), QJsonArray{QString::fromLatin1(clientId), QStringLiteral("api")});
        QVERIFY(rejected(other, "n1"));
        other.insert(QStringLiteral("azp"), QString::fromLatin1(clientId));
        QVERIFY(!rejected(other, "n1"));
        other = base;
        other.insert(QStringLiteral("exp"), now - 3600);
        QVERIFY(rejected(other, "n1"));
        QVERIFY(rejected(base, "another-nonce"));
        QVERIFY(Oidc::verifyIdToken(QStringLiteral("not-a-jwt"), config, "n1", now, &error).isEmpty());

        // No Archivist account ID: the tenant's Action is missing.
        other = base;
        other.remove(AccountIdentity::accountIdClaim());
        QVERIFY(!AccountIdentity::fromClaims(other).valid());
    }

    // --- Auth0 client against a fake tenant ------------------------------

    void signInWithPkceThroughTheLoopback()
    {
        FakeTenant tenant;
        AuthClient client(tenant.config());
        QSignalSpy signedIn(&client, &AuthBackend::signedIn);
        QSignalSpy failed(&client, &AuthBackend::signInFailed);
        QUrl authorize;
        connect(&client, &AuthBackend::browserRequested, this, [&](const QUrl &url) {
            authorize = url;
            const QUrlQuery query(url);
            tenant.nonce = query.queryItemValue(QStringLiteral("nonce")).toLatin1();
            QUrl back(query.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded));
            back.setQuery(QStringLiteral("code=code-1&state=") + query.queryItemValue(QStringLiteral("state")));
            visit(back);
        });
        client.signIn({});
        QTRY_COMPARE(signedIn.size() + failed.size(), 1);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));

        const AuthTokens tokens = signedIn.first().first().value<AuthTokens>();
        QCOMPARE(tokens.identity.accountId, QStringLiteral("acct-ada"));
        QCOMPARE(tokens.refreshToken, QStringLiteral("refresh-1"));
        QVERIFY(QUrlQuery(authorize).queryItemValue(QStringLiteral("scope"), QUrl::FullyDecoded).contains(QStringLiteral("offline_access")));
        QVERIFY(QUrl(QUrlQuery(authorize).queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded)).host() == QStringLiteral("127.0.0.1"));

        // The verifier sent to the token endpoint matches the challenge.
        QCOMPARE(tenant.requests.size(), 1);
        const QUrlQuery form(QString::fromUtf8(tenant.requests.first().body));
        QCOMPARE(form.queryItemValue(QStringLiteral("grant_type")), QStringLiteral("authorization_code"));
        QCOMPARE(form.queryItemValue(QStringLiteral("code")), QStringLiteral("code-1"));
        QCOMPARE(Oidc::challengeFor(form.queryItemValue(QStringLiteral("code_verifier"), QUrl::FullyDecoded).toLatin1()),
                 QUrlQuery(authorize).queryItemValue(QStringLiteral("code_challenge")).toLatin1());
        QVERIFY(!form.hasQueryItem(QStringLiteral("client_secret")));
    }

    void aForgedCallbackNeverReachesTheTokenEndpoint()
    {
        FakeTenant tenant;
        AuthClient client(tenant.config());
        QSignalSpy failed(&client, &AuthBackend::signInFailed);
        connect(&client, &AuthBackend::browserRequested, this, [&](const QUrl &url) {
            QUrl back(QUrlQuery(url).queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded));
            back.setQuery(QStringLiteral("code=stolen&state=guessed"));
            visit(back);
        });
        client.signIn({});
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(tenant.requests.isEmpty());
    }

    void aTenantWithoutTheAccountActionIsRefused()
    {
        FakeTenant tenant;
        tenant.includeAccountClaim = false;
        AuthClient client(tenant.config());
        QSignalSpy failed(&client, &AuthBackend::signInFailed);
        connect(&client, &AuthBackend::browserRequested, this, [&](const QUrl &url) {
            const QUrlQuery query(url);
            tenant.nonce = query.queryItemValue(QStringLiteral("nonce")).toLatin1();
            QUrl back(query.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded));
            back.setQuery(QStringLiteral("code=c&state=") + query.queryItemValue(QStringLiteral("state")));
            visit(back);
        });
        client.signIn({});
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("Action")));
    }

    void refreshRotatesAndReportsAnEndedSession()
    {
        FakeTenant tenant;
        AuthClient client(tenant.config());
        QSignalSpy refreshed(&client, &AuthBackend::refreshed);
        QSignalSpy failed(&client, &AuthBackend::refreshFailed);
        client.refresh(QStringLiteral("refresh-1"));
        QTRY_COMPARE(refreshed.size(), 1);
        QCOMPARE(refreshed.first().first().value<AuthTokens>().refreshToken, QStringLiteral("refresh-2"));

        tenant.refreshStatus = 403;
        client.refresh(QStringLiteral("refresh-2"));
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().at(1).toBool(), true);

        // Unreachable is not "ended": the person stays signed in offline.
        AuthConfig offline = tenant.config();
        tenant.server.close();
        AuthClient unreachable(offline);
        QSignalSpy offlineFailed(&unreachable, &AuthBackend::refreshFailed);
        unreachable.refresh(QStringLiteral("refresh-2"));
        QTRY_COMPARE(offlineFailed.size(), 1);
        QCOMPARE(offlineFailed.first().at(1).toBool(), false);
    }

    void linkingSendsBothProofs()
    {
        FakeTenant tenant;
        AuthClient client(tenant.config());
        QSignalSpy linked(&client, &AuthBackend::linked);
        client.link(QStringLiteral("primary-access"), QStringLiteral("github|4242"), QStringLiteral("secondary.id.token"));
        QTRY_COMPARE(linked.size(), 1);
        const FakeTenant::Request request = tenant.requests.first();
        QCOMPARE(request.path, QStringLiteral("/api/v2/users/github%7C4242/identities"));
        QCOMPARE(request.headers.value("authorization"), QByteArray("Bearer primary-access"));
        QCOMPARE(QJsonDocument::fromJson(request.body).object().value(QStringLiteral("link_with")).toString(), QStringLiteral("secondary.id.token"));

        tenant.linkStatus = 403;
        QSignalSpy failed(&client, &AuthBackend::linkFailed);
        client.link(QStringLiteral("primary-access"), QStringLiteral("github|4242"), QStringLiteral("secondary.id.token"));
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().toString(), QStringLiteral("Insufficient scope"));
    }

    void unconfiguredBuildsStayLocal()
    {
        AuthClient client(AuthConfig{});
        QVERIFY(!client.configured());
        QSignalSpy failed(&client, &AuthBackend::signInFailed);
        QSignalSpy browser(&client, &AuthBackend::browserRequested);
        client.signIn({});
        QCOMPARE(failed.size(), 1);
        QVERIFY(browser.isEmpty());
    }
};

QTEST_GUILESS_MAIN(CoreIdentityTest)
#include "core_identity_test.moc"
