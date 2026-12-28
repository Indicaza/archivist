#include "Core/Domains/Lab/lab_gateway.h"

#include "Core/Domains/Lab/lab_mock_models.h"
#include "Core/Domains/Retrieval/embedding_config.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Lab
{
namespace
{
QByteArray sseEvent(const QJsonObject &event)
{
    return "event: " + event.value(QStringLiteral("type")).toString().toUtf8() + "\ndata: " + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
}

QByteArray httpHead(int status, const QByteArray &contentType, qint64 length)
{
    QByteArray reason = status == 200 ? "OK" : status == 403 ? "Forbidden" : status == 404 ? "Not Found" : status == 401 ? "Unauthorized" : "Error";
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\nContent-Type: " + contentType + "\r\n";
    if (length >= 0) {
        head += "Content-Length: " + QByteArray::number(length) + "\r\n";
    }
    head += "Connection: close\r\n\r\n";
    return head;
}

QByteArray errorBody(const QString &message, const QString &type)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("error"), QJsonObject{{QStringLiteral("message"), message}, {QStringLiteral("type"), type}}}})
        .toJson(QJsonDocument::Compact);
}

// A model's request may say how much it can write; the worst case of a
// request is its input estimate plus that many output tokens.
qint64 maxOutputOf(const QJsonObject &body)
{
    const QJsonValue value = body.contains(QStringLiteral("max_output_tokens")) ? body.value(QStringLiteral("max_output_tokens")) : body.value(QStringLiteral("max_tokens"));
    return value.isDouble() ? qint64(value.toDouble()) : 4096;
}

// A request to a real provider always names its output cap, the one the
// reservation assumed, so the provider can't write past what was reserved.
QJsonObject withOutputCap(QJsonObject body, const QString &endpoint)
{
    if (endpoint.startsWith(QStringLiteral("embeddings")) || endpoint == QStringLiteral("models")) {
        return body;
    }
    if (!body.value(QStringLiteral("max_output_tokens")).isDouble() && !body.value(QStringLiteral("max_tokens")).isDouble()) {
        body.insert(endpoint.startsWith(QStringLiteral("chat")) ? QStringLiteral("max_tokens") : QStringLiteral("max_output_tokens"), maxOutputOf(body));
    }
    return body;
}

struct MockResult
{
    int status = 200;
    QByteArray contentType;
    QList<QByteArray> chunks; // SSE events, or one JSON body
    QString text;
    int inputTokens = 0;
    int outputTokens = 0;
};

