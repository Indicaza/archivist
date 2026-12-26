#include "ai_provider.h"

#include "Core/Domains/AI/credential_check.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/database_location.h"
#include "Core/Support/secret_redaction.h"
#include "Core/Support/secret_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
constexpr int maximumRetries = 2;
constexpr int requestTimeoutMs = 10 * 60 * 1000;
// Listing models is one small request. A server on this machine answers in
// milliseconds; when nothing does, Settings should say so quickly instead of
// waiting out the chat timeout (some systems drop, rather than refuse,
// connections to a closed local port).
constexpr int localModelListTimeoutMs = 5 * 1000;
constexpr int remoteModelListTimeoutMs = 30 * 1000;

bool isLoopbackHost(const QString &host)
{
    const QHostAddress address(host);
    return host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 || (!address.isNull() && address.isLoopback());
}

QString dotEnvValue(const QString &path, const QString &key)
{
    QFile file(path);

    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }

    while (!file.atEnd()) {
        QString line = QString::fromUtf8(file.readLine()).trimmed();

        if (line.startsWith(QStringLiteral("export "))) {
            line = line.mid(7).trimmed();
        }

        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || !line.startsWith(key + QLatin1Char('='))) {
            continue;
        }

        QString value = line.mid(key.size() + 1).trimmed();

        if (value.size() >= 2 && (value.startsWith(QLatin1Char('"')) || value.startsWith(QLatin1Char('\'')))
            && value.endsWith(value.at(0))) {
            value = value.mid(1, value.size() - 2);
        } else {
            const qsizetype comment = value.indexOf(QStringLiteral(" #"));

            if (comment >= 0) {
                value = value.left(comment).trimmed();
            }
        }

        return value;
    }

    return {};
}

QNetworkRequest requestFor(const AIProvider::OpenAIConfig &config, const QString &path)
{
    QUrl url = config.baseUrl;
    url.setPath(url.path().endsWith(QLatin1Char('/')) ? url.path() + path : url.path() + QLatin1Char('/') + path);
    QNetworkRequest request(url);

    if (!config.apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + config.apiKey.toUtf8());
    }

    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(requestTimeoutMs);
    return request;
}

bool retryableStatus(int status)
{
    return status == 408 || status == 409 || status == 429 || status >= 500;
}

int retryDelayMs(QNetworkReply *reply, int attempt)
{
    if (reply) {
        bool ok = false;
        const double milliseconds = reply->rawHeader("retry-after-ms").toDouble(&ok);

        if (ok && milliseconds >= 0 && milliseconds < 60000) {
            return static_cast<int>(milliseconds);
        }

        const QByteArray retryAfter = reply->rawHeader("retry-after");
        const double seconds = retryAfter.toDouble(&ok);

        if (ok && seconds >= 0 && seconds < 60) {
            return static_cast<int>(seconds * 1000);
        }
    }

    const double base = std::min(0.5 * std::pow(2.0, attempt), 8.0);
    const double jitter = 1.0 - QRandomGenerator::global()->generateDouble() * 0.25;
    return static_cast<int>(base * jitter * 1000);
}

QString networkFailureMessage(QNetworkReply *reply)
{
    if (reply && (reply->error() == QNetworkReply::TimeoutError || reply->error() == QNetworkReply::OperationCanceledError)) {
        return QStringLiteral("Request timed out.");
    }

    return QStringLiteral("Connection error.");
}
}

