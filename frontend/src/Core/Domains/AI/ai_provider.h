#pragma once

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTimer;

// Native port of backend/src/core/ai/providers/OpenAIProvider.ts on top of
// QNetworkAccessManager. Behaves like the official SDK the Node backend used:
// same request bodies, same error messages, two retries with backoff.
namespace AIProvider
{
// "openai" is the OpenAI API. "local" is any OpenAI-compatible server on this
// computer (Ollama, LM Studio, llama.cpp), reached through Chat Completions.
inline const QString openAIProvider = QStringLiteral("openai");
inline const QString localProvider = QStringLiteral("local");
inline const QString openAIKeyAccount = QStringLiteral("openai-api-key");
inline const QString defaultLocalBaseUrl = QStringLiteral("http://127.0.0.1:11434/v1");

struct OpenAIConfig
{
    QString apiKey;
    QUrl baseUrl; // ends with /v1
    // Chat Completions instead of the Responses API.
    bool chatCompletions = false;
    // Whether a request that got there but was never answered may be sent
    // again. It may have been billed, so work under a spending cap says no.
    bool resendUnanswered = true;
};

// The key saved in Archivist's encrypted vault for the profile of
// `databasePath` (SecretStore::readProviderKey). Only a disposable test
// profile (ARCHIVIST_PROFILE_DIR) also takes OPENAI_API_KEY from the
// environment, ahead of the vault; a real profile never reads a key from
// the environment or a .env file. The base URL is openAIBaseUrl().
[[nodiscard]] OpenAIConfig openAIConfig(const QString &databasePath);

// For a tool that runs Archivist's Core in a process of its own (the
// Intelligence Lab's archivist-lab): when installed, the override decides
// every connection first, for every provider and database, ahead of the
// vault, the environment and .env. Returning nullopt falls through to the
// usual rules. The app never installs one.
using ConnectionOverride = std::function<std::optional<OpenAIConfig>(const QString &provider, const QString &databasePath)>;
void setConnectionOverride(ConnectionOverride resolver);
// OPENAI_BASE_URL from the environment, then from backend/.env next to the
// database's data folder, then the official API. Reads no key.
[[nodiscard]] QUrl openAIBaseUrl(const QString &databasePath);
// Where the OpenAI key comes from: "environment" (test profiles only),
// "app" or "".
[[nodiscard]] QString openAIKeySource(const QString &databasePath);

// One place an OpenAI key can come from. Never carries the key itself.
struct KeySource
{
    QString id;       // "environment" (test profiles only) or "app"
    bool present = false;
    QString location; // OPENAI_API_KEY, or SecretStore::providerKeyLocationName()
};
// Every source in precedence order; the first present one is used.
[[nodiscard]] QList<KeySource> openAIKeySources(const QString &databasePath);
// The .env file read beside this database for OPENAI_BASE_URL, whether or
// not it exists. It never supplies a key.
[[nodiscard]] QString envFilePath(const QString &databasePath);

// ARCHIVIST_LOCAL_AI_URL, then QSettings ai/localBaseUrl, then Ollama's
// default address. Local servers do not need a key.
[[nodiscard]] OpenAIConfig localConfig();
[[nodiscard]] QString localBaseUrl();
void setLocalBaseUrl(const QString &url);

[[nodiscard]] OpenAIConfig configFor(const QString &provider, const QString &databasePath);
[[nodiscard]] bool isKnownProvider(const QString &provider);
[[nodiscard]] QStringList knownProviders();
// What code outside this file needs to know about a provider, so nothing
// else compares provider names. An unknown provider counts as paid: money
// rules fail closed.
[[nodiscard]] bool isPaid(const QString &provider);
// Whether a request to `config` stays on this computer: its address is a
// loopback one (127.0.0.0/8, ::1 or "localhost"). Decided by where the
// request actually goes, never by the provider's name: a "local" provider
// pointed at another machine is off the device. Device-only material
// (personal memories) goes only where this is true.
[[nodiscard]] bool staysOnDevice(const OpenAIConfig &config);
[[nodiscard]] bool usesChatCompletions(const QString &provider);
// Whether the model thinks before it answers, and so returns reasoning
// items that must be sent back with its tool calls (Responses API).
[[nodiscard]] bool isReasoningModel(const QString &provider, const QString &model);
// "OpenAI" or "The local model server", for error messages.
[[nodiscard]] QString displayName(const QString &provider);

// "The SDK error message" for a failed HTTP response.
[[nodiscard]] QString errorMessageFor(int status, const QByteArray &body);

// The building blocks the streams use, for other OpenAI endpoints
// (embeddings): a JSON POST/GET to `path` under the base URL with the key,
// whether a status is worth retrying, how long to wait before attempt
// `attempt` (honoring retry-after headers), and the message for a reply that
// never got an HTTP status.
[[nodiscard]] QNetworkRequest jsonRequest(const OpenAIConfig &config, const QString &path, int timeoutMs = 0);
[[nodiscard]] bool isRetryableStatus(int status);
[[nodiscard]] int retryDelayFor(QNetworkReply *reply, int attempt);
[[nodiscard]] QString networkFailureFor(QNetworkReply *reply);
}