MockResult mockResponse(const QString &endpoint, const QJsonObject &body, quint64 counter)
{
    MockResult result;
    if (endpoint == QStringLiteral("embeddings")) {
        const int dimensions = body.value(QStringLiteral("dimensions")).toInt(Retrieval::currentEmbeddingConfig().dimensions);
        QJsonArray data;
        const QJsonArray inputs = body.value(QStringLiteral("input")).isArray() ? body.value(QStringLiteral("input")).toArray() : QJsonArray{body.value(QStringLiteral("input"))};
        int tokens = 0;
        for (int index = 0; index < inputs.size(); ++index) {
            const QVector<float> vector = Mock::embed(inputs.at(index).toString(), dimensions);
            QJsonArray values;
            for (const float value : vector) {
                values.append(double(value));
            }
            tokens += Mock::estimateTokens(inputs.at(index).toString());
            data.append(QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("embedding"), values}});
        }
        result.contentType = "application/json";
        result.chunks.append(QJsonDocument(QJsonObject{{QStringLiteral("data"), data}, {QStringLiteral("usage"), QJsonObject{{QStringLiteral("prompt_tokens"), tokens}}}})
                                 .toJson(QJsonDocument::Compact));
        result.inputTokens = tokens;
        return result;
    }
    if (endpoint == QStringLiteral("models")) {
        result.contentType = "application/json";
        result.chunks.append(R"({"object":"list","data":[]})");
        return result;
    }
    if (endpoint != QStringLiteral("responses")) {
        result.status = 404;
        result.contentType = "application/json";
        result.chunks.append(errorBody(QStringLiteral("The scripted provider answers /responses and /embeddings only."), QStringLiteral("not_found")));
        return result;
    }
    const QString model = body.value(QStringLiteral("model")).toString();
    const Mock::Reply reply = Mock::respond(model, body);
    result.text = reply.text;
    result.inputTokens = reply.inputTokens;
    result.outputTokens = reply.outputTokens;
    const QString responseId = QStringLiteral("resp_lab_%1").arg(counter);
    const QJsonObject usage{{QStringLiteral("input_tokens"), reply.inputTokens},
                            {QStringLiteral("output_tokens"), reply.outputTokens},
                            {QStringLiteral("input_tokens_details"), QJsonObject{{QStringLiteral("cached_tokens"), 0}}}};
    if (!body.value(QStringLiteral("stream")).toBool()) {
        QJsonArray output;
        if (!reply.functionCall.isEmpty()) {
            output.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call")}, {QStringLiteral("call_id"), QStringLiteral("call_%1").arg(counter)},
                                      {QStringLiteral("name"), reply.functionCall.value(QStringLiteral("name")).toString()},
                                      {QStringLiteral("arguments"), reply.functionCall.value(QStringLiteral("arguments")).toString()}});
        } else {
            output.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("message")}, {QStringLiteral("role"), QStringLiteral("assistant")},
                                      {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("output_text")}, {QStringLiteral("text"), reply.text}}}}});
        }
        result.contentType = "application/json";
        result.chunks.append(QJsonDocument(QJsonObject{{QStringLiteral("id"), responseId}, {QStringLiteral("output"), output}, {QStringLiteral("output_text"), reply.text},
                                                       {QStringLiteral("usage"), usage}})
                                 .toJson(QJsonDocument::Compact));
        return result;
    }
    result.contentType = "text/event-stream";
    result.chunks.append(sseEvent({{QStringLiteral("type"), QStringLiteral("response.created")}, {QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}));
    if (!reply.functionCall.isEmpty()) {
        result.chunks.append(sseEvent({{QStringLiteral("type"), QStringLiteral("response.output_item.done")},
                                       {QStringLiteral("item"), QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call")},
                                                                            {QStringLiteral("call_id"), QStringLiteral("call_%1").arg(counter)},
                                                                            {QStringLiteral("name"), reply.functionCall.value(QStringLiteral("name")).toString()},
                                                                            {QStringLiteral("arguments"), reply.functionCall.value(QStringLiteral("arguments")).toString()}}}}));
    } else {
        // Text in pieces of a few words, as a real stream arrives.
        const QStringList words = reply.text.split(QLatin1Char(' '));
        QString piece;
        for (int index = 0; index < words.size(); ++index) {
            piece += (index == 0 ? QString() : QStringLiteral(" ")) + words.at(index);
            if ((index + 1) % 6 == 0 || index + 1 == words.size()) {
                result.chunks.append(sseEvent({{QStringLiteral("type"), QStringLiteral("response.output_text.delta")}, {QStringLiteral("delta"), piece}}));
                piece.clear();
            }
        }
    }
    result.chunks.append(sseEvent({{QStringLiteral("type"), QStringLiteral("response.completed")},
                                   {QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}, {QStringLiteral("usage"), usage}}}}));
    return result;
}
// A scripted reply written in pieces, a gap apart. The gateway is the
// timer's context, so the reply always finishes (and frees its slot) even
// when the client hung up.
struct MockStream
{
    QPointer<QTcpSocket> socket;
    QList<QByteArray> chunks;
    int gapMs = 0;
    std::function<void()> finish;
    QObject *context = nullptr;
    bool done = false;
};

void pumpMockStream(const std::shared_ptr<MockStream> &stream)
{
    if (stream->done) {
        return;
    }
    if (!stream->socket || stream->chunks.isEmpty()) {
        stream->done = true;
        const auto finish = std::move(stream->finish);
        finish();
        return;
    }
    stream->socket->write(stream->chunks.takeFirst());
    if (stream->chunks.isEmpty()) {
        // Recorded as soon as the last byte is written: the client may
        // finish its turn (and the trial collect its records) right away.
        stream->done = true;
        const auto finish = std::move(stream->finish);
        finish();
        return;
    }
    QTimer::singleShot(stream->gapMs, stream->context, [stream]() { pumpMockStream(stream); });
}
} // namespace

QVariantMap Usage::toVariant() const
{
    return {
        {QStringLiteral("requests"), requests},
        {QStringLiteral("refused"), refused},
        {QStringLiteral("inputTokens"), inputTokens},
        {QStringLiteral("outputTokens"), outputTokens},
        {QStringLiteral("cachedTokens"), cachedTokens},
        {QStringLiteral("spentMicros"), spentMicros},
        {QStringLiteral("confirmedMicros"), confirmedMicros},
        {QStringLiteral("unconfirmedMicros"), unconfirmedMicros},
        {QStringLiteral("reservedMicros"), reservedMicros},
        {QStringLiteral("reservedTokens"), reservedTokens},
        {QStringLiteral("judgeRequests"), judgeRequests},
        {QStringLiteral("embeddingRequests"), embeddingRequests},
        {QStringLiteral("embeddingTokens"), embeddingTokens},
        {QStringLiteral("unreportedUsage"), unreportedUsage},
        {QStringLiteral("exact"), unreportedUsage == 0},
        {QStringLiteral("stopReason"), stopReason},
    };
}

