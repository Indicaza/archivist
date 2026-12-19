#include "credential_check.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <utility>

namespace
{
bool isLoopbackHost(const QString &host)
{
    const QHostAddress address(host);
    return host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 || (!address.isNull() && address.isLoopback());
}

QString errorCodeIn(const QByteArray &body)
{
    const QJsonObject error = QJsonDocument::fromJson(body).object().value(QStringLiteral("error")).toObject();
    const QJsonValue code = error.value(QStringLiteral("code"));
    return code.isString() ? code.toString() : error.value(QStringLiteral("type")).toString();
}
}

namespace CredentialCheck
{
QString outcomeId(Outcome outcome)
{
    switch (outcome) {
    case Outcome::Accepted:
        return QStringLiteral("accepted");
    case Outcome::InvalidKey:
        return QStringLiteral("invalid-key");
    case Outcome::AccessRestricted:
        return QStringLiteral("restricted");
    case Outcome::RateLimited:
        return QStringLiteral("rate-limited");
    case Outcome::Offline:
        return QStringLiteral("offline");
    case Outcome::ProviderUnavailable:
        return QStringLiteral("unavailable");
    }
    return QStringLiteral("unavailable");
}

Outcome classify(int status, const QString &errorCode)
{
    Q_UNUSED(errorCode)

    if (status == 0 || status == 408) {
        return Outcome::Offline;
    }
    if (status >= 200 && status < 300) {
        return Outcome::Accepted;
    }
    if (status == 401) {
        return Outcome::InvalidKey;
    }
    if (status == 403) {
        return Outcome::AccessRestricted;
    }
    if (status == 429) {
        return Outcome::RateLimited;
    }
    return Outcome::ProviderUnavailable;
}

QString messageFor(Outcome outcome, const QString &errorCode)
{
    switch (outcome) {
    case Outcome::Accepted:
        return QStringLiteral("Key accepted. Billing and access to each model are checked when you use them.");
    case Outcome::InvalidKey:
        return QStringLiteral("Invalid key. The provider did not recognise it. Check that you copied the whole key.");
    case Outcome::AccessRestricted:
        return QStringLiteral("Access restricted. The key is real but isn't allowed to list models, so Archivist can't confirm it works. "
                              "Check the key's permissions with your provider, then retry, or cancel to keep your current setup.");
    case Outcome::RateLimited:
        return errorCode == QLatin1String("insufficient_quota")
            ? QStringLiteral("The key was recognised, but the account has no remaining credit. Add billing with your provider, then retry.")
            : QStringLiteral("Rate limited. The provider asked Archivist to slow down. Wait a moment, then retry.");
    case Outcome::Offline:
        return QStringLiteral("Offline or timed out. No answer came back within %1 seconds. Check your connection, then retry.")
            .arg(timeoutMs / 1000);
    case Outcome::ProviderUnavailable:
        return QStringLiteral("Provider unavailable. The service answered with an error, so the key couldn't be checked. Retry later.");
    }
    return {};
}

bool isOfficialOpenAIUrl(const QUrl &baseUrl)
{
    return baseUrl.scheme() == QLatin1String("https") && baseUrl.host().compare(QStringLiteral("api.openai.com"), Qt::CaseInsensitive) == 0
        && (baseUrl.port() == -1 || baseUrl.port() == 443);
}

bool isInsecureRemoteUrl(const QUrl &baseUrl)
{
    return baseUrl.scheme() != QLatin1String("https") && !isLoopbackHost(baseUrl.host());
}
}

OpenAIKeyCheck::OpenAIKeyCheck(QNetworkAccessManager *network, QUrl baseUrl, QString apiKey, QObject *parent)
    : QObject(parent)
    , m_network(network)
    , m_baseUrl(std::move(baseUrl))
    , m_apiKey(std::move(apiKey))
{
}

OpenAIKeyCheck::~OpenAIKeyCheck()
{
    abort();
}

void OpenAIKeyCheck::start(int timeoutMs)
{
    QUrl url = m_baseUrl;
    url.setPath(url.path().endsWith(QLatin1Char('/')) ? url.path() + QStringLiteral("models") : url.path() + QStringLiteral("/models"));
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_apiKey.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(timeoutMs);
    // The key goes to the host the person confirmed and nowhere else.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    m_reply = m_network->get(request);
    // The candidate isn't needed once the request is built.
    m_apiKey.fill(QLatin1Char('\0'));
    m_apiKey.clear();

    connect(m_reply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_reply;

        if (!reply) {
            return;
        }

        m_reply = nullptr;
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // Read for the error code, or to see that a 2xx really is a model
        // list (a captive portal answers 200 with a web page); the body
        // itself is dropped.
        const QByteArray body = reply->readAll();
        const QString code = status >= 400 ? errorCodeIn(body) : QString();
        CredentialCheck::Outcome outcome = CredentialCheck::classify(status, code);

        if (outcome == CredentialCheck::Outcome::Accepted
            && !QJsonDocument::fromJson(body).object().value(QStringLiteral("data")).isArray()) {
            outcome = CredentialCheck::Outcome::ProviderUnavailable;
        }

        emit finished(outcome, code);
    });
}

void OpenAIKeyCheck::abort()
{
    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}
