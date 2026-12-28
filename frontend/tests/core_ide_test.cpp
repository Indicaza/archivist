#include "Core/Database/core_database.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Ide/ide_server.h"
#include "Core/Domains/Ide/terminal_process.h"
#include "Core/Domains/Ide/language_support.h"
#include "Core/Support/login_environment.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QtEndian>
#include <QtTest>
#include <atomic>
#include <cstdlib>
#include <vector>
#include <thread>

using namespace CoreValues;

namespace
{
// How long to wait for something that should happen. Every wait ends as soon
// as it does, so these cost nothing when a test passes and only bound a hang.
// They are long because the machine may be busy: ctest runs one test per core,
// and macOS holds each newly built or copied program the first time it starts:
// right after a rebuild a tiny one took up to 19 s to answer, then 31 ms or less.
constexpr int patience = 60'000;
// For a whole client thread, which makes several such waits in a row. It has to
// outlast them, since leaving early abandons the thread, and stay under ctest's
// 300 s limit, which still ends a run where every one of them hangs.
constexpr int clientPatience = 240'000;

struct HttpReply
{
    int status = 0;
    QByteArray headers;
    QByteArray body;

    QVariantMap json() const { return JsonValues::parse(QString::fromUtf8(body)).toMap(); }
};

// A minimal blocking HTTP/1.1 client for loopback tests.
HttpReply request(quint16 port, const QByteArray &method, const QByteArray &target, const QByteArray &body = {}, QList<QByteArray> headers = {})
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);

    if (!socket.waitForConnected(patience)) {
        return {};
    }

    bool hasHost = false;

    for (const QByteArray &header : headers) {
        hasHost = hasHost || header.toLower().startsWith("host:");
    }

    if (!hasHost) {
        headers.prepend("Host: 127.0.0.1:" + QByteArray::number(port));
    }

    QByteArray raw = method + " " + target + " HTTP/1.1\r\n";

    for (const QByteArray &header : headers) {
        raw += header + "\r\n";
    }

    if (!body.isEmpty()) {
        raw += "Content-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n";
    }

    socket.write(raw + "\r\n" + body);
    QByteArray response;

    while (socket.state() == QAbstractSocket::ConnectedState && socket.waitForReadyRead(patience)) {
        response += socket.readAll();
    }

    response += socket.readAll();
    const qsizetype split = response.indexOf("\r\n\r\n");
    HttpReply reply;
    reply.headers = response.left(split);
    reply.body = response.mid(split + 4);
    reply.status = response.mid(9, 3).toInt();
    return reply;
}