Gateway::Gateway(QObject *parent)
    : QObject(parent)
    , m_secret(QUuid::createUuid().toString(QUuid::Id128).left(20))
    , m_network(new QNetworkAccessManager(this))
{
    connect(&m_server, &QTcpServer::newConnection, this, &Gateway::onConnection);
}

Gateway::~Gateway()
{
    // The server deletes its open sockets after m_buffers is gone, and a
    // connected socket emits disconnected as it is deleted.
    for (QTcpSocket *socket : m_server.findChildren<QTcpSocket *>()) {
        socket->disconnect(this);
    }
}

bool Gateway::start(QString *error)
{
    if (!m_server.listen(QHostAddress::LocalHost, 0)) {
        if (error) {
            *error = m_server.errorString();
        }
        return false;
    }
    return true;
}

quint16 Gateway::port() const
{
    return m_server.serverPort();
}

void Gateway::setLimits(const Limits &limits)
{
    m_limits = limits;
}

void Gateway::setMockLatency(double scale)
{
    m_latencyScale = std::max(0.0, scale);
}

void Gateway::setSeed(quint64 seed)
{
    m_seed = seed;
}

void Gateway::setUpstream(const QString &provider, const AIProvider::OpenAIConfig &config)
{
    m_upstreams.insert(provider, config);
}

void Gateway::setPriceLookup(PriceLookup lookup)
{
    m_prices = std::move(lookup);
}

AIProvider::OpenAIConfig Gateway::connectionFor(const QString &trialToken, const QString &route) const
{
    AIProvider::OpenAIConfig config;
    config.apiKey = QStringLiteral("lab-%1-%2").arg(m_secret, trialToken);
    config.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/%2/v1").arg(port()).arg(route));
    config.chatCompletions = false;
    // Work under a spending cap never resends a request that may have been billed.
    config.resendUnanswered = route == QStringLiteral("mock");
    return config;
}

int Gateway::openRequests(const QString &trialToken) const
{
    QMutexLocker locker(&m_recordsMutex);
    return m_open.value(trialToken);
}

QList<RecordedRequest> Gateway::takeRecords(const QString &trialToken)
{
    QMutexLocker locker(&m_recordsMutex);
    return m_records.take(trialToken);
}

Usage Gateway::usage() const
{
    return m_usage;
}

void Gateway::close(const QString &reason)
{
    m_closed = true;
    m_closeReason = reason;
    if (m_usage.stopReason.isEmpty()) {
        m_usage.stopReason = reason;
    }
    const QList<std::function<void()>> queued = std::exchange(m_queue, {});
    for (const auto &job : queued) {
        job(); // each re-checks m_closed and refuses
    }
    // Whatever still waits on a provider is aborted now, not when (or if)
    // the provider answers; each finishes as an error and is charged at its
    // worst case.
    const QList<QPointer<QNetworkReply>> replies = std::exchange(m_replies, {});
    for (const QPointer<QNetworkReply> &reply : replies) {
        if (reply && reply->isRunning()) {
            reply->abort();
        }
    }
}

void Gateway::setRequestTimeout(int milliseconds)
{
    m_requestTimeoutMs = std::max(100, milliseconds);
}

QNetworkRequest Gateway::providerRequest(const QUrl &url, const QString &apiKey) const
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
    }
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    // No byte for this long: aborted, so a hung provider can't stall a run.
    request.setTransferTimeout(m_requestTimeoutMs);
    return request;
}

QNetworkReply *Gateway::post(const QNetworkRequest &request, const QByteArray &body)
{
    QNetworkReply *reply = m_network->post(request, body);
    m_replies.removeIf([](const QPointer<QNetworkReply> &item) { return item.isNull(); });
    m_replies.append(reply);
    return reply;
}

void Gateway::onConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            m_buffers.remove(socket);
            socket->deleteLater();
        });
    }
}

