#pragma once

// A local stand-in for the OpenAI Responses API, shared by the AI runtime
// and ChatStore tests. Listens on a free loopback port.
#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QNetworkInterface>
#include <QObject>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <functional>
#include <memory>

// A tiny stand-in for the OpenAI Responses API. Each POST /v1/responses gets
// the next queued SSE body; GET /v1/models lists gpt-5-mini.
class FakeOpenAI final : public QObject
{
public:
    QList<QByteArray> responses;
    // Per POST, in order: an HTTP status other than 200 answers with that
    // status, a retry-after-ms of 5 and no stream (and keeps the queued body).
    QList<int> statuses;
    // When set, each SSE event of a 200 reply is written this long apart.
    int gapMs = 0;
    QList<QJsonObject> requests;
    QStringList paths;
    QList<QByteArray> authorizations;
    QByteArray modelsReply = R"({"object":"list","data":[{"id":"gpt-5-mini","created":1,"owned_by":"openai"}]})";
    // POST /v1/rerank: document i scores rerankScores[i] (0.5 when missing).
    QList<double> rerankScores;
    QList<QJsonObject> rerankRequests;
    // POST /v1/embeddings: each request body, and the status to answer with
    // (200 answers with one unit vector per input along the first axis).
    QList<QJsonObject> embeddingRequests;
    int embeddingStatus = 200;
    QTcpServer server;

    // `offDevice`: listen on every interface too, so offDeviceBaseUrl()
    // reaches it through this machine's network address, which Archivist
    // must treat as another computer (AIProvider::staysOnDevice).
    explicit FakeOpenAI(bool offDevice = false)
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { handle(socket); });
            }
        });
        server.listen(offDevice ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost);
    }

    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()); }

    // http://<a non-loopback IPv4 address of this machine>:<port>/v1, or
    // empty when the machine has none, or when this program can't receive
    // a connection through it (the macOS application firewall drops data
    // sent to an unsigned program's listener); then the test can't run here.
    QString offDeviceBaseUrl() const
    {
        for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback() && !address.isLinkLocal()) {
                return receivesThrough(address) ? QStringLiteral("http://%1:%2/v1").arg(address.toString()).arg(server.serverPort()) : QString();
            }
        }
        return {};
    }

    // Whether bytes sent to this program through `address` arrive.
    static bool receivesThrough(const QHostAddress &address)
    {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::AnyIPv4)) {
            return false;
        }
        QTcpSocket client;
        client.connectToHost(address, probe.serverPort());
        if (!client.waitForConnected(2000) || client.write("probe") != 5 || !client.waitForBytesWritten(2000) || !probe.waitForNewConnection(2000)) {
            return false;
        }
        QTcpSocket *accepted = probe.nextPendingConnection();
        return accepted && (accepted->bytesAvailable() > 0 || accepted->waitForReadyRead(2000));
    }

    static QByteArray sse(const QList<QJsonObject> &events)
    {
        QByteArray body;

        for (const QJsonObject &event : events) {
            body += "event: " + event.value(QStringLiteral("type")).toString().toUtf8() + "\ndata: "
                + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
        }

        return body;
    }