// A minimal client WebSocket: masked text frames out, unmasked frames in.
class TestWebSocket
{
public:
    bool open(quint16 port, const QByteArray &target, const QByteArray &origin, QByteArray *rejection = nullptr)
    {
        m_socket.connectToHost(QHostAddress::LocalHost, port);

        if (!m_socket.waitForConnected(patience)) {
            return false;
        }

        m_socket.write(
            "GET " + target + " HTTP/1.1\r\n"
            "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
            + (origin.isEmpty() ? QByteArray() : "Origin: " + origin + "\r\n") + "\r\n"
        );

        while (!m_buffer.contains("\r\n\r\n") && m_socket.waitForReadyRead(patience)) {
            m_buffer += m_socket.readAll();
        }

        const qsizetype split = m_buffer.indexOf("\r\n\r\n");
        const QByteArray head = m_buffer.left(split);
        m_buffer.remove(0, split + 4);

        if (rejection) {
            *rejection = head.left(head.indexOf("\r\n"));
        }

        return head.startsWith("HTTP/1.1 101") && head.contains("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    }

    void send(const QByteArray &text)
    {
        QByteArray frame;
        frame.append(char(0x81));

        if (text.size() < 126) {
            frame.append(char(0x80 | text.size()));
        } else {
            frame.append(char(0x80 | 126));
            char length[2];
            qToBigEndian(quint16(text.size()), length);
            frame.append(length, 2);
        }

        const quint32 mask = QRandomGenerator::global()->generate();
        char maskBytes[4];
        memcpy(maskBytes, &mask, 4);
        frame.append(maskBytes, 4);

        for (qsizetype index = 0; index < text.size(); ++index) {
            frame.append(char(text[index] ^ maskBytes[index % 4]));
        }

        m_socket.write(frame);
        m_socket.flush();
    }

    // Next text message, or a "close:<code>" marker.
    QByteArray next(int timeout = patience)
    {
        QElapsedTimer timer;
        timer.start();

        while (true) {
            if (m_buffer.size() >= 2) {
                const auto *bytes = reinterpret_cast<const uchar *>(m_buffer.constData());
                const quint8 opcode = bytes[0] & 0x0F;
                qsizetype length = bytes[1] & 0x7F;
                qsizetype offset = 2;

                if (length == 126 && m_buffer.size() >= 4) {
                    length = qFromBigEndian<quint16>(bytes + 2);
                    offset = 4;
                } else if (length == 127 && m_buffer.size() >= 10) {
                    length = qsizetype(qFromBigEndian<quint64>(bytes + 2));
                    offset = 10;
                }

                if (length < 126 || offset > 2) {
                    if (m_buffer.size() >= offset + length) {
                        const QByteArray payload = m_buffer.mid(offset, length);
                        m_buffer.remove(0, offset + length);

                        if (opcode == 0x8) {
                            return "close:" + QByteArray::number(payload.size() >= 2 ? qFromBigEndian<quint16>(reinterpret_cast<const uchar *>(payload.constData())) : 1005);
                        }

                        return payload;
                    }
                }
            }

            const int remaining = timeout - int(timer.elapsed());

            if (remaining <= 0 || (!m_socket.waitForReadyRead(remaining) && m_socket.bytesAvailable() == 0)) {
                return {};
            }

            m_buffer += m_socket.readAll();
        }
    }

    // Collects messages until `predicate` holds for their concatenation.
    QByteArray until(const std::function<bool(const QByteArray &)> &predicate, int timeout = patience)
    {
        QByteArray all;
        QElapsedTimer timer;
        timer.start();

        while (!predicate(all) && timer.elapsed() < timeout) {
            const QByteArray message = next(timeout - int(timer.elapsed()));

            if (message.isEmpty()) {
                break;
            }

            all += message + "\n";
        }

        return all;
    }

private:
    QTcpSocket m_socket;
    QByteArray m_buffer;
};
}

class CoreIdeTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    QString m_distribution;
    QString m_root;
    QString m_libraryId;
    QString m_toolBin;
    QString m_marksman;

#ifdef Q_OS_WIN
    static constexpr auto exe = ".exe";
#else
    static constexpr auto exe = "";
#endif

    // qputenv takes bytes in the ANSI code page on Windows, which can't hold
    // every path ("tool bin ü"); set the wide environment there instead.
    static void setEnvironment(const char *name, const QString &value)
    {
#ifdef Q_OS_WIN
        _wputenv_s(QString::fromLatin1(name).toStdWString().c_str(), value.toStdWString().c_str());
#else
        qputenv(name, QFile::encodeName(value));
#endif
    }

    // Copies the echo server to `path` as an executable.
    static bool installEcho(const QString &path)
    {
        QFile::remove(path);
        return QFile::copy(QStringLiteral(ECHO_LANGUAGE_SERVER), path)
            && QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    static bool writeScript(const QString &path, const QByteArray &content)
    {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            return false;
        }
        file.write(content);
        file.close();
        return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }

    static LanguageServers::Definition markdownWith(const QStringList &candidates)
    {
        LanguageServers::Definition definition = *LanguageServers::definition(QStringLiteral("markdown"));
        definition.executableCandidates = candidates;
        return definition;
    }

    // One line of terminal input as the page sends it. ConPTY expects the
    // Enter key as a carriage return; a Unix pty takes a newline.
    static QByteArray typed(const QString &line)
    {
#ifdef Q_OS_WIN
        const QString ending = QStringLiteral("\r");
#else
        const QString ending = QStringLiteral("\n");
#endif
        return QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("input")},
                                         {QStringLiteral("data"), line + ending}})
            .toJson(QJsonDocument::Compact);
    }

    // The same checks in each platform's default shell (PowerShell on
    // Windows, bash elsewhere). Each prints its marker only once the shell
    // has evaluated the arithmetic, so the echoed input never matches.
#ifdef Q_OS_WIN
    static constexpr auto answer42 = "Write-Output \"archivist-$(40+2)\"";
    static constexpr auto sizeAndMarker =
        "$s=$Host.UI.RawUI.WindowSize; Write-Output \"$($s.Height) $($s.Width) marker-$(6*7)\"";
    static constexpr auto longCommand = "Start-Sleep -Seconds 30";
    static constexpr auto afterInterrupt = "Write-Output \"after-$(1+1)\"";
    static bool promptShown(const QByteArray &output) { return output.contains("> "); }