namespace AIProvider
{
QNetworkRequest jsonRequest(const OpenAIConfig &config, const QString &path, int timeoutMs)
{
    QNetworkRequest request = requestFor(config, path);

    if (timeoutMs > 0) {
        request.setTransferTimeout(timeoutMs);
    }

    return request;
}

bool isRetryableStatus(int status)
{
    return retryableStatus(status);
}

int retryDelayFor(QNetworkReply *reply, int attempt)
{
    return retryDelayMs(reply, attempt);
}

QString networkFailureFor(QNetworkReply *reply)
{
    return networkFailureMessage(reply);
}

namespace
{
QString dotEnvPath(const QString &databasePath)
{
    return DatabaseLocations::envFileFor(databasePath);
}

// OPENAI_API_KEY from the environment counts only inside a disposable test
// profile (ARCHIVIST_PROFILE_DIR: the native tests, the Observatory, the
// harness acceptance run), so those can point the app at a fake server. A
// real profile uses only the key saved in Archivist's encrypted vault: no
// environment variable or .env file can supply or shadow it.
QString testProfileKey()
{
    return AppProfile::active() ? qEnvironmentVariable("OPENAI_API_KEY").trimmed() : QString();
}

QString savedKey(const QString &databasePath)
{
    return SecretStore::readProviderKey(databasePath, openAIKeyAccount).trimmed();
}
}

QString openAIKeySource(const QString &databasePath)
{
    if (!testProfileKey().isEmpty()) {
        return QStringLiteral("environment");
    }

    if (!savedKey(databasePath).isEmpty()) {
        return QStringLiteral("app");
    }

    return {};
}

QList<KeySource> openAIKeySources(const QString &databasePath)
{
    QList<KeySource> sources;
    if (AppProfile::active()) {
        sources.append(KeySource{QStringLiteral("environment"), !testProfileKey().isEmpty(), QStringLiteral("OPENAI_API_KEY")});
    }
    sources.append(KeySource{QStringLiteral("app"), !savedKey(databasePath).isEmpty(), SecretStore::providerKeyLocationName()});
    return sources;
}

QString envFilePath(const QString &databasePath)
{
    return QDir::toNativeSeparators(dotEnvPath(databasePath));
}

QUrl openAIBaseUrl(const QString &databasePath)
{
    QString baseUrl = qEnvironmentVariable("OPENAI_BASE_URL").trimmed();

    if (baseUrl.isEmpty()) {
        baseUrl = dotEnvValue(dotEnvPath(databasePath), QStringLiteral("OPENAI_BASE_URL"));
    }

    return QUrl(baseUrl.isEmpty() ? QStringLiteral("https://api.openai.com/v1") : baseUrl);
}

namespace
{
ConnectionOverride &connectionOverride()
{
    static ConnectionOverride resolver;
    return resolver;
}
}

void setConnectionOverride(ConnectionOverride resolver)
{
    connectionOverride() = std::move(resolver);
}

OpenAIConfig openAIConfig(const QString &databasePath)
{
    if (connectionOverride()) {
        if (const auto overridden = connectionOverride()(openAIProvider, databasePath)) {
            return *overridden;
        }
    }
    OpenAIConfig config;
    config.apiKey = testProfileKey();

    if (config.apiKey.isEmpty()) {
        config.apiKey = savedKey(databasePath);
    }

    config.baseUrl = openAIBaseUrl(databasePath);
    return config;
}

QString localBaseUrl()
{
    const QString configured = qEnvironmentVariable("ARCHIVIST_LOCAL_AI_URL").trimmed();

    if (!configured.isEmpty()) {
        return configured;
    }

    const QString saved = QSettings().value(QStringLiteral("ai/localBaseUrl")).toString().trimmed();
    return saved.isEmpty() ? defaultLocalBaseUrl : saved;
}

void setLocalBaseUrl(const QString &url)
{
    QSettings settings;
    const QString trimmed = url.trimmed();

    if (trimmed.isEmpty() || trimmed == defaultLocalBaseUrl) {
        settings.remove(QStringLiteral("ai/localBaseUrl"));
    } else {
        settings.setValue(QStringLiteral("ai/localBaseUrl"), trimmed);
    }
}

OpenAIConfig localConfig()
{
    OpenAIConfig config;
    config.baseUrl = QUrl(localBaseUrl());
    config.apiKey = QSettings().value(QStringLiteral("ai/localApiKey")).toString().trimmed();
    config.chatCompletions = true;
    return config;
}

OpenAIConfig configFor(const QString &provider, const QString &databasePath)
{
    if (connectionOverride()) {
        if (const auto overridden = connectionOverride()(provider, databasePath)) {
            return *overridden;
        }
    }
    return provider == localProvider ? localConfig() : openAIConfig(databasePath);
}

bool staysOnDevice(const OpenAIConfig &config)
{
    return config.baseUrl.isValid() && !config.baseUrl.host().isEmpty() && isLoopbackHost(config.baseUrl.host());
}

bool isKnownProvider(const QString &provider)
{
    return knownProviders().contains(provider);
}

QStringList knownProviders()
{
    return {openAIProvider, localProvider};
}

bool isPaid(const QString &provider)
{
    return provider != localProvider;
}

bool usesChatCompletions(const QString &provider)
{
    return provider == localProvider;
}

bool isReasoningModel(const QString &provider, const QString &model)
{
    static const QRegularExpression reasoning(QStringLiteral("^(gpt-5|gpt-6|o1|o3|o4)([.-]|$)"));
    return provider == openAIProvider && reasoning.match(model).hasMatch() && !model.contains(QStringLiteral("-chat"));
}

QString displayName(const QString &provider)
{
    return provider == localProvider ? QStringLiteral("The local model server") : QStringLiteral("OpenAI");
}

QString errorMessageFor(int status, const QByteArray &body)
{
    QString message;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);