void Gateway::onReadyRead(QTcpSocket *socket)
{
    QByteArray &data = m_buffers[socket];
    data += socket->readAll();
    const qsizetype headerEnd = data.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        return;
    }
    const QByteArray head = data.left(headerEnd);
    qsizetype length = 0;
    QByteArray authorization;
    for (const QByteArray &line : head.split('\n')) {
        const QByteArray lower = line.toLower();
        if (lower.startsWith("content-length:")) {
            length = line.mid(15).trimmed().toLongLong();
        } else if (lower.startsWith("authorization:")) {
            authorization = line.mid(14).trimmed();
        }
    }
    if (data.size() < headerEnd + 4 + length) {
        return;
    }
    const QByteArray body = data.mid(headerEnd + 4, length);
    data.clear();
    const QList<QByteArray> requestLine = head.left(head.indexOf('\r')).split(' ');
    dispatch(socket, requestLine.value(0), QString::fromUtf8(requestLine.value(1)), authorization, body);
}

void Gateway::dispatch(QTcpSocket *socket, const QByteArray &method, const QString &path, const QByteArray &authorization, const QByteArray &rawBody)
{
    // /mock/v1/<endpoint> or /forward/<provider>/v1/<endpoint>
    const QString prefix = QStringLiteral("Bearer lab-%1-").arg(m_secret);
    const QString auth = QString::fromUtf8(authorization);
    if (!auth.startsWith(prefix)) {
        socket->write(httpHead(401, "application/json", -1) + errorBody(QStringLiteral("Not a key of this experiment."), QStringLiteral("unauthorized")));
        socket->disconnectFromHost();
        return;
    }
    const QString trial = auth.mid(prefix.size());
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString route;
    QString endpoint;
    QString provider;
    if (parts.value(0) == QStringLiteral("mock") && parts.value(1) == QStringLiteral("v1")) {
        route = QStringLiteral("mock");
        endpoint = parts.mid(2).join(QLatin1Char('/'));
    } else if (parts.value(0) == QStringLiteral("forward") && parts.value(2) == QStringLiteral("v1")) {
        provider = parts.value(1);
        route = QStringLiteral("forward/") + provider;
        endpoint = parts.mid(3).join(QLatin1Char('/'));
    } else {
        socket->write(httpHead(404, "application/json", -1) + errorBody(QStringLiteral("Unknown route."), QStringLiteral("not_found")));
        socket->disconnectFromHost();
        return;
    }
    {
        QMutexLocker locker(&m_recordsMutex);
        ++m_open[trial];
    }
    const QJsonObject body = QJsonDocument::fromJson(rawBody).object();
    if (method == "GET") {
        serveMock(socket, trial, QStringLiteral("models"), {});
        return;
    }
    // Embeddings are always the deterministic mock (LAB.md, "Limits"), but
    // they are admitted and counted like everything else: refused after a
    // cancellation, and their tokens count toward the token limit.
    if (endpoint == QStringLiteral("embeddings")) {
        Reservation reservation;
        const QString refusal = admit(route, body, &reservation, Kind::Embedding);
        if (!refusal.isEmpty()) {
            refuse(socket, trial, route, endpoint, body, 403, refusal);
            return;
        }
        m_usage.reservedTokens = std::max<qint64>(0, m_usage.reservedTokens - reservation.tokens);
        m_usage.embeddingTokens += reservation.tokens;
        serveMock(socket, trial, endpoint, body);
        return;
    }
    QPointer<QTcpSocket> guarded(socket);
    auto job = [this, guarded, trial, route, provider, endpoint, body, rawBody]() {
        if (!guarded) {
            return;
        }
        Reservation reservation;
        const QString refusal = admit(route, body, &reservation);
        if (!refusal.isEmpty()) {
            refuse(guarded, trial, route, endpoint, body, 403, refusal);
            return;
        }
        ++m_inFlight;
        if (route == QStringLiteral("mock")) {
            guarded->setProperty("labReservedTokens", reservation.tokens);
            guarded->setProperty("labHoldsSlot", true);
            serveMock(guarded, trial, endpoint, body);
        } else {
            guarded->setProperty("labReservation", reservation.micros);
            guarded->setProperty("labReservedTokens", reservation.tokens);
            serveForward(guarded, trial, provider, endpoint, body, rawBody);
        }
    };
    if (!m_closed && m_inFlight >= m_limits.maxConcurrent) {
        m_queue.append(job);
        return;
    }
    job();
}

