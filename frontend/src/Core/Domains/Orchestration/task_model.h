#pragma once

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
    };
    using Callback = std::function<void(const Outcome &)>;

    using QObject::QObject;
    ~TaskModel() override = default;

    // Calls `done` once, unless abort() comes first.
    virtual void send(const QString &provider, const QJsonObject &body, Callback done) = 0;
    virtual void abort() = 0;
};

// The real thing: a streamed request through AIProvider (OpenAI Responses,
// or Chat Completions for a local server), with its retries.
class ProviderTaskModel final : public TaskModel
{
public:
    ProviderTaskModel(QNetworkAccessManager *network, QString databasePath, QObject *parent = nullptr);
    ~ProviderTaskModel() override;

    void send(const QString &provider, const QJsonObject &body, Callback done) override;
    void abort() override;

private:
    void deliver(const Outcome &outcome);

    QNetworkAccessManager *m_network;
    QString m_databasePath;
    QPointer<OpenAIResponseStream> m_stream;
    QString m_text;
    QList<QVariantMap> m_toolCalls;
    Callback m_done;
};