#else
    static constexpr auto answer42 = "echo archivist-$((40+2))";
    static constexpr auto sizeAndMarker = "stty size; echo marker-$((6*7))";
    static constexpr auto longCommand = "sleep 30";
    static constexpr auto afterInterrupt = "echo after-$((1+1))";
    static bool promptShown(const QByteArray &output) { return output.contains("$ ") || output.contains("# "); }
#endif

    QString m_collectionId = QStringLiteral("11111111-2222-4333-8444-555555555555");

    QByteArray origin(const IdeServer &server) const
    {
        return "http://127.0.0.1:" + QByteArray::number(server.port());
    }

private slots:
    void loginPathMergesWithoutDuplicates()
    {
        QVERIFY(LoginEnvironment::hasBarePath(QStringLiteral("/usr/bin:/bin:/usr/sbin:/sbin")));
        QVERIFY(!LoginEnvironment::hasBarePath(QStringLiteral("/opt/homebrew/bin:/usr/bin")));
        QCOMPARE(
            LoginEnvironment::mergedPath(QStringLiteral("/opt/homebrew/bin:/usr/bin"), QStringLiteral("/usr/bin:/bin")),
            QStringLiteral("/opt/homebrew/bin:/usr/bin:/bin")
        );
    }

    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_distribution = m_directory.filePath(QStringLiteral("dist"));
        QDir().mkpath(m_distribution + QStringLiteral("/assets"));
        QFile index(m_distribution + QStringLiteral("/index.html"));
        QVERIFY(index.open(QIODevice::WriteOnly));
        index.write("<!doctype html><title>IDE</title>");
        index.close();
        QFile script(m_distribution + QStringLiteral("/assets/app.js"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("console.log('ide');");
        script.close();
        QFile secret(m_directory.filePath(QStringLiteral("secret.txt")));
        QVERIFY(secret.open(QIODevice::WriteOnly));
        secret.write("secret");
        secret.close();

        m_root = m_directory.filePath(QStringLiteral("library"));
        QDir().mkpath(m_root);
        QFile notes(m_root + QStringLiteral("/notes.md"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("# Notes\n");
        notes.close();

        // A stand-in language server that echoes the framed stdio messages
        // back, on PATH from a folder with a space and a non-ASCII name.
        m_toolBin = m_directory.filePath(QStringLiteral("tool bin \u00fc"));
        QDir().mkpath(m_toolBin);
        m_marksman = m_toolBin + QStringLiteral("/marksman") + QLatin1String(exe);
        QVERIFY(installEcho(m_marksman));
        setEnvironment("PATH", QDir::toNativeSeparators(m_toolBin) + QDir::listSeparator() + qEnvironmentVariable("PATH"));
#ifndef Q_OS_WIN
        qputenv("SHELL", "/bin/bash");
#endif

        m_databasePath = m_directory.filePath(QStringLiteral("archivist.db"));
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
        m_libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), m_root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(database, m_libraryId);
    }

    void servesTheWebBundleLocallyOnly()
    {
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        QVERIFY(server.url().toString().endsWith(QStringLiteral("/ide/")));
        const quint16 port = server.port();
        HttpReply reply;

        auto fetch = [&](const QByteArray &method, const QByteArray &target, const QByteArray &body = {}, const QList<QByteArray> &headers = {}) {
            std::atomic_bool done = false;
            std::thread worker([&]() {
                reply = request(port, method, target, body, headers);
                done = true;
            });
            QTRY_VERIFY_WITH_TIMEOUT(done, clientPatience);
            worker.join();
        };

        // scripts/ide-instance.mjs matches the pid to a checkout's PID file.
        fetch("GET", "/api/health");
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.json().value(QStringLiteral("app")).toString(), QStringLiteral("Archivist IDE host"));
        QCOMPARE(reply.json().value(QStringLiteral("pid")).toLongLong(), QCoreApplication::applicationPid());

        fetch("GET", "/ide?surface=terminal");
        QCOMPARE(reply.status, 301);
        QVERIFY(reply.headers.contains("Location: /ide/?surface=terminal"));

        fetch("GET", "/ide/?surface=editor");
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.body, QByteArray("<!doctype html><title>IDE</title>"));

        fetch("GET", "/ide/assets/app.js");
        QCOMPARE(reply.status, 200);
        QVERIFY(reply.headers.contains("Content-Type: text/javascript"));

        fetch("GET", "/ide/%2e%2e/secret.txt");
        QVERIFY(reply.status == 403 || reply.status == 404);
        QVERIFY(!reply.body.contains("secret"));

        fetch("GET", "/ide/", {}, {"Host: evil.example:80"});
        QCOMPARE(reply.status, 403);

        fetch("GET", "/ide/", {}, {"Origin: https://evil.example"});
        QCOMPARE(reply.status, 403);

        fetch("GET", "/api/libraries/" + m_libraryId.toUtf8() + "/files");
        QCOMPARE(reply.status, 200);
        const QVariantList files = reply.json().value(QStringLiteral("files")).toList();
        QCOMPARE(files.size(), 1);
        const QString fileId = files.first().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(files.first().toMap().value(QStringLiteral("relativePath")).toString(), QStringLiteral("notes.md"));

        fetch("GET", "/api/libraries/" + m_libraryId.toUtf8() + "/files/" + fileId.toUtf8() + "/content");
        QCOMPARE(reply.status, 200);
        QCOMPARE(reply.json().value(QStringLiteral("preview")).toMap().value(QStringLiteral("content")).toString(), QStringLiteral("# Notes\n"));

        fetch("GET", "/api/libraries/" + newId().toUtf8() + "/files");
        QCOMPARE(reply.status, 404);
        QCOMPARE(reply.json().value(QStringLiteral("error")).toMap().value(QStringLiteral("message")).toString(), QStringLiteral("Library not found."));

        fetch("POST", "/api/language-support/events", R"({"events":[{"kind":"initialized","provider":"lsp","serverId":"markdown"}]})");
        QCOMPARE(reply.status, 202);
        fetch("POST", "/api/language-support/events", R"({"events":[{"kind":"nope"}]})");
        QCOMPARE(reply.status, 400);
        fetch("GET", "/api/language-support/events?limit=5");
        QCOMPARE(reply.json().value(QStringLiteral("events")).toList().size(), 1);
    }

    // The live recorder's routes: the panel (its origin and key) and, only
    // while the person allows it, local agents (the key in agent-access.json).
    void observatoryLiveRequestsNeedTheRightKey()
    {
        QTemporaryDir records;
        qputenv("ARCHIVIST_OBSERVATORY_DIR", records.path().toUtf8());
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        server.setLiveHandler([](const QString &operation, const QByteArray &body, const QString &caller) {
            const QByteArray json = QJsonDocument(QJsonObject{
                {QStringLiteral("schema"), QStringLiteral("archivist.observatory.response")},
                {QStringLiteral("ok"), true},
                {QStringLiteral("result"), QJsonObject{
                    {QStringLiteral("operation"), operation},
                    {QStringLiteral("caller"), caller},
                    {QStringLiteral("body"), QString::fromUtf8(body)},
                }},
            }).toJson(QJsonDocument::Compact);
            return Observatory::Response{200, "application/json", json, {}};
        });
        const quint16 port = server.port();
        const QByteArray panelOrigin = "Origin: " + origin(server);
        const QByteArray panelKey = "X-Observatory-Token: " + server.observatoryControlToken().toUtf8();
        HttpReply reply;
        auto post = [&](const QByteArray &operation, const QList<QByteArray> &headers, const QByteArray &body = "{}", const QByteArray &method = "POST") {
            std::atomic_bool done = false;
            std::thread worker([&]() {
                reply = request(port, method, "/observatory/api/live/" + operation, body, headers);
                done = true;
            });
            QElapsedTimer waited;
            waited.start();
            while (!done && waited.elapsed() < clientPatience) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            worker.join();
            return reply.json();
        };
        const auto code = [](const QVariantMap &json) {
            return json.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString();
        };

        QVariantMap json = post("status", {panelOrigin, panelKey});
        QCOMPARE(reply.status, 200);
        QCOMPARE(json.value(QStringLiteral("result")).toMap().value(QStringLiteral("caller")).toString(), QStringLiteral("panel"));
        QCOMPARE(json.value(QStringLiteral("result")).toMap().value(QStringLiteral("agentAccess")).toBool(), false);

        post("status", {panelOrigin, "X-Observatory-Token: wrong"});
        QCOMPARE(reply.status, 401);
        post("status", {"Origin: https://evil.example", panelKey});
        QCOMPARE(reply.status, 403);
        post("status", {panelOrigin, panelKey, "Sec-Fetch-Site: cross-site"});
        QCOMPARE(reply.status, 403);
        post("status", {panelOrigin, panelKey}, {}, "GET");
        QCOMPARE(reply.status, 405);
        post("..%2Fcontrol", {panelOrigin, panelKey});
        QCOMPARE(reply.status, 400);

        // Agents are refused until the person turns access on.
        json = post("start", {});
        QCOMPARE(reply.status, 403);
        QCOMPARE(code(json), QStringLiteral("agent-access-off"));
        QVERIFY(!QFile::exists(IdeServer::agentAccessFile()));
        // A key an agent made up, or wrote into its own agent-access.json, opens nothing.
        json = post("start", {"X-Observatory-Agent-Token: " + QByteArray(32, 'a')});
        QCOMPARE(reply.status, 403);
        QCOMPARE(code(json), QStringLiteral("agent-access-off"));

        post("agent-access", {panelOrigin, panelKey}, R"({"enabled":"yes"})");
        QCOMPARE(reply.status, 400);
        json = post("agent-access", {panelOrigin, panelKey}, R"({"enabled":true})");
        QCOMPARE(reply.status, 200);
        QCOMPARE(json.value(QStringLiteral("result")).toMap().value(QStringLiteral("agentAccess")).toBool(), true);
        QVERIFY(server.observatoryAgentAccess());
        QFile accessFile(IdeServer::agentAccessFile());
        QVERIFY(accessFile.exists());
#ifndef Q_OS_WIN
        // Windows has no group or other bits: QFile reports them as the
        // owner's. There the file is private through the per-user profile
        // folder it lives in.
        QCOMPARE(accessFile.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther),
                 QFileDevice::Permissions());
