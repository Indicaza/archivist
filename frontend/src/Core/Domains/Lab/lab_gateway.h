#pragma once

#include "Core/Domains/AI/ai_provider.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTcpServer>
#include <QVariantMap>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QTcpSocket;

// Every provider request an experiment makes goes through the lab gateway
// (LAB.md, "Budgets and the gateway"): a loopback HTTP server inside the
// archivist-lab process that the trials' AI runtimes are pointed at by
// AIProvider::setConnectionOverride.
//
//   /mock/v1/responses        the scripted models (lab_mock_models.h)
//   /mock/v1/embeddings       the deterministic mock embedder
//   /forward/<provider>/v1/…  relayed to a real provider with a key the
//                             person explicitly lent this run
//
// Because it sits on the network path, limits are enforced here, outside
// any prompt: total requests, concurrent requests, tokens and spending (a
// request is refused unless its worst-case cost still fits, then settled
// with the usage the provider reports). It also records, per trial, exactly
// what each request sent, which is "what the model actually received".
//
// Each trial gets its own key (`lab-<session>-<trial>`); a request without
// this session's secret is refused, so nothing else on the machine can
// spend through it.
namespace Lab
{
struct Limits
{
    int maxRequests = 1000;
    int maxConcurrent = 2;
    qint64 maxTokens = 5'000'000;
    qint64 maxSpendMicros = 0;
};

struct Usage
{
    int requests = 0;
    int refused = 0;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    qint64 cachedTokens = 0;
    qint64 spentMicros = 0;     // settled at list prices: confirmed + unconfirmed
    qint64 confirmedMicros = 0; // from usage the provider reported
    qint64 unconfirmedMicros = 0; // booked at the worst case: no usage reported, or the request was aborted
    qint64 reservedMicros = 0;  // in flight, worst case
    qint64 reservedTokens = 0;  // in flight, worst case (input estimate + max output)
    int judgeRequests = 0;      // of `requests`, sent by the judge
    int embeddingRequests = 0;  // embedding calls (scripted, free; their tokens count)
    qint64 embeddingTokens = 0;
    // Requests whose provider reported no usage: charged at their worst
    // case, so the totals are an upper bound, not exact.
    int unreportedUsage = 0;
    QString stopReason;         // the first limit that refused a request

    [[nodiscard]] QVariantMap toVariant() const;
};

// One request a trial sent.
struct RecordedRequest
{
    QString route;       // mock | forward/<provider>
    QString endpoint;    // responses | embeddings | chat/completions | models
    QJsonObject body;
    int status = 0;
    bool refused = false;
    QString refusal;
    qint64 firstByteMs = -1;
    qint64 durationMs = 0;
    int inputTokens = 0;
    int outputTokens = 0;
    int cachedTokens = 0;
    bool usageReported = true; // false: the provider reported no usage, so the token counts above are unknown, not zero
    QString servedModel;       // the model the provider said answered (may differ from the one asked for)
    QString systemFingerprint; // the provider's build fingerprint, where it reports one
    QString text;        // the reply's text (scripted models; forwarded streams too)
};

class Gateway final : public QObject
{
    Q_OBJECT

public:
    explicit Gateway(QObject *parent = nullptr);
    ~Gateway() override;

    bool start(QString *error = nullptr);
    [[nodiscard]] quint16 port() const;

    void setLimits(const Limits &limits);
    // Simulated provider latency for the scripted models: a first token
    // after base + perKiloToken * input/1000 ms (plus seeded jitter), then
    // text in small pieces. 0 turns it off (tests).
    void setMockLatency(double scale);
    void setSeed(quint64 seed);

    // A real provider the person lent: requests to /forward/<provider>/ go
    // to `config.baseUrl` with `config.apiKey`. Never written anywhere.
    void setUpstream(const QString &provider, const AIProvider::OpenAIConfig &config);
    // Micro-USD per million tokens for a forwarded model; a forwarded
    // request at an unknown price is refused.
    using PriceLookup = std::function<std::optional<std::pair<qint64, qint64>>(const QString &provider, const QString &model)>;
    void setPriceLookup(PriceLookup lookup);

