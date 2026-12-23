#pragma once

#include "Core/Domains/AI/ai_provider.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QVariantMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>

class QNetworkAccessManager;
class OpenAIResponseStream;

// One model request for a task round. The runner talks only to this, so
// tests drive it without a network and a provider can be swapped in.
class TaskModel : public QObject
{
public:
    struct Outcome
    {
        bool ok = false;
        QString text;
        // As the provider reported them; -1 when it didn't.
        int inputTokens = -1;
        int outputTokens = -1;
        QString message;
        // Tools the model asked to run this round: {callId, name,
        // arguments (raw JSON text)}. Empty when it answered.
        QList<QVariantMap> toolCalls;
        // The round's output exactly as the provider sent it, when the
        // next round must send it back (Responses API, reasoning included).
        // Lives only in the request; never recorded.
        QJsonArray outputItems;
        // A failed request the provider may have billed anyway: it was
        // received, and wasn't turned down (a timeout, a broken stream).
        bool mayBeBilled = false;
    };
    using Callback = std::function<void(const Outcome &)>;

    using QObject::QObject;
    ~TaskModel() override = default;

    // Calls `done` once, unless abort() comes first.
    virtual void send(const QString &provider, const QJsonObject &body, Callback done) = 0;
    virtual void abort() = 0;
};

// The real thing: a streamed request through AIProvider, with its retries.
// Which API it speaks follows from the connection, not from this class.
class ProviderTaskModel final : public TaskModel
{
public:
    // The configured connection for a provider: where to send and the key.
    using Connections = std::function<AIProvider::OpenAIConfig(const QString &provider)>;

    // The app's own connections, for the profile with this database.
    ProviderTaskModel(QNetworkAccessManager *network, QString databasePath, QObject *parent = nullptr);
    // Connections somebody else resolved (harness_connections.h).
    ProviderTaskModel(QNetworkAccessManager *network, Connections connections, QObject *parent = nullptr);
    ~ProviderTaskModel() override;

    void send(const QString &provider, const QJsonObject &body, Callback done) override;
    void abort() override;

private:
    void deliver(const Outcome &outcome);

    QNetworkAccessManager *m_network;
    Connections m_connections;
    QPointer<OpenAIResponseStream> m_stream;
    QString m_text;
    QList<QVariantMap> m_toolCalls;
    QJsonArray m_outputItems;
    Callback m_done;
};
