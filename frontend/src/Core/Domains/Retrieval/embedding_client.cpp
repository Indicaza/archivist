#include "embedding_client.h"

#include "vector_codec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <algorithm>

namespace Retrieval
{
OpenAIEmbeddingClient::OpenAIEmbeddingClient(
    QNetworkAccessManager *network,
    std::function<AIProvider::OpenAIConfig()> configSource,
    int timeoutMs,
    QObject *parent
)
    : QObject(parent)
    , m_network(network)
    , m_configSource(std::move(configSource))
    , m_timeoutMs(timeoutMs)
{
}

OpenAIEmbeddingClient::~OpenAIEmbeddingClient()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
    }
}

void OpenAIEmbeddingClient::deliver(const EmbeddingResult &result)
{
    Callback done = std::exchange(m_done, nullptr);

    if (done) {
        done(result);
    }
}

AIProvider::OpenAIConfig embeddingConnection(const EmbeddingConfig &config, const QString &databasePath)
{
    if (config.provider != localEmbeddingProvider) {
        return AIProvider::openAIConfig(databasePath);
    }
    // Through configFor, so a connection override (the Intelligence Lab's
    // gateway) applies to local embeddings too.
    AIProvider::OpenAIConfig connection = AIProvider::configFor(AIProvider::localProvider, databasePath);
    const QString url = localEmbeddingUrl();
    if (!url.isEmpty() && connection.baseUrl == AIProvider::localConfig().baseUrl) {
        connection.baseUrl = QUrl(url);
    }
    return connection;
}

EmbeddingResult::Error classifyEmbeddingFailure(int status, const QString &message)
{
    const QString text = message.toLower();
    const bool aboutLength = text.contains(QStringLiteral("maximum context length")) || text.contains(QStringLiteral("context length"))
                          || text.contains(QStringLiteral("too large")) || text.contains(QStringLiteral("too long"))
                          || text.contains(QStringLiteral("too many tokens")) || text.contains(QStringLiteral("physical batch size"))
                          || text.contains(QStringLiteral("exceeds")) || text.contains(QStringLiteral("input length"));

    if (status == 429) {
        return EmbeddingResult::Error::RateLimited;
    }

    if (status == 401 || status == 403) {
        return EmbeddingResult::Error::Unauthorized;
    }

    if (status == 413 || aboutLength) {
        return EmbeddingResult::Error::InputRejected;
    }

    if (status == 404 || (status >= 400 && status < 500 && text.contains(QStringLiteral("model")) && (text.contains(QStringLiteral("not found")) || text.contains(QStringLiteral("does not exist")) || text.contains(QStringLiteral("not exist"))))) {
        return EmbeddingResult::Error::Configuration;
    }

    if (AIProvider::isRetryableStatus(status)) {
        return EmbeddingResult::Error::Server;
    }

    return EmbeddingResult::Error::InvalidRequest;
}

