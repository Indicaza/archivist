#include "Core/Domains/Identity/simulated_auth.h"

#include "Core/Support/app_profile.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

namespace
{
const QString refreshPrefix = QStringLiteral("simulated-refresh:");

QJsonObject readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() ? document.object() : QJsonObject();
}

QString state(const QJsonObject &file)
{
    const QString value = file.value(QStringLiteral("state")).toString();
    return value.isEmpty() ? QStringLiteral("signed-in") : value;
}

std::optional<AuthTokens> tokensFor(const QJsonObject &file, const QString &key, const QString &connection)
{
    for (const QJsonValue &value : file.value(QStringLiteral("users")).toArray()) {
        const QJsonObject user = value.toObject();
        if (user.value(QStringLiteral("key")).toString() != key) {
            continue;
        }
        AuthTokens tokens;
        tokens.identity.accountId = user.value(QStringLiteral("accountId")).toString();
        tokens.identity.subject = user.value(QStringLiteral("subject")).toString();
        tokens.identity.email = user.value(QStringLiteral("email")).toString();
        tokens.identity.emailVerified = true;
        tokens.identity.name = user.value(QStringLiteral("name")).toString();
        const QString type = tokens.identity.connectionType();
        const QString ownProvider = type == QLatin1String("google-oauth2") ? QStringLiteral("google")
                                    : type == QLatin1String("github")      ? QStringLiteral("github")
                                                                           : QStringLiteral("email");
        if (!connection.isEmpty() && connection != ownProvider) {
            // Another method of the same person, not yet linked: its own
            // Auth0 user, so its own subject and account ID.
            tokens.identity.subject = connection + QStringLiteral("|dev-") + key;
            tokens.identity.accountId += QLatin1Char('-') + connection;
        }
        if (!tokens.identity.valid()) {
            return std::nullopt;
        }
        tokens.idToken = QStringLiteral("simulated-id:") + tokens.identity.subject;
        tokens.accessToken = QStringLiteral("simulated-access:") + key;
        tokens.refreshToken = refreshPrefix + key;
        return tokens;
    }
    return std::nullopt;
}
} // namespace

SimulatedAuth::SimulatedAuth(QString file, QObject *parent) : AuthBackend(parent), m_file(std::move(file)) {}

QString SimulatedAuth::defaultFile()
{
    return QDir(AppProfile::directory()).filePath(QStringLiteral("dev-identity.json"));
}

bool SimulatedAuth::enabled()
{
    return AppProfile::active() && QFile::exists(defaultFile());
}

void SimulatedAuth::signIn(const SignInOptions &options)
{
    const int generation = ++m_generation;
    // Answer on the next turn of the event loop, as a real sign-in would.
    QTimer::singleShot(0, this, [this, generation, options]() {
        if (generation != m_generation) {
            return;
        }
        const QJsonObject file = readFile(m_file);
        const QString current = state(file);
        if (current == QLatin1String("denied")) {
            emit signInFailed(QStringLiteral("Sign-in was cancelled. (simulated)"));
            return;
        }
        if (current == QLatin1String("offline")) {
            emit signInFailed(QStringLiteral("Archivist couldn't reach the sign-in service. (simulated)"));
            return;
        }
        const QString key = file.value(QStringLiteral("signInAs")).toString();
        // A plain sign-in uses the user's own subject; naming a connection
        // (linking) signs in with that method instead.
        const QString connection = options.linkingAccess ? QString() : options.connection;
        const std::optional<AuthTokens> tokens = tokensFor(file, key, connection);
        if (!tokens) {
            emit signInFailed(QStringLiteral("dev-identity.json names no synthetic user \"%1\".").arg(key));
            return;
        }
        emit signedIn(*tokens);
    });
}

void SimulatedAuth::cancel()
{
    ++m_generation;
}

void SimulatedAuth::refresh(const QString &refreshToken)
{
    QTimer::singleShot(0, this, [this, refreshToken]() {
        const QJsonObject file = readFile(m_file);
        const QString current = state(file);
        if (current == QLatin1String("offline")) {
            emit refreshFailed(QStringLiteral("Archivist couldn't reach the sign-in service. (simulated)"), false);
            return;
        }
        const std::optional<AuthTokens> tokens = refreshToken.startsWith(refreshPrefix)
                                                     ? tokensFor(file, refreshToken.mid(refreshPrefix.size()), QString())
                                                     : std::nullopt;
        if (current == QLatin1String("expired") || !tokens) {
            emit refreshFailed(QStringLiteral("Your session ended. Sign in again. (simulated)"), true);
            return;
        }
        emit refreshed(*tokens);
    });
}

void SimulatedAuth::link(const QString &primaryAccessToken, const QString &primarySubject, const QString &secondaryIdToken)
{
    QTimer::singleShot(0, this, [this, primaryAccessToken, primarySubject, secondaryIdToken]() {
        if (state(readFile(m_file)) == QLatin1String("offline")) {
            emit linkFailed(QStringLiteral("Archivist couldn't reach the sign-in service. (simulated)"));
            return;
        }
        if (primaryAccessToken.isEmpty() || primarySubject.isEmpty() || secondaryIdToken.isEmpty()) {
            emit linkFailed(QStringLiteral("Both sign-ins are needed to link them."));
            return;
        }
        emit linked();
    });
}