#endif
        QVERIFY(accessFile.open(QIODevice::ReadOnly));
        const QJsonObject access = QJsonDocument::fromJson(accessFile.readAll()).object();
        accessFile.close();
        QCOMPARE(access.value(QStringLiteral("endpoint")).toString(), QStringLiteral("http://127.0.0.1:%1/observatory/api/live/").arg(port));
        const QByteArray agentKey = "X-Observatory-Agent-Token: " + access.value(QStringLiteral("token")).toString().toUtf8();
        QVERIFY(access.value(QStringLiteral("token")).toString() != server.observatoryControlToken());

        json = post("start", {agentKey}, R"({"durationSeconds":30})");
        QCOMPARE(reply.status, 200);
        QCOMPARE(json.value(QStringLiteral("result")).toMap().value(QStringLiteral("caller")).toString(), QStringLiteral("agent"));
        QCOMPARE(json.value(QStringLiteral("result")).toMap().value(QStringLiteral("body")).toString(), QStringLiteral(R"({"durationSeconds":30})"));
        post("start", {"X-Observatory-Agent-Token: wrong"});
        QCOMPARE(reply.status, 401);
        post("start", {panelKey}); // the panel's key is not an agent key
        QCOMPARE(reply.status, 401);
        post("start", {agentKey, "Sec-Fetch-Site: cross-site"}); // a web page without Origin
        QCOMPARE(reply.status, 403);
        post("agent-access", {agentKey}, R"({"enabled":true})"); // agents can't grant themselves access
        QCOMPARE(reply.status, 403);
        post("agent-access", {panelOrigin, panelKey}, R"({"enabled":true})"); // a fresh key replaces the old one
        post("start", {agentKey});
        QCOMPARE(reply.status, 401);

        post("agent-access", {panelOrigin, panelKey}, R"({"enabled":false})");
        QCOMPARE(reply.status, 200);
        QVERIFY(!QFile::exists(IdeServer::agentAccessFile()));
        QCOMPARE(code(post("start", {agentKey})), QStringLiteral("agent-access-off"));

        // Stopping the server takes the file away with its address.
        QVERIFY(server.setObservatoryAgentAccess(true));
        QVERIFY(QFile::exists(IdeServer::agentAccessFile()));
        server.stop();
        QVERIFY(!QFile::exists(IdeServer::agentAccessFile()));
        QVERIFY(!server.observatoryAgentAccess());
        qunsetenv("ARCHIVIST_OBSERVATORY_DIR");
    }

    // Observatory work has its own threads and a cap: with both of them busy
    // (a slow export, say) the editor's Library requests still answer, extra
    // Observatory requests are refused with 503 instead of piling up, and the
    // live operations that would call back into the app are refused at once.
    void observatoryWorkDoesNotStarveLibraryRequests()
    {
        QTemporaryDir records;
        qputenv("ARCHIVIST_OBSERVATORY_DIR", records.path().toUtf8());
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        const quint16 port = server.port();
        const QByteArray panelOrigin = "Origin: " + origin(server);
        const QByteArray panelKey = "X-Observatory-Token: " + server.observatoryControlToken().toUtf8();

        QSemaphore release;
        std::atomic_int blocked = 0;
        for (int index = 0; index < 2; ++index) {
            server.observatoryPoolForTesting().start([&]() {
                ++blocked;
                release.acquire();
            });
        }
        QTRY_COMPARE_WITH_TIMEOUT(blocked.load(), 2, patience);

        const auto fetch = [&](const QByteArray &method, const QByteArray &target, const QList<QByteArray> &headers = {}, const QByteArray &body = {}) {
            HttpReply reply;
            std::atomic_bool done = false;
            std::thread worker([&]() {
                reply = request(port, method, target, body, headers);
                done = true;
            });
            QElapsedTimer waited;
            waited.start();
            while (!done && waited.elapsed() < clientPatience) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            worker.join();
            return reply;
        };

        QElapsedTimer library;
        library.start();
        QCOMPARE(fetch("GET", "/api/libraries/" + m_libraryId.toUtf8() + "/files").status, 200);
        QVERIFY2(library.elapsed() < 3000, "a Library request waited behind Observatory work");

        // Fill the queue up to the cap; these wait for the blocked threads.
        std::vector<std::thread> queued;
        std::vector<int> statuses(IdeServer::kMaxObservatoryRequests, 0);
        std::atomic_int answered = 0;
        for (int index = 0; index < IdeServer::kMaxObservatoryRequests; ++index) {
            queued.emplace_back([&, index]() {
                statuses[index] = request(port, "GET", "/observatory/api/runs", {}, {}).status;
                ++answered;
            });
        }
        QTRY_COMPARE_WITH_TIMEOUT(server.observatoryRequestsInFlight(), IdeServer::kMaxObservatoryRequests, patience);

        HttpReply refused = fetch("GET", "/observatory/api/runs");
        QCOMPARE(refused.status, 503);
        refused = fetch("POST", "/observatory/api/control/observatory.tests.status", {panelOrigin, panelKey, "Content-Type: application/json"}, "{}");
        QCOMPARE(refused.status, 503);
        QCOMPARE(refused.json().value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("unavailable"));

        // Refused before any thread or script: they belong to api/live.
        for (const QByteArray &operation : {QByteArray("wait"), QByteArray("start"), QByteArray("status")}) {
            const HttpReply live = fetch("POST", "/observatory/api/control/observatory.live." + operation, {panelOrigin, panelKey, "Content-Type: application/json"}, "{}");
            QCOMPARE(live.status, 400);
            QVERIFY(live.body.contains("/observatory/api/live/"));
        }

        release.release(2);
        QTRY_COMPARE_WITH_TIMEOUT(answered.load(), IdeServer::kMaxObservatoryRequests, patience);
        for (std::thread &thread : queued) {
            thread.join();
        }
        for (const int status : statuses) {
            QVERIFY2(status != 503 && status != 0, "a queued Observatory request was dropped");
        }
        QTRY_COMPARE_WITH_TIMEOUT(server.observatoryRequestsInFlight(), 0, patience);
        server.stop();
        qunsetenv("ARCHIVIST_OBSERVATORY_DIR");
    }

    void runsATerminalOverAWebSocket()
    {
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        const quint16 port = server.port();
        const QByteArray target = "/api/terminals/socket?sessionId=primary&collectionId=" + m_collectionId.toUtf8()
            + "&libraryId=" + m_libraryId.toUtf8() + "&cols=100&rows=30";
        QByteArray transcript;
        QByteArray refused;
        QByteArray badRequest;
        std::atomic_bool done = false;

        std::thread client([&]() {
            TestWebSocket noOrigin;
            noOrigin.open(port, target, {}, &refused);

            TestWebSocket invalid;
            invalid.open(port, "/api/terminals/socket?sessionId=bad%20id&collectionId=x&libraryId=y", "http://127.0.0.1:" + QByteArray::number(port), &badRequest);

            TestWebSocket socket;

            if (socket.open(port, target, "http://127.0.0.1:" + QByteArray::number(port))) {
                transcript += socket.until([](const QByteArray &all) { return all.contains("\"ready\""); });
                socket.send(R"({"type":"ping","sentAt":42})");
                transcript += socket.until([](const QByteArray &all) { return all.contains("pong"); });
                socket.send(typed(QString::fromLatin1(answer42)));
                transcript += socket.until([](const QByteArray &all) { return all.contains("archivist-42"); });
                socket.send(R"({"type":"kill"})");
                // The exit message, not an echoed "exit" a shell printed in pieces.
                transcript += socket.until([](const QByteArray &all) { return all.contains("\"exitCode\""); });
            }

            done = true;
        });

        QTRY_VERIFY_WITH_TIMEOUT(done, clientPatience);
        client.join();

        QVERIFY2(refused.startsWith("HTTP/1.1 403"), refused.constData());
        QVERIFY2(badRequest.startsWith("HTTP/1.1 400"), badRequest.constData());
        QVERIFY2(transcript.contains("\"ready\""), transcript.constData());
        QVERIFY2(transcript.contains("\"sentAt\":42"), transcript.constData());
        QVERIFY2(transcript.contains("archivist-42"), transcript.constData());
        QVERIFY2(transcript.contains("\"exitCode\""), transcript.constData());
    }

    // M1 4e/4f: shell interaction through the platform transport (forkpty
    // on macOS and Linux, ConPTY on Windows).
    // The shell's exit code arrives intact even when its exit and its last
    // output are noticed in the same turn of a busy event loop (macOS CI
    // once reported "exit 3" as exit code 0).
    void aShellsExitCodeSurvivesABusyEventLoop()
    {
        for (int attempt = 0; attempt < 8; ++attempt) {
            TerminalProcess::Start request;
#ifdef Q_OS_WIN
            request.program = qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe"));
            request.arguments = {QStringLiteral("/c"), QStringLiteral("exit 3")};
#else
            request.program = QStringLiteral("/bin/sh");
            request.arguments = {QStringLiteral("-c"), QStringLiteral("echo bye; exit 3")};
#endif
            request.environment = QProcessEnvironment::systemEnvironment().toStringList();
            request.workingDirectory = m_root;
            const std::unique_ptr<TerminalProcess> process = TerminalProcess::start(request);
            QSignalSpy finished(process.get(), &TerminalProcess::finished);
            // The shell exits and its exit poll comes due while nothing runs.
            QThread::msleep(400 + 60 * attempt);
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, patience);
            QCOMPARE(finished.first().at(0).toInt(), 3);
            QCOMPARE(finished.first().at(1).toInt(), 0);
        }
    }

    void terminalResizesReconnectsInterruptsAndExits()
    {
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        const quint16 port = server.port();
        const QByteArray origin = "http://127.0.0.1:" + QByteArray::number(port);
        const QByteArray target = "/api/terminals/socket?sessionId=transport&collectionId=" + m_collectionId.toUtf8()
            + "&libraryId=" + m_libraryId.toUtf8() + "&cols=100&rows=30";
        QByteArray first;
        QByteArray second;
        std::atomic_bool done = false;

        std::thread client([&]() {
            {
                TestWebSocket socket;
                if (socket.open(port, target, origin)) {
                    first += socket.until([](const QByteArray &all) { return all.contains("\"ready\""); });
                    socket.send(R"({"type":"resize","cols":91,"rows":17})");
                    socket.send(typed(QString::fromLatin1(sizeAndMarker)));
                    first += socket.until([](const QByteArray &all) { return all.contains("marker-42"); });
                }
            } // the page closes; the shell keeps running

            TestWebSocket socket;
            if (socket.open(port, target, origin)) {
                // Reconnecting replays the scrollback.
                second += socket.until([](const QByteArray &all) { return all.contains("marker-42"); });
                // Ctrl+C stops a running command and the shell carries on.
                socket.send(typed(QString::fromLatin1(longCommand)));
                second += socket.until([](const QByteArray &all) { return all.contains("30"); });
                QThread::msleep(300);
                socket.send(R"({"type":"input","data":"\u0003"})");
                // Type the next line once the prompt is back, as a person
                // does: Windows drops console input typed during Ctrl+C.
                second += socket.until(promptShown);
                socket.send(typed(QString::fromLatin1(afterInterrupt)));
                second += socket.until([](const QByteArray &all) { return all.contains("after-2"); });
                socket.send(typed(QStringLiteral("exit 3")));
                // Under load the shell echoes "exit" as its own output frame;
                // only the exit message carries exitCode.
                second += socket.until([](const QByteArray &all) { return all.contains("\"exitCode\""); });
            }

            done = true;
        });

        QTRY_VERIFY_WITH_TIMEOUT(done, clientPatience);
        client.join();

        QVERIFY2(first.contains("17 91"), first.constData());
        QVERIFY2(second.contains("marker-42"), second.constData());
        QVERIFY2(second.contains("after-2"), second.constData());
        QVERIFY2(second.contains("\"exitCode\":3"), second.constData());
    }

    void findsALanguageServerOnPathInAFolderWithSpaces()
    {
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({QStringLiteral("marksman")}), {}), m_marksman);
    }

    void aMissingToolIsReportedNotGuessed()
    {
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({QStringLiteral("archivist-no-such-tool")}), {}), QString());
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({m_toolBin + QStringLiteral("/archivist-no-such-tool")}), {}), QString());
    }

    void explicitPathsWorkWithAndWithoutTheExtension()
    {
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({m_marksman}), {}), m_marksman);
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({QDir::toNativeSeparators(m_marksman)}), {}), m_marksman);
#ifdef Q_OS_WIN
        // Like a command prompt: C:\tools\marksman finds marksman.exe.
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({m_toolBin + QStringLiteral("/marksman")}), {}), m_marksman);
#endif
    }

    // npm installs a shell script and, on Windows, a .cmd next to it. The
    // workspace's own node_modules/.bin wins over PATH.
    void prefersTheWorkspaceNpmShim()
    {
        const QString workspace = m_directory.filePath(QStringLiteral("work space \u00e9"));
        const QString shims = workspace + QStringLiteral("/node_modules/.bin");
        QVERIFY(QDir().mkpath(shims));
        QVERIFY(writeScript(shims + QStringLiteral("/marksman"), "#!/bin/sh\nexec cat\n"));
#ifdef Q_OS_WIN
        QVERIFY(writeScript(shims + QStringLiteral("/marksman.cmd"), "@echo off\r\n"));
        const QString expected = shims + QStringLiteral("/marksman.cmd");
#else
        const QString expected = shims + QStringLiteral("/marksman");
#endif
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({QStringLiteral("marksman")}), workspace), expected);
        QCOMPARE(LanguageServers::resolveExecutable(markdownWith({QStringLiteral("marksman")}), {}), m_marksman);
    }

    void startingAMissingServerSaysItIsNotInstalled()
    {
        QString missing;
        for (const LanguageServers::Definition &definition : LanguageServers::definitions()) {
            if (LanguageServers::resolveExecutable(definition, m_root).isEmpty()) {
                missing = definition.id;
                break;
            }
        }
        if (missing.isEmpty()) {
            QSKIP("Every language server is installed on this machine.");
        }

        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        const quint16 port = server.port();
        HttpReply created;
        std::atomic_bool done = false;
        std::thread client([&]() {
            created = request(
                port,
                "POST",
                "/api/language-support/sessions",
                QJsonDocument(QJsonObject{{QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("serverId"), missing}}).toJson(QJsonDocument::Compact),
                {"Origin: http://127.0.0.1:" + QByteArray::number(port)}
            );
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, clientPatience);
        client.join();
        QCOMPARE(created.status, 409);
        QVERIFY2(created.body.contains("is not installed"), created.body.constData());
    }

    void bridgesALanguageServer()
    {
        IdeServer server;
        QVERIFY(server.start(m_databasePath, m_distribution));
        const quint16 port = server.port();
        HttpReply created;
        QByteArray echoed;
        QByteArray reused;
        std::atomic_bool done = false;

        std::thread client([&]() {
            created = request(
                port,
                "POST",
                "/api/language-support/sessions",
                QJsonDocument(QJsonObject{{QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("serverId"), QStringLiteral("markdown")}}).toJson(QJsonDocument::Compact),
                {"Origin: http://127.0.0.1:" + QByteArray::number(port)}
            );
            const QUrl socketUrl(created.json().value(QStringLiteral("session")).toMap().value(QStringLiteral("socketUrl")).toString());
            const QByteArray target = socketUrl.path(QUrl::FullyEncoded).toUtf8() + "?" + socketUrl.query(QUrl::FullyEncoded).toUtf8();
            TestWebSocket socket;

            if (socket.open(port, target, "http://127.0.0.1:" + QByteArray::number(port))) {
                socket.send(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
                echoed = socket.next();
            }

            TestWebSocket again;
            again.open(port, target, "http://127.0.0.1:" + QByteArray::number(port), &reused);
            done = true;
        });

        QTRY_VERIFY_WITH_TIMEOUT(done, clientPatience);
        client.join();

        QCOMPARE(created.status, 201);
        QCOMPARE(created.json().value(QStringLiteral("session")).toMap().value(QStringLiteral("serverId")).toString(), QStringLiteral("markdown"));
        QCOMPARE(echoed, QByteArray(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})"));
        QVERIFY2(reused.startsWith("HTTP/1.1 403"), reused.constData());
    }
};

QTEST_GUILESS_MAIN(CoreIdeTest)
#include "core_ide_test.moc"