// What one streamed round cost on the wire, for the Observatory. Collected
// only while a LiveEvents recording runs; never content. -1: not seen.
// The token counts are the exception: they are read on every stream.
struct StreamStats
{
    int attempts = 0;          // HTTP requests sent (1 + retries)
    qint64 bytesSent = 0;      // request bodies, every attempt
    qint64 bytesReceived = 0;  // response bodies, every attempt
    int events = 0;            // server-sent events parsed
    int deltas = 0;            // text deltas among them
    qint64 firstByteNs = -1;   // first response byte of the attempt that streamed
    qint64 firstDeltaNs = -1;  // first text delta
    qint64 maxGapNs = -1;      // longest wait between two events
    int longGaps = 0;          // waits of 1 s or more
    int inputTokens = -1;      // as the provider reported them, if it did
    int outputTokens = -1;
    int cachedTokens = -1;     // cached input tokens, when the provider reports them
    int status = 0;            // HTTP status of the last attempt (always collected)
    // False when the last attempt was never sent (no connection), so it
    // can't have been billed. Always collected.
    bool reachedProvider = true;
};

// One streamed POST /responses round (or /chat/completions for a local
// server), retried like the SDK until the first byte of the stream arrives.
class OpenAIResponseStream final : public QObject
{
    Q_OBJECT

public:
    OpenAIResponseStream(QNetworkAccessManager *network, AIProvider::OpenAIConfig config, QJsonObject body, QObject *parent = nullptr);
    ~OpenAIResponseStream() override;

    // The LiveEvents span this round's attempts, retry waits and markers
    // belong to (0: none).
    void setTraceParent(quint64 parent) { m_traceParent = parent; }
    [[nodiscard]] const StreamStats &stats() const { return m_stats; }

    void start();
    void abort();

signals:
    void textDelta(const QString &delta);
    // {callId, name, arguments (raw JSON text)}
    void functionCall(const QVariantMap &call);
    // Responses API: every finished output item exactly as the provider sent
    // it (reasoning, messages, function calls), in order. A stateless
    // request (store: false) sends them back on the next round.
    void outputItem(const QJsonObject &item);
    void finished(const QString &responseId);
    void failed(const QString &message);

private:
    void send();
    void handleData();
    void handleFinished();
    void handleBlock(const QByteArray &block);
    void retryOrFail(const QString &message, int retryAfterMs);
    void handleChatChunk(const QJsonObject &chunk);
    void emitChatToolCalls();

    QNetworkAccessManager *m_network;
    AIProvider::OpenAIConfig m_config;
    QJsonObject m_body;
    QPointer<QNetworkReply> m_reply;
    QTimer *m_retryTimer = nullptr;
    QByteArray m_buffer;
    QByteArray m_errorBody;
    QString m_responseId;
    // Chat Completions streams each tool call in pieces, keyed by index.
    QMap<int, QVariantMap> m_chatToolCalls;
    int m_attempt = 0;
    bool m_streaming = false;
    bool m_requestSent = false;
    bool m_done = false;

    // Observatory tracing (see StreamStats).
    void endAttempt(int ok, const QVariantMap &fields);
    void noteEvent(bool delta);
    quint64 m_traceParent = 0;
    quint64 m_attemptSpan = 0;
    quint64 m_retrySpan = 0;
    qint64 m_lastEventNs = -1;
    qint64 m_attemptBytes = 0;
    bool m_tracing = false;
    StreamStats m_stats;
};

// GET /models, for model discovery.
class OpenAIModelList final : public QObject
{
    Q_OBJECT

public:
    OpenAIModelList(QNetworkAccessManager *network, AIProvider::OpenAIConfig config, QObject *parent = nullptr);
    void start();
    void abort();

signals:
    // [{modelId, createdAt, ownedBy}]
    void finished(const QVariantList &models);
    void failed(const QString &message);

private:
    QNetworkAccessManager *m_network;
    AIProvider::OpenAIConfig m_config;
    QPointer<QNetworkReply> m_reply;
};