private:
    QHash<QTcpSocket *, QByteArray> m_pending;

    void handle(QTcpSocket *socket)
    {
        QByteArray &data = m_pending[socket];
        data += socket->readAll();
        const qsizetype headerEnd = data.indexOf("\r\n\r\n");

        if (headerEnd < 0) {
            return;
        }

        const QByteArray head = data.left(headerEnd);
        qsizetype length = 0;

        QByteArray authorization;

        for (const QByteArray &line : head.split('\n')) {
            if (line.toLower().startsWith("content-length:")) {
                length = line.mid(15).trimmed().toLongLong();
            }

            if (line.toLower().startsWith("authorization:")) {
                authorization = line.mid(14).trimmed();
            }
        }

        if (data.size() < headerEnd + 4 + length) {
            return;
        }

        const QByteArray body = data.mid(headerEnd + 4, length);
        data.clear();
        QByteArray reply;
        QByteArray contentType = "text/event-stream";

        paths.append(QString::fromUtf8(head.left(head.indexOf('\r')).split(' ').value(1)));
        authorizations.append(authorization);

        if (head.startsWith("GET")) {
            contentType = "application/json";
            reply = modelsReply;
        } else if (paths.last().endsWith(QStringLiteral("/rerank"))) {
            const QJsonObject request = QJsonDocument::fromJson(body).object();
            rerankRequests.append(request);
            QJsonArray results;
            for (int index = 0; index < request.value(QStringLiteral("documents")).toArray().size(); ++index) {
                results.append(QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("relevance_score"), rerankScores.value(index, 0.5)}});
            }
            const QByteArray json = QJsonDocument(QJsonObject{{QStringLiteral("results"), results}}).toJson(QJsonDocument::Compact);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(json.size())
                          + "\r\nConnection: close\r\n\r\n" + json);
            socket->disconnectFromHost();
            return;
        } else if (paths.last().endsWith(QStringLiteral("/embeddings"))) {
            const QJsonObject request = QJsonDocument::fromJson(body).object();
            embeddingRequests.append(request);
            QJsonArray data;
            const int dimensions = request.value(QStringLiteral("dimensions")).toInt();
            for (int index = 0; index < request.value(QStringLiteral("input")).toArray().size(); ++index) {
                QJsonArray vector;
                for (int position = 0; position < dimensions; ++position) {
                    vector.append(position == 0 ? 1.0 : 0.0);
                }
                data.append(QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("embedding"), vector}});
            }
            const QByteArray json = embeddingStatus == 200
                ? QJsonDocument(QJsonObject{{QStringLiteral("data"), data}, {QStringLiteral("usage"), QJsonObject{{QStringLiteral("prompt_tokens"), 5}}}}).toJson(QJsonDocument::Compact)
                : QByteArray(R"({"error":{"message":"embeddings unavailable"}})");
            socket->write("HTTP/1.1 " + QByteArray::number(embeddingStatus) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json);
            socket->disconnectFromHost();
            return;
        } else {
            requests.append(QJsonDocument::fromJson(body).object());
            const int status = statuses.isEmpty() ? 200 : statuses.takeFirst();
            if (status != 200) {
                const QByteArray error = R"({"error":{"message":"busy"}})";
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " Busy\r\nContent-Type: application/json\r\nretry-after-ms: 5\r\nContent-Length: "
                              + QByteArray::number(error.size()) + "\r\nConnection: close\r\n\r\n" + error);
                socket->disconnectFromHost();
                return;
            }
            reply = responses.isEmpty() ? QByteArray() : responses.takeFirst();
            if (gapMs > 0) {
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " + QByteArray::number(reply.size())
                              + "\r\nConnection: close\r\n\r\n");
                const QList<QByteArray> blocks = reply.split('\n');
                auto pieces = std::make_shared<QList<QByteArray>>();
                QByteArray pending;
                for (const QByteArray &line : blocks) {
                    pending += line + '\n';
                    if (line.isEmpty() && !pending.trimmed().isEmpty()) {
                        pieces->append(pending);
                        pending.clear();
                    }
                }
                // The split leaves one trailing newline too many; keep the
                // byte count exact.
                const QByteArray tail = pending.size() > 1 ? pending.left(pending.size() - 1) : QByteArray();
                // Each piece goes gapMs after the previous one was written,
                // not at a fixed offset from the start: when a busy runner
                // stalls this thread, overdue timers would otherwise fire
                // back to back and the client would see no gap at all.
                auto sendNext = std::make_shared<std::function<void()>>();
                *sendNext = [socket, pieces, tail, sendNext, gap = gapMs]() {
                    if (pieces->isEmpty()) {
                        if (!tail.isEmpty()) {
                            socket->write(tail);
                        }
                        socket->disconnectFromHost();
                        *sendNext = nullptr;
                        return;
                    }
                    socket->write(pieces->takeFirst());
                    socket->flush();
                    QTimer::singleShot(pieces->isEmpty() ? 1 : gap, socket, *sendNext);
                };
                QTimer::singleShot(gapMs, socket, *sendNext);
                return;
            }
        }

        socket->write("HTTP/1.1 200 OK\r\nContent-Type: " + contentType + "\r\nContent-Length: "
                      + QByteArray::number(reply.size()) + "\r\nConnection: close\r\n\r\n" + reply);
        socket->disconnectFromHost();
    }
};