    if (parseError.error == QJsonParseError::NoError && document.isObject()) {
        const QJsonValue error = document.object().value(QStringLiteral("error"));

        if (error.isObject() && error.toObject().value(QStringLiteral("message")).isString()) {
            message = error.toObject().value(QStringLiteral("message")).toString();
        } else if (!error.isUndefined() && !error.isNull()) {
            message = QString::fromUtf8(QJsonDocument(QJsonArray{error}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
        } else {
            message = QString::fromUtf8(document.toJson(QJsonDocument::Compact));
        }
    } else if (!body.trimmed().isEmpty()) {
        message = QString::fromUtf8(body).trimmed();
    }

    // Providers sometimes quote the key they were sent.
    message = SecretRedaction::redact(message);

    if (status > 0 && !message.isEmpty()) {
        return QStringLiteral("%1 %2").arg(status).arg(message);
    }

    if (status > 0) {
        return QStringLiteral("%1 status code (no body)").arg(status);
    }

    return message.isEmpty() ? QStringLiteral("(no status code or body)") : message;
}
}

OpenAIResponseStream::OpenAIResponseStream(QNetworkAccessManager *network, AIProvider::OpenAIConfig config, QJsonObject body, QObject *parent)
    : QObject(parent)
    , m_network(network)
    , m_config(std::move(config))
    , m_body(std::move(body))
{
}

OpenAIResponseStream::~OpenAIResponseStream()
{
    m_done = true;

    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }
}

void OpenAIResponseStream::start()
{
    m_tracing = LiveEvents::recording();
    send();
}

void OpenAIResponseStream::endAttempt(int ok, const QVariantMap &fields)
{
    if (!m_attemptSpan) {
        return;
    }
    QVariantMap all = fields;
    all.insert(QStringLiteral("attempt"), m_attempt + 1);
    all.insert(QStringLiteral("bytesReceived"), m_attemptBytes);
    LiveEvents::end(std::exchange(m_attemptSpan, 0), ok, all);
}