QString Gateway::admit(const QString &route, const QJsonObject &body, Reservation *reservation, Kind kind)
{
    *reservation = {};
    QString reason;
    // The worst case this request can add: its input (estimated from the
    // body) plus the most output it may ask for. Embeddings produce none.
    // A real provider's input is estimated at one token per byte of the
    // request, an upper bound for byte-level tokenizers, so a reservation
    // never undercounts; the scripted models count their own way.
    const QByteArray compact = QJsonDocument(body).toJson(QJsonDocument::Compact);
    const qint64 input = route.startsWith(QStringLiteral("forward/")) ? qint64(compact.size()) : Mock::estimateTokens(QString::fromUtf8(compact));
    const qint64 worstTokens = input + (kind == Kind::Embedding ? 0 : maxOutputOf(body));
    const qint64 committedTokens = m_usage.inputTokens + m_usage.outputTokens + m_usage.embeddingTokens + m_usage.reservedTokens;
    if (m_closed) {
        reason = m_closeReason.isEmpty() ? QStringLiteral("The experiment has stopped.") : m_closeReason;
    } else if (kind != Kind::Embedding && m_usage.requests >= m_limits.maxRequests) {
        reason = QStringLiteral("The experiment's request limit (%1) is reached.").arg(m_limits.maxRequests);
    } else if (committedTokens + worstTokens > m_limits.maxTokens) {
        // Counted with what is in flight, so concurrent requests can't
        // together pass the limit that each alone would fit.
        reason = QStringLiteral("The experiment's token limit (%1) can't fit this request (up to %2 tokens; %3 used or in flight).")
                     .arg(m_limits.maxTokens)
                     .arg(worstTokens)
                     .arg(committedTokens);
    } else if (route.startsWith(QStringLiteral("forward/"))) {
        const QString provider = route.mid(8);
        const QString model = body.value(QStringLiteral("model")).toString();
        const auto price = m_prices ? m_prices(provider, model) : std::nullopt;
        const bool free = provider == QStringLiteral("local");
        if (!free && !price) {
            reason = QStringLiteral("No known price for %1/%2, so the request could cost anything.").arg(provider, model);
        } else if (!free) {
            const qint64 worst = (input * price->first + maxOutputOf(body) * price->second + 999'999) / 1'000'000;
            if (m_usage.spentMicros + m_usage.reservedMicros + worst > m_limits.maxSpendMicros) {
                reason = QStringLiteral("The request could cost up to $%1, more than is left of the experiment's $%2 limit.")
                             .arg(double(worst) / 1e6, 0, 'f', 4)
                             .arg(double(m_limits.maxSpendMicros) / 1e6, 0, 'f', 2);
            } else {
                reservation->micros = worst;
            }
        }
    }
    if (!reason.isEmpty()) {
        m_usage.refused += 1;
        if (m_usage.stopReason.isEmpty()) {
            m_usage.stopReason = reason;
        }
        emit usageChanged();
        return reason;
    }
    reservation->tokens = worstTokens;
    m_usage.reservedMicros += reservation->micros;
    m_usage.reservedTokens += reservation->tokens;
    if (kind == Kind::Embedding) {
        m_usage.embeddingRequests += 1;
    } else {
        m_usage.requests += 1;
        m_usage.judgeRequests += kind == Kind::Judge ? 1 : 0;
    }
    emit usageChanged();
    return {};
}

void Gateway::settle(const Reservation &reservation, int inputTokens, int outputTokens, int cachedTokens, const QString &route, const QString &model, bool reported)
{
    m_usage.reservedMicros = std::max<qint64>(0, m_usage.reservedMicros - reservation.micros);
    m_usage.reservedTokens = std::max<qint64>(0, m_usage.reservedTokens - reservation.tokens);
    if (!reported) {
        // No usage from the provider: book the worst case, and say so.
        m_usage.unreportedUsage += 1;
        m_usage.inputTokens += reservation.tokens;
        m_usage.spentMicros += reservation.micros;
        m_usage.unconfirmedMicros += reservation.micros;
        emit usageChanged();
        return;
    }
    m_usage.inputTokens += inputTokens;
    m_usage.outputTokens += outputTokens;
    m_usage.cachedTokens += cachedTokens;
    if (route.startsWith(QStringLiteral("forward/")) && m_prices) {
        if (const auto price = m_prices(route.mid(8), model)) {
            const qint64 cost = (qint64(inputTokens) * price->first + qint64(outputTokens) * price->second + 999'999) / 1'000'000;
            m_usage.spentMicros += cost;
            m_usage.confirmedMicros += cost;
        }
    }
    // A provider that reported more than its reservation allowed (it
    // ignored the output cap) mustn't be followed by more spending.
    if (m_limits.maxSpendMicros > 0 && m_usage.spentMicros > m_limits.maxSpendMicros && !m_closed) {
        close(QStringLiteral("Reported spending ($%1) passed the experiment's $%2 limit; nothing more is sent.")
                  .arg(double(m_usage.spentMicros) / 1e6, 0, 'f', 4)
                  .arg(double(m_limits.maxSpendMicros) / 1e6, 0, 'f', 2));
    }
    emit usageChanged();
}

void Gateway::releaseSlot()
{
    m_inFlight = std::max(0, m_inFlight - 1);
    runQueued();
}

void Gateway::runQueued()
{
    while (!m_queue.isEmpty() && (m_closed || m_inFlight < m_limits.maxConcurrent)) {
        const auto job = m_queue.takeFirst();
        job();
    }
}

void Gateway::record(const QString &trial, const RecordedRequest &request)
{
    QMutexLocker locker(&m_recordsMutex);
    m_records[trial].append(request);
    if (m_open.value(trial) > 0) {
        --m_open[trial];
    }
}

void Gateway::refuse(QTcpSocket *socket, const QString &trial, const QString &route, const QString &endpoint, const QJsonObject &body, int status, const QString &message)
{
    RecordedRequest request;
    request.route = route;
    request.endpoint = endpoint;
    request.body = body;
    request.status = status;
    request.refused = true;
    request.refusal = message;
    record(trial, request);
    const QByteArray payload = errorBody(message, QStringLiteral("lab_limit"));
    socket->write(httpHead(status, "application/json", payload.size()) + payload);
    socket->disconnectFromHost();
}

void Gateway::serveMock(QTcpSocket *socket, const QString &trial, const QString &endpoint, const QJsonObject &body)
{
    const bool counted = endpoint == QStringLiteral("responses");
    const quint64 counter = ++m_requestCounter;
    const MockResult result = mockResponse(endpoint, body, counter);
    RecordedRequest request;
    request.route = QStringLiteral("mock");
    request.endpoint = endpoint;
    request.body = endpoint == QStringLiteral("embeddings") ? QJsonObject{{QStringLiteral("inputs"), body.value(QStringLiteral("input")).toArray().size()}} : body;
    request.status = result.status;
    request.inputTokens = result.inputTokens;
    request.outputTokens = result.outputTokens;
    request.text = result.text;
    request.servedModel = body.value(QStringLiteral("model")).toString(); // scripted: what was asked is what answers

    qint64 total = 0;
    for (const QByteArray &chunk : result.chunks) {
        total += chunk.size();
    }
    // Simulated latency: deterministic per request (seed, counter).
    QRandomGenerator random(static_cast<quint32>((m_seed * 1000003ULL) ^ counter));
    const bool streaming = result.contentType == "text/event-stream";
    const int firstMs = counted && m_latencyScale > 0 ? int(std::round(m_latencyScale * (60 + result.inputTokens * 0.02 + random.bounded(40)))) : 0;
    const int gapMs = counted && streaming && m_latencyScale > 0 ? int(std::round(m_latencyScale * 12)) : 0;
    QPointer<QTcpSocket> guarded(socket);
    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    const QByteArray head = httpHead(result.status, result.contentType, total);
    request.firstByteMs = firstMs;
    const Reservation reservation{0, socket->property("labReservedTokens").toLongLong()};
    // Any admitted request holds a slot and a reservation until it ends,
    // whatever its endpoint: an unknown one is answered 404 and settled at zero.
    const bool holdsSlot = socket->property("labHoldsSlot").toBool();
    auto finish = [this, guarded, trial, request, holdsSlot, timer, reservation, model = body.value(QStringLiteral("model")).toString()]() mutable {
        request.durationMs = timer->elapsed();
        if (guarded) {
            guarded->disconnectFromHost();
        }
        record(trial, request);
        if (holdsSlot) {
            settle(reservation, request.inputTokens, request.outputTokens, 0, QStringLiteral("mock"), model);
            releaseSlot();
        }
    };
    if (firstMs == 0 && gapMs == 0) {
        QByteArray all = head;
        for (const QByteArray &chunk : result.chunks) {
            all += chunk;
        }
        socket->write(all);
        finish();
        return;
    }
    auto stream = std::make_shared<MockStream>();
    stream->socket = guarded;
    stream->chunks = result.chunks;
    stream->gapMs = gapMs;
    stream->finish = finish;
    stream->context = this;
    QTimer::singleShot(firstMs, this, [stream, head]() {
        if (stream->socket) {
            stream->socket->write(head);
        }
        pumpMockStream(stream);
    });
}

void Gateway::serveForward(QTcpSocket *socket, const QString &trial, const QString &provider, const QString &endpoint, const QJsonObject &body, const QByteArray &raw)
{
    const Reservation reservation{socket->property("labReservation").toLongLong(), socket->property("labReservedTokens").toLongLong()};
    const AIProvider::OpenAIConfig upstream = m_upstreams.value(provider);
    if (upstream.baseUrl.isEmpty()) {
        settle(reservation, 0, 0, 0, QStringLiteral("forward/") + provider, QString());
        refuse(socket, trial, QStringLiteral("forward/") + provider, endpoint, body, 403, QStringLiteral("No connection for %1 was lent to this run.").arg(provider));
        releaseSlot();
        return;
    }
    const QJsonObject capped = withOutputCap(body, endpoint);
    QNetworkReply *reply = post(providerRequest(QUrl(upstream.baseUrl.toString() + QLatin1Char('/') + endpoint), upstream.apiKey),
                                capped == body ? raw : QJsonDocument(capped).toJson(QJsonDocument::Compact));
    auto state = std::make_shared<RecordedRequest>();
    state->route = QStringLiteral("forward/") + provider;
    state->endpoint = endpoint;
    state->body = body;
    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    auto buffer = std::make_shared<QByteArray>();
    auto headSent = std::make_shared<bool>(false);
    QPointer<QTcpSocket> guarded(socket);
    const auto sendHead = [reply, guarded, headSent, state]() {
        if (*headSent || !guarded) {
            return;
        }
        *headSent = true;
        state->status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray type = reply->header(QNetworkRequest::ContentTypeHeader).toByteArray();
        guarded->write(httpHead(state->status > 0 ? state->status : 502, type.isEmpty() ? QByteArray("application/json") : type, -1));
    };
    connect(reply, &QNetworkReply::readyRead, this, [reply, guarded, sendHead, buffer, state, timer]() {
        sendHead();
        const QByteArray bytes = reply->readAll();
        if (state->firstByteMs < 0) {
            state->firstByteMs = timer->elapsed();
        }
        buffer->append(bytes);
        if (guarded) {
            guarded->write(bytes);
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, guarded, sendHead, buffer, state, timer, trial, reservation, model = body.value(QStringLiteral("model")).toString()]() {
        sendHead();
        const QByteArray rest = reply->readAll();
        buffer->append(rest);
        if (guarded) {
            guarded->write(rest);
            guarded->disconnectFromHost();
        }
        // Usage from the stream's completed event, or the JSON body.
        for (const QByteArray &line : buffer->split('\n')) {
            const QByteArray data = line.startsWith("data: ") ? line.mid(6) : line;
            const QJsonObject event = QJsonDocument::fromJson(data).object();
            const QJsonObject usage = event.value(QStringLiteral("response")).toObject().value(QStringLiteral("usage")).toObject().isEmpty()
                ? event.value(QStringLiteral("usage")).toObject()
                : event.value(QStringLiteral("response")).toObject().value(QStringLiteral("usage")).toObject();
            if (!usage.isEmpty()) {
                state->inputTokens = usage.value(QStringLiteral("input_tokens")).toInt(usage.value(QStringLiteral("prompt_tokens")).toInt());
                state->outputTokens = usage.value(QStringLiteral("output_tokens")).toInt(usage.value(QStringLiteral("completion_tokens")).toInt());
                state->cachedTokens = usage.value(QStringLiteral("input_tokens_details")).toObject().value(QStringLiteral("cached_tokens")).toInt();
            }
            const QJsonObject described = event.contains(QStringLiteral("response")) ? event.value(QStringLiteral("response")).toObject() : event;
            if (!described.value(QStringLiteral("model")).toString().isEmpty()) {
                state->servedModel = described.value(QStringLiteral("model")).toString();
            }
            if (!described.value(QStringLiteral("system_fingerprint")).toString().isEmpty()) {
                state->systemFingerprint = described.value(QStringLiteral("system_fingerprint")).toString();
            }
            if (event.value(QStringLiteral("type")).toString() == QStringLiteral("response.output_text.delta")) {
                state->text += event.value(QStringLiteral("delta")).toString();
            }
        }
        state->durationMs = timer->elapsed();
        if (reply->error() != QNetworkReply::NoError && state->refusal.isEmpty()) {
            state->refusal = reply->error() == QNetworkReply::OperationCanceledError ? QStringLiteral("Aborted: the experiment stopped, or the provider sent nothing in time.")
                                                                                       : reply->errorString();
        }
        state->usageReported = state->inputTokens > 0 || state->outputTokens > 0;
        record(trial, *state);
        // Unreported usage, and an aborted request, are charged at the
        // reservation: the worst case.
        settle(reservation, state->inputTokens, state->outputTokens, state->cachedTokens, state->route, model, state->usageReported);
        reply->deleteLater();
        releaseSlot();
    });
}

void Gateway::judge(const QString &trialToken, const QString &route, const QJsonObject &input, QObject *context,
                    std::function<void(const QString &text, const QString &error)> done)
{
    QJsonObject body = input;
    body.insert(QStringLiteral("stream"), false);
    QPointer<QObject> guardedContext(context);
    auto job = [this, trialToken, route, body, guardedContext, done]() {
        Reservation reservation;
        const QString refusal = admit(route, body, &reservation, Kind::Judge);
        RecordedRequest request;
        request.route = route;
        request.endpoint = QStringLiteral("responses");
        request.body = body;
        if (!refusal.isEmpty()) {
            request.refused = true;
            request.refusal = refusal;
            request.status = 403;
            record(trialToken, request);
            if (guardedContext) {
                done({}, refusal);
            }
            return;
        }
        ++m_inFlight;
        if (route == QStringLiteral("mock")) {
            const quint64 counter = ++m_requestCounter;
            const MockResult result = mockResponse(QStringLiteral("responses"), body, counter);
            request.status = 200;
            request.text = result.text;
            request.inputTokens = result.inputTokens;
            request.outputTokens = result.outputTokens;
            const auto answer = [this, request, trialToken, reservation, result, route, body, guardedContext, done]() {
                record(trialToken, request);
                settle(reservation, result.inputTokens, result.outputTokens, 0, route, body.value(QStringLiteral("model")).toString());
                releaseSlot();
                if (guardedContext) {
                    done(result.text, {});
                }
            };
            // The scripted judge takes simulated time like any scripted
            // model, so judging can be cancelled part way, as a real one can.
            QRandomGenerator random(static_cast<quint32>((m_seed * 1000003ULL) ^ counter));
            const int delayMs = m_latencyScale > 0 ? int(std::round(m_latencyScale * (60 + result.inputTokens * 0.02 + random.bounded(40)))) : 0;
            if (delayMs == 0) {
                answer();
            } else {
                QTimer::singleShot(delayMs, this, answer);
            }
            return;
        }
        const QString provider = route.mid(8);
        const AIProvider::OpenAIConfig upstream = m_upstreams.value(provider);
        if (upstream.baseUrl.isEmpty()) {
            settle(reservation, 0, 0, 0, route, QString());
            request.refused = true;
            request.refusal = QStringLiteral("No connection for %1 was lent to this run.").arg(provider);
            record(trialToken, request);
            releaseSlot();
            if (guardedContext) {
                done({}, request.refusal);
            }
            return;
        }
        // A chat-shaped judge request (a local server) goes to chat
        // completions; anything else to the Responses API.
        const bool chat = body.contains(QStringLiteral("messages"));
        const QString endpoint = chat ? QStringLiteral("chat/completions") : QStringLiteral("responses");
        request.endpoint = endpoint;
        QNetworkReply *reply = post(providerRequest(QUrl(upstream.baseUrl.toString() + QLatin1Char('/') + endpoint), upstream.apiKey),
                                    QJsonDocument(withOutputCap(body, endpoint)).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply, request, trialToken, reservation, route, body, guardedContext, done, chat]() mutable {
            const QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
            QString text = chat ? json.value(QStringLiteral("choices")).toArray().first().toObject().value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toString()
                                : json.value(QStringLiteral("output_text")).toString();
            for (const QJsonValue &item : json.value(QStringLiteral("output")).toArray()) {
                for (const QJsonValue &part : item.toObject().value(QStringLiteral("content")).toArray()) {
                    if (text.isEmpty()) {
                        text = part.toObject().value(QStringLiteral("text")).toString();
                    }
                }
            }
            const QJsonObject usage = json.value(QStringLiteral("usage")).toObject();
            request.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            request.text = text;
            request.inputTokens = usage.value(chat ? QStringLiteral("prompt_tokens") : QStringLiteral("input_tokens")).toInt();
            request.outputTokens = usage.value(chat ? QStringLiteral("completion_tokens") : QStringLiteral("output_tokens")).toInt();
            request.usageReported = request.inputTokens > 0 || request.outputTokens > 0;
            request.servedModel = json.value(QStringLiteral("model")).toString();
            request.systemFingerprint = json.value(QStringLiteral("system_fingerprint")).toString();
            record(trialToken, request);
            settle(reservation, request.inputTokens, request.outputTokens, 0, route, body.value(QStringLiteral("model")).toString(), request.usageReported);
            const QString error = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
            reply->deleteLater();
            releaseSlot();
            if (guardedContext) {
                done(text, error);
            }
        });
    };
    if (!m_closed && m_inFlight >= m_limits.maxConcurrent) {
        m_queue.append(job);
        return;
    }
    job();
}
}
