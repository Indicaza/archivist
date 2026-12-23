#include "task_model.h"

#include <utility>

ProviderTaskModel::ProviderTaskModel(QNetworkAccessManager *network, QString databasePath, QObject *parent)
    : ProviderTaskModel(
          network,
          [databasePath = std::move(databasePath)](const QString &provider) { return AIProvider::configFor(provider, databasePath); },
          parent
      )
{
}

ProviderTaskModel::ProviderTaskModel(QNetworkAccessManager *network, Connections connections, QObject *parent)
    : TaskModel(parent)
    , m_network(network)
    , m_connections(std::move(connections))
{
}

ProviderTaskModel::~ProviderTaskModel()
{
    abort();
}

void ProviderTaskModel::deliver(const Outcome &outcome)
{
    if (Callback done = std::exchange(m_done, nullptr)) {
        done(outcome);
    }
}

void ProviderTaskModel::send(const QString &provider, const QJsonObject &body, Callback done)
{
    m_done = std::move(done);
    m_text.clear();
    m_toolCalls.clear();
    m_outputItems = {};

    if (!AIProvider::isKnownProvider(provider)) {
        deliver({false, {}, -1, -1, QStringLiteral("Unknown provider \"%1\".").arg(provider)});
        return;
    }

    AIProvider::OpenAIConfig config = m_connections(provider);
    // One reservation pays for one billable request: a paid one that went
    // unanswered is charged and retried by the task, not resent here.
    config.resendUnanswered = !AIProvider::isPaid(provider);
    if (config.apiKey.isEmpty() && !config.chatCompletions) {
        deliver({false, {}, -1, -1, QStringLiteral("%1 has no API key.").arg(AIProvider::displayName(provider))});
        return;
    }

    m_stream = new OpenAIResponseStream(m_network, config, body, this);
    connect(m_stream, &OpenAIResponseStream::textDelta, this, [this](const QString &delta) { m_text += delta; });
    connect(m_stream, &OpenAIResponseStream::functionCall, this, [this](const QVariantMap &call) { m_toolCalls.append(call); });
    connect(m_stream, &OpenAIResponseStream::outputItem, this, [this](const QJsonObject &item) { m_outputItems.append(item); });
    connect(m_stream, &OpenAIResponseStream::finished, this, [this](const QString &) {
        const StreamStats stats = m_stream ? m_stream->stats() : StreamStats{};
        if (m_stream) {
            m_stream->deleteLater();
        }
        deliver({true, m_text, stats.inputTokens, stats.outputTokens, {}, m_toolCalls, m_outputItems});
    });
    connect(m_stream, &OpenAIResponseStream::failed, this, [this](const QString &message) {
        const StreamStats stats = m_stream ? m_stream->stats() : StreamStats{};
        if (m_stream) {
            m_stream->deleteLater();
        }
        Outcome outcome{false, m_text, stats.inputTokens, stats.outputTokens, message};
        // An HTTP error is a refusal, which isn't billed.
        outcome.mayBeBilled = stats.reachedProvider && stats.status < 400;
        deliver(outcome);
    });
    m_stream->start();
}

void ProviderTaskModel::abort()
{
    m_done = nullptr;
    if (m_stream) {
        m_stream->disconnect(this);
        m_stream->abort();
        m_stream->deleteLater();
    }
}