// Only while tracing: counts events and the waits between them (no per-
// event records, so a long stream costs a few integers).
void OpenAIResponseStream::noteEvent(bool delta)
{
    if (!m_tracing) {
        return;
    }
    const qint64 now = LiveEvents::nowNs();
    ++m_stats.events;
    if (m_lastEventNs >= 0) {
        const qint64 gap = now - m_lastEventNs;
        m_stats.maxGapNs = std::max(m_stats.maxGapNs, gap);
        if (gap >= 1000000000LL) {
            ++m_stats.longGaps;
        }
    }
    m_lastEventNs = now;
    if (delta) {
        ++m_stats.deltas;
        if (m_stats.firstDeltaNs < 0) {
            m_stats.firstDeltaNs = now;
            LiveEvents::marker(QStringLiteral("ai"), QStringLiteral("first-delta"), {}, -1, m_traceParent);
        }
    }
}

void OpenAIResponseStream::abort()
{
    m_done = true;
    if (m_tracing) {
        endAttempt(0, {{QStringLiteral("cancelled"), true}});
        LiveEvents::end(std::exchange(m_retrySpan, 0), 0, {{QStringLiteral("cancelled"), true}});
    }

    if (m_retryTimer) {
        m_retryTimer->stop();
    }

    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }
}

