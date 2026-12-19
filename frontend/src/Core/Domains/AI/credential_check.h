#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

// Checks an API key before Archivist keeps it: one authenticated GET /models
// to the provider, with the candidate held in memory only. No chat request,
// prompt or project data is sent, and the reply body is never shown or
// logged; only its status decides the outcome.
namespace CredentialCheck
{
enum class Outcome {
    Accepted,            // 2xx: the provider knows this key
    InvalidKey,          // 401
    AccessRestricted,    // 403: the key works but may not list models
    RateLimited,         // 429, including an exhausted quota
    Offline,             // no answer, or no answer in time
    ProviderUnavailable, // 5xx, or an answer that isn't an API
};

// Short id for QML: "accepted", "invalid-key", "restricted",
// "rate-limited", "offline" or "unavailable".
[[nodiscard]] QString outcomeId(Outcome outcome);
// `status` 0 means no HTTP answer. `errorCode` is the provider's
// error.code when it sent one (used only to tell quota from rate limits).
[[nodiscard]] Outcome classify(int status, const QString &errorCode = {});
// One plain sentence per outcome, never including the key or the reply.
[[nodiscard]] QString messageFor(Outcome outcome, const QString &errorCode = {});

// The official OpenAI API. Anything else (an OPENAI_BASE_URL override) is a
// custom destination that a person confirms before a key is sent there.
[[nodiscard]] bool isOfficialOpenAIUrl(const QUrl &baseUrl);
// A plain-http destination that isn't this computer would send the key in
// the clear; such destinations are refused outright.
[[nodiscard]] bool isInsecureRemoteUrl(const QUrl &baseUrl);

inline constexpr int timeoutMs = 5000;
}

// One key check in flight. Abort() drops it without a signal, so a stale
// answer (the person changed the key, host or provider) never lands.
class OpenAIKeyCheck final : public QObject
{
    Q_OBJECT

public:
    OpenAIKeyCheck(QNetworkAccessManager *network, QUrl baseUrl, QString apiKey, QObject *parent = nullptr);
    ~OpenAIKeyCheck() override;

    void start(int timeoutMs = CredentialCheck::timeoutMs);
    void abort();

signals:
    // `errorCode`: error.code from the provider's reply, when it had one.
    void finished(CredentialCheck::Outcome outcome, const QString &errorCode);

private:
    QNetworkAccessManager *m_network;
    QUrl m_baseUrl;
    QString m_apiKey;
    QPointer<QNetworkReply> m_reply;
};