void OpenAIEmbeddingClient::embed(const QStringList &inputs, const EmbeddingConfig &config, Callback done)
{
    m_done = std::move(done);
    const AIProvider::OpenAIConfig provider = m_configSource ? m_configSource() : AIProvider::OpenAIConfig{};

    const bool local = config.provider == localEmbeddingProvider;
    if (provider.apiKey.isEmpty() && !local) {
        QTimer::singleShot(0, this, [this]() {
            EmbeddingResult result;
            result.error = EmbeddingResult::Error::NotConfigured;
            result.message = QStringLiteral("No OpenAI API key is configured, so semantic indexing is waiting.");
            deliver(result);
        });
        return;
    }

    QJsonArray input;

    for (const QString &text : inputs) {
        input.append(text.left(config.maxInputCharacters));
    }

    QJsonObject body{
        {QStringLiteral("model"), config.model},
        {QStringLiteral("input"), input},
        {QStringLiteral("encoding_format"), QStringLiteral("float")},
    };
    // Only OpenAI's models shorten vectors on request; a local model answers
    // in its own size, which the reply check below compares.
    if (!local) {
        body.insert(QStringLiteral("dimensions"), config.dimensions);
    }
    const int expected = static_cast<int>(inputs.size());
    const int dimensions = config.dimensions;
    m_reply = m_network->post(AIProvider::jsonRequest(provider, QStringLiteral("embeddings"), m_timeoutMs), QJsonDocument(body).toJson(QJsonDocument::Compact));
    QNetworkReply *reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, expected, dimensions]() {
        reply->deleteLater();

        if (reply != m_reply) {
            return;
        }

        m_reply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray payload = reply->readAll();
        EmbeddingResult result;
        result.status = status;

        if (status == 0) {
            result.error = EmbeddingResult::Error::Network;
            result.timedOut = reply->error() == QNetworkReply::TimeoutError || reply->error() == QNetworkReply::OperationCanceledError;
            result.message = AIProvider::networkFailureFor(reply);
            deliver(result);
            return;
        }

        if (status < 200 || status >= 300) {
            result.message = AIProvider::errorMessageFor(status, payload);
            result.retryAfterMs = 0;

            result.error = classifyEmbeddingFailure(status, result.message);

            if (result.retryable() && (reply->hasRawHeader("retry-after-ms") || reply->hasRawHeader("retry-after"))) {
                result.retryAfterMs = AIProvider::retryDelayFor(reply, 0);
            }

            deliver(result);
            return;
        }

        result = parseResponse(payload, expected, dimensions);
        result.status = status;
        deliver(result);
    });
}

void OpenAIEmbeddingClient::cancel()
{
    if (m_reply) {
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }

    if (m_done) {
        EmbeddingResult result;
        result.error = EmbeddingResult::Error::Cancelled;
        result.message = QStringLiteral("Cancelled.");
        deliver(result);
    }
}

EmbeddingResult OpenAIEmbeddingClient::parseResponse(const QByteArray &body, int expectedCount, int dimensions)
{
    EmbeddingResult result;
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonArray data = root.value(QStringLiteral("data")).toArray();
    const auto invalid = [&](const QString &message) {
        EmbeddingResult failure;
        failure.error = EmbeddingResult::Error::Malformed;
        failure.message = message;
        return failure;
    };

    if (data.size() != expectedCount) {
        return invalid(QStringLiteral("The embedding provider returned %1 embeddings for %2 inputs.").arg(data.size()).arg(expectedCount));
    }

    QList<QVector<float>> vectors(expectedCount);
    QList<bool> seen(expectedCount, false);

    for (const QJsonValue &value : data) {
        const QJsonObject item = value.toObject();
        const int index = item.value(QStringLiteral("index")).toInt(-1);
        const QJsonArray embedding = item.value(QStringLiteral("embedding")).toArray();

        if (index < 0 || index >= expectedCount || seen.at(index)) {
            return invalid(QStringLiteral("The embedding provider returned an embedding with an unexpected index."));
        }

        if (embedding.size() != dimensions) {
            EmbeddingResult mismatch = invalid(QStringLiteral("The embedding model returned %1-dimension vectors, but Archivist is set to %2. "
                                                              "Set the dimensions to %1 in Settings > Search (or choose the model they belong to).")
                                                   .arg(embedding.size())
                                                   .arg(dimensions));
            mismatch.error = EmbeddingResult::Error::Configuration;
            return mismatch;
        }

        QVector<float> vector(dimensions);

        for (int position = 0; position < dimensions; ++position) {
            vector[position] = static_cast<float>(embedding.at(position).toDouble());
        }

        vectors[index] = VectorCodec::normalized(std::move(vector));
        seen[index] = true;
    }

    result.vectors = vectors;
    result.promptTokens = root.value(QStringLiteral("usage")).toObject().value(QStringLiteral("prompt_tokens")).toInt();
    return result;
}
}