namespace
{
// A request body that can be sent once. When a connection drops before the
// answer starts, Qt (6.8 at least) resends the request by itself, up to two
// more times and without a word. It has to rewind the body to do that, so
// this one doesn't rewind. A plain QIODevice, because Qt takes the bytes
// straight out of a QBuffer.
class SingleUseBody final : public QIODevice
{
public:
    explicit SingleUseBody(QByteArray bytes)
        : m_bytes(std::move(bytes))
    {
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    qint64 size() const override { return m_bytes.size(); }
    bool reset() override { return !m_started && QIODevice::reset(); }
    bool seek(qint64 position) override { return !m_started && QIODevice::seek(position); }

protected:
    qint64 readData(char *data, qint64 maximum) override
    {
        m_started = true;
        const qint64 count = std::min(maximum, m_bytes.size() - pos());
        std::copy_n(m_bytes.constData() + pos(), count, data);
        return count;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    QByteArray m_bytes;
    bool m_started = false;
};
}

void OpenAIResponseStream::send()
{
    m_buffer.clear();
    m_errorBody.clear();
    m_streaming = false;
    m_chatToolCalls.clear();
    QNetworkRequest request = requestFor(m_config, m_config.chatCompletions ? QStringLiteral("chat/completions") : QStringLiteral("responses"));
    request.setRawHeader("Accept", "text/event-stream");
    LiveEvents::end(std::exchange(m_retrySpan, 0), 1);
    const qint64 serializeNs = m_tracing ? LiveEvents::nowNs() : -1;
    const QByteArray payload = QJsonDocument(m_body).toJson(QJsonDocument::Compact);
    if (m_tracing) {
        LiveEvents::span(QStringLiteral("ai"), QStringLiteral("request-serialize"), serializeNs, LiveEvents::nowNs(), 1,
                         {{QStringLiteral("bytes"), payload.size()}}, m_traceParent);
        ++m_stats.attempts;
        m_stats.bytesSent += payload.size();
        m_attemptBytes = 0;
        m_lastEventNs = -1;
        m_attemptSpan = LiveEvents::begin(QStringLiteral("ai"), QStringLiteral("http-attempt"), {
            {QStringLiteral("endpoint"), m_config.chatCompletions ? QStringLiteral("chat-completions") : QStringLiteral("responses")},
            {QStringLiteral("bytesSent"), payload.size()},
        }, m_traceParent);
    }
    if (m_config.resendUnanswered) {
        m_reply = m_network->post(request, payload);
    } else {
        auto *body = new SingleUseBody(payload);
        m_reply = m_network->post(request, body);
        body->setParent(m_reply);
    }
    // Qt says when it starts writing the request (HTTP/1 and HTTP/2). Which
    // error a connection that never opened ends with differs by platform.
    m_requestSent = false;
    connect(m_reply, &QNetworkReply::requestSent, this, [this]() { m_requestSent = true; });
    connect(m_reply, &QNetworkReply::readyRead, this, &OpenAIResponseStream::handleData);
    connect(m_reply, &QNetworkReply::finished, this, &OpenAIResponseStream::handleFinished);
}

void OpenAIResponseStream::retryOrFail(const QString &message, int retryAfterMs)
{
    if (m_attempt >= maximumRetries || m_streaming) {
        m_done = true;
        emit failed(message);
        return;
    }

    if (m_tracing) {
        m_retrySpan = LiveEvents::begin(QStringLiteral("ai"), QStringLiteral("retry-wait"), {
            {QStringLiteral("waitMs"), retryAfterMs},
            {QStringLiteral("afterAttempt"), m_attempt + 1},
        }, m_traceParent);
    }
    ++m_attempt;

    if (!m_retryTimer) {
        m_retryTimer = new QTimer(this);
        m_retryTimer->setSingleShot(true);
        connect(m_retryTimer, &QTimer::timeout, this, &OpenAIResponseStream::send);
    }

    m_retryTimer->start(retryAfterMs);
}

void OpenAIResponseStream::handleData()
{
    if (!m_reply || m_done) {
        return;
    }

    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray chunk = m_reply->readAll();

    if (m_tracing && !chunk.isEmpty()) {
        if (m_attemptBytes == 0 && m_attemptSpan) {
            LiveEvents::marker(QStringLiteral("ai"), QStringLiteral("first-byte"), {{QStringLiteral("status"), status}}, -1, m_attemptSpan);
            if (status >= 200 && status < 300) {
                m_stats.firstByteNs = LiveEvents::nowNs();
            }
        }
        m_attemptBytes += chunk.size();
        m_stats.bytesReceived += chunk.size();
    }

    if (status < 200 || status >= 300) {
        m_errorBody += chunk;
        return;
    }

    m_streaming = true;
    m_buffer += chunk;
    m_buffer.replace("\r\n", "\n");
    qsizetype boundary = m_buffer.indexOf("\n\n");

    while (boundary >= 0 && !m_done) {
        const QByteArray block = m_buffer.left(boundary);
        m_buffer.remove(0, boundary + 2);
        handleBlock(block);
        boundary = m_buffer.indexOf("\n\n");
    }
}

void OpenAIResponseStream::handleBlock(const QByteArray &block)
{
    QByteArray data;

    for (const QByteArray &line : block.split('\n')) {
        if (line.startsWith("data:")) {
            QByteArray value = line.mid(5);

            if (value.startsWith(' ')) {
                value.remove(0, 1);
            }

            data += data.isEmpty() ? value : "\n" + value;
        }
    }

    if (data.isEmpty() || data == "[DONE]") {
        return;
    }

    const QJsonObject event = QJsonDocument::fromJson(data).object();
    if (m_tracing) {
        const QString type = event.value(QStringLiteral("type")).toString();
        bool delta = type == QStringLiteral("response.output_text.delta") || type == QStringLiteral("response.refusal.delta");
        if (m_config.chatCompletions) {
            const QJsonValue content = event.value(QStringLiteral("choices")).toArray().at(0).toObject()
                .value(QStringLiteral("delta")).toObject().value(QStringLiteral("content"));
            delta = content.isString() && !content.toString().isEmpty();
        }
        noteEvent(delta);
    }

    // Token usage, only as the provider reports it. Read on every stream:
    // delegated tasks pay for their rounds with it (Orchestration).
    {
        const QJsonObject usage = m_config.chatCompletions
            ? event.value(QStringLiteral("usage")).toObject()
            : event.value(QStringLiteral("response")).toObject().value(QStringLiteral("usage")).toObject();
        if (!usage.isEmpty()) {
            const QJsonValue in = usage.value(m_config.chatCompletions ? QStringLiteral("prompt_tokens") : QStringLiteral("input_tokens"));
            const QJsonValue out = usage.value(m_config.chatCompletions ? QStringLiteral("completion_tokens") : QStringLiteral("output_tokens"));
            if (in.isDouble()) {
                m_stats.inputTokens = in.toInt();
            }
            if (out.isDouble()) {
                m_stats.outputTokens = out.toInt();
            }
            const QJsonValue cached = usage.value(m_config.chatCompletions ? QStringLiteral("prompt_tokens_details") : QStringLiteral("input_tokens_details"))
                                          .toObject().value(QStringLiteral("cached_tokens"));
            if (cached.isDouble()) {
                m_stats.cachedTokens = cached.toInt();
            }
        }
    }

    if (event.value(QStringLiteral("error")).isObject()) {
        // The SDK throws APIError(undefined, data.error) for these.
        const QJsonObject error = event.value(QStringLiteral("error")).toObject();
        m_done = true;
        if (m_tracing) {
            const int status = m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : m_stats.status;
            endAttempt(0, {{QStringLiteral("status"), status}, {QStringLiteral("error"), QStringLiteral("stream-error-event")}});
        }
        emit failed(SecretRedaction::redact(
            error.value(QStringLiteral("message")).isString()
                ? error.value(QStringLiteral("message")).toString()
                : QString::fromUtf8(QJsonDocument(error).toJson(QJsonDocument::Compact)),
            {m_config.apiKey}
        ));
        return;
    }

    if (m_config.chatCompletions) {
        handleChatChunk(event);
        return;
    }

    const QString responseId = event.value(QStringLiteral("response")).toObject().value(QStringLiteral("id")).toString();

    if (!responseId.isEmpty()) {
        m_responseId = responseId;
    }

    const QString type = event.value(QStringLiteral("type")).toString();

    if (type == QStringLiteral("response.output_text.delta") || type == QStringLiteral("response.refusal.delta")) {
        emit textDelta(event.value(QStringLiteral("delta")).toString());
        return;
    }

    if (type != QStringLiteral("response.output_item.done")) {
        return;
    }

    const QJsonObject item = event.value(QStringLiteral("item")).toObject();
    emit outputItem(item);

    if (item.value(QStringLiteral("type")).toString() != QStringLiteral("function_call")
        || item.value(QStringLiteral("call_id")).toString().isEmpty() || item.value(QStringLiteral("name")).toString().isEmpty()) {
        return;
    }

    emit functionCall({
        {QStringLiteral("callId"), item.value(QStringLiteral("call_id")).toString()},
        {QStringLiteral("name"), item.value(QStringLiteral("name")).toString()},
        {QStringLiteral("arguments"),
         item.value(QStringLiteral("arguments")).isString() ? item.value(QStringLiteral("arguments")).toString() : QStringLiteral("{}")},
    });
}

void OpenAIResponseStream::handleFinished()
{
    QNetworkReply *reply = m_reply;

    if (!reply || m_done) {
        return;
    }

    handleData();
    reply->deleteLater();
    m_reply = nullptr;

    if (m_done) {
        return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    m_stats.status = status;
    m_stats.reachedProvider = m_requestSent || status != 0;
    // A transfer timeout aborts the reply with OperationCanceledError; our
    // own abort() disconnects first, so it never gets here.
    const auto networkError = [reply]() {
        switch (reply->error()) {
        case QNetworkReply::OperationCanceledError:
        case QNetworkReply::TimeoutError:
            return QStringLiteral("timeout");
        case QNetworkReply::ConnectionRefusedError:
            return QStringLiteral("connection-refused");
        case QNetworkReply::RemoteHostClosedError:
            return QStringLiteral("remote-closed");
        case QNetworkReply::HostNotFoundError:
            return QStringLiteral("host-not-found");
        case QNetworkReply::SslHandshakeFailedError:
            return QStringLiteral("tls-failed");
        default:
            return QStringLiteral("network-error");
        }
    };

    if (status == 0 && m_stats.reachedProvider && !m_config.resendUnanswered) {
        m_done = true;
        if (m_tracing) {
            endAttempt(0, {{QStringLiteral("status"), 0}, {QStringLiteral("error"), networkError()}, {QStringLiteral("retry"), false}});
        }
        emit failed(networkFailureMessage(reply));
        return;
    }

    if (status == 0) {
        const int waitMs = retryDelayMs(nullptr, m_attempt);
        if (m_tracing) {
            const bool retrying = m_attempt < maximumRetries && !m_streaming;
            endAttempt(0, {{QStringLiteral("status"), 0}, {QStringLiteral("error"), networkError()}, {QStringLiteral("retry"), retrying}});
        }
        retryOrFail(networkFailureMessage(reply), waitMs);
        return;
    }

    if (status < 200 || status >= 300) {
        m_errorBody += reply->readAll();
        const QString message = SecretRedaction::redact(AIProvider::errorMessageFor(status, m_errorBody), {m_config.apiKey});
        const QByteArray shouldRetry = reply->rawHeader("x-should-retry");
        const bool retry = shouldRetry == "true" || (shouldRetry != "false" && retryableStatus(status));

        if (m_tracing) {
            endAttempt(0, {{QStringLiteral("status"), status}, {QStringLiteral("error"), QStringLiteral("http-status")},
                           {QStringLiteral("retry"), retry && m_attempt < maximumRetries && !m_streaming}});
        }

        if (retry) {
            retryOrFail(message, retryDelayMs(reply, m_attempt));
        } else {
            m_done = true;
            emit failed(message);
        }

        return;
    }

    if (reply->error() != QNetworkReply::NoError) {
        m_done = true;
        if (m_tracing) {
            endAttempt(0, {{QStringLiteral("status"), status}, {QStringLiteral("error"), networkError()}, {QStringLiteral("interrupted"), m_streaming}});
        }
        emit failed(networkFailureMessage(reply));
        return;
    }

    if (!m_buffer.trimmed().isEmpty()) {
        handleBlock(m_buffer);
        m_buffer.clear();
    }

    if (!m_done) {
        m_done = true;
        if (m_tracing) {
            endAttempt(1, {{QStringLiteral("status"), status}, {QStringLiteral("events"), m_stats.events}});
        }

        if (m_config.chatCompletions) {
            emitChatToolCalls();

            if (m_responseId.isEmpty()) {
                m_responseId = QStringLiteral("chat-completion");
            }
        }

        emit finished(m_responseId);
    }
}

void OpenAIResponseStream::handleChatChunk(const QJsonObject &chunk)
{
    if (chunk.value(QStringLiteral("id")).isString() && !chunk.value(QStringLiteral("id")).toString().isEmpty()) {
        m_responseId = chunk.value(QStringLiteral("id")).toString();
    }

    const QJsonArray choices = chunk.value(QStringLiteral("choices")).toArray();

    if (choices.isEmpty()) {
        return;
    }

    const QJsonObject delta = choices.first().toObject().value(QStringLiteral("delta")).toObject();
    const QJsonValue content = delta.value(QStringLiteral("content"));

    if (content.isString() && !content.toString().isEmpty()) {
        emit textDelta(content.toString());
    }

    const QJsonArray toolCalls = delta.value(QStringLiteral("tool_calls")).toArray();

    for (qsizetype position = 0; position < toolCalls.size(); ++position) {
        const QJsonObject call = toolCalls.at(position).toObject();
        const int index = call.value(QStringLiteral("index")).isDouble() ? call.value(QStringLiteral("index")).toInt() : static_cast<int>(position);
        QVariantMap &pending = m_chatToolCalls[index];
        const QJsonObject function = call.value(QStringLiteral("function")).toObject();

        if (call.value(QStringLiteral("id")).isString() && !call.value(QStringLiteral("id")).toString().isEmpty()) {
            pending.insert(QStringLiteral("callId"), call.value(QStringLiteral("id")).toString());
        }

        if (function.value(QStringLiteral("name")).isString() && !function.value(QStringLiteral("name")).toString().isEmpty()) {
            pending.insert(QStringLiteral("name"), function.value(QStringLiteral("name")).toString());
        }

        const QJsonValue arguments = function.value(QStringLiteral("arguments"));

        if (arguments.isString()) {
            pending.insert(QStringLiteral("arguments"), pending.value(QStringLiteral("arguments")).toString() + arguments.toString());
        } else if (arguments.isObject()) {
            // Some servers send the arguments as an object in one piece.
            pending.insert(QStringLiteral("arguments"), QString::fromUtf8(QJsonDocument(arguments.toObject()).toJson(QJsonDocument::Compact)));
        }
    }
}

void OpenAIResponseStream::emitChatToolCalls()
{
    const QMap<int, QVariantMap> calls = std::exchange(m_chatToolCalls, {});

    for (auto iterator = calls.cbegin(); iterator != calls.cend(); ++iterator) {
        QVariantMap call = iterator.value();

        if (call.value(QStringLiteral("name")).toString().isEmpty()) {
            continue;
        }

        if (call.value(QStringLiteral("callId")).toString().isEmpty()) {
            call.insert(QStringLiteral("callId"), QStringLiteral("call_%1").arg(iterator.key()));
        }

        if (call.value(QStringLiteral("arguments")).toString().trimmed().isEmpty()) {
            call.insert(QStringLiteral("arguments"), QStringLiteral("{}"));
        }

        emit functionCall(call);
    }
}

OpenAIModelList::OpenAIModelList(QNetworkAccessManager *network, AIProvider::OpenAIConfig config, QObject *parent)
    : QObject(parent)
    , m_network(network)
    , m_config(std::move(config))
{
}

void OpenAIModelList::start()
{
    // A key never travels in the clear to another computer, whoever asked
    // for the model list.
    if (!m_config.apiKey.isEmpty() && CredentialCheck::isInsecureRemoteUrl(m_config.baseUrl)) {
        QMetaObject::invokeMethod(this, [this]() {
            emit failed(QStringLiteral("%1 doesn't use https, so Archivist won't send a key there.").arg(m_config.baseUrl.host()));
        }, Qt::QueuedConnection);
        return;
    }

    const int timeoutMs = isLoopbackHost(m_config.baseUrl.host()) ? localModelListTimeoutMs : remoteModelListTimeoutMs;
    m_reply = m_network->get(AIProvider::jsonRequest(m_config, QStringLiteral("models"), timeoutMs));
    connect(m_reply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_reply;

        if (!reply) {
            return;
        }

        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();

        if (status == 0) {
            emit failed(networkFailureMessage(reply));
            return;
        }

        if (status < 200 || status >= 300) {
            emit failed(SecretRedaction::redact(AIProvider::errorMessageFor(status, body), {m_config.apiKey}));
            return;
        }

        QVariantList models;

        for (const QJsonValue &value : QJsonDocument::fromJson(body).object().value(QStringLiteral("data")).toArray()) {
            const QJsonObject model = value.toObject();
            const QJsonValue created = model.value(QStringLiteral("created"));
            const QJsonValue ownedBy = model.value(QStringLiteral("owned_by"));
            models.append(QVariantMap{
                {QStringLiteral("modelId"), model.value(QStringLiteral("id")).toString()},
                {QStringLiteral("createdAt"),
                 created.isDouble()
                     ? QVariant(QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(created.toDouble() * 1000)).toUTC().toString(
                         QStringLiteral("yyyy-MM-dd'T'HH:mm:ss.zzz'Z'")
                     ))
                     : QVariant::fromValue(nullptr)},
                {QStringLiteral("ownedBy"), ownedBy.isString() ? QVariant(ownedBy.toString()) : QVariant::fromValue(nullptr)},
            });
        }

        emit finished(models);
    });
}

void OpenAIModelList::abort()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }
}