    // The connection a trial's runtime uses: route "mock" or
    // "forward/<provider>".
    [[nodiscard]] AIProvider::OpenAIConfig connectionFor(const QString &trialToken, const QString &route) const;

    // Everything the trial sent so far, and forget it.
    [[nodiscard]] QList<RecordedRequest> takeRecords(const QString &trialToken);
    // Requests from this trial that arrived but aren't recorded yet.
    [[nodiscard]] int openRequests(const QString &trialToken) const;
    [[nodiscard]] Usage usage() const;
    // Refuse everything from now on (cancellation, runtime limit), and abort
    // every request still waiting on a provider: each is charged at its
    // worst case, since the provider may have billed it.
    void close(const QString &reason);
    // The longest a provider may go without sending a byte before its
    // request is aborted (a hung provider can't stall a run). Default 120 s.
    void setRequestTimeout(int milliseconds);

    // A direct request from the engine (the judge), not from a runtime:
    // same limits, same recording under `trialToken`.
    void judge(const QString &trialToken, const QString &route, const QJsonObject &body, QObject *context,
               std::function<void(const QString &text, const QString &error)> done);

signals:
    void usageChanged();

private:
    struct Pending;
    void onConnection();
    void onReadyRead(QTcpSocket *socket);
    void dispatch(QTcpSocket *socket, const QByteArray &method, const QString &path, const QByteArray &authorization, const QByteArray &body);
    void serveMock(QTcpSocket *socket, const QString &trial, const QString &endpoint, const QJsonObject &body);
    void serveForward(QTcpSocket *socket, const QString &trial, const QString &provider, const QString &endpoint, const QJsonObject &body,
                      const QByteArray &raw);
    void refuse(QTcpSocket *socket, const QString &trial, const QString &route, const QString &endpoint, const QJsonObject &body, int status,
                const QString &message);
    // What admission set aside for one request until it settles.
    struct Reservation
    {
        qint64 micros = 0;
        qint64 tokens = 0;
    };
    enum class Kind { Model, Judge, Embedding };
    // Checks the limits against settled usage plus everything in flight and
    // reserves this request's worst case; returns a refusal reason or empty.
    QString admit(const QString &route, const QJsonObject &body, Reservation *reservation, Kind kind = Kind::Model);
    // Releases the reservation and books the reported usage; when the
    // provider reported none, books the reservation itself (worst case).
    void settle(const Reservation &reservation, int inputTokens, int outputTokens, int cachedTokens, const QString &route, const QString &model,
                bool reported = true);
    void record(const QString &trial, const RecordedRequest &request);
    void releaseSlot();
    void runQueued();

    QTcpServer m_server;
    QString m_secret;
    Limits m_limits;
    Usage m_usage;
    double m_latencyScale = 1.0;
    quint64 m_seed = 1;
    quint64 m_requestCounter = 0;
    bool m_closed = false;
    QString m_closeReason;
    int m_inFlight = 0;
    QList<std::function<void()>> m_queue;
    QHash<QString, AIProvider::OpenAIConfig> m_upstreams;
    PriceLookup m_prices;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QHash<QString, QList<RecordedRequest>> m_records;
    QHash<QString, int> m_open;
    mutable QMutex m_recordsMutex;
    QNetworkAccessManager *m_network = nullptr;
    QList<QPointer<QNetworkReply>> m_replies; // provider requests in flight
    int m_requestTimeoutMs = 120000;
    // A provider request with an explicit output cap (the reservation's
    // assumption), so the provider can't write past what was reserved.
    [[nodiscard]] QNetworkRequest providerRequest(const QUrl &url, const QString &apiKey) const;
    [[nodiscard]] QNetworkReply *post(const QNetworkRequest &request, const QByteArray &body);
};
}
