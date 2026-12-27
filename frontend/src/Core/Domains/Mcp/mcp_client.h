#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <stdexcept>

class QProcess;

// A connection to one MCP server over stdio (Mcp/MCP.md). Synchronous and
// owned by the thread that uses it: a tool call opens a session, calls,
// and closes it, so nothing outlives the call and no server keeps running.
//
// The server runs as the person's program, as configured by the person
// (argv only, no shell), with a minimal environment: PATH, HOME, locale
// and temp folders, plus exactly the variables the configuration names.
// Archivist's own secrets (API keys, tokens) are never inherited.
namespace McpClient
{
struct Server
{
    QString id;
    QStringList command; // program, then arguments
    QMap<QString, QString> environment;
    QString workingDirectory;
    int timeoutSeconds = 30;
};

// A failure talking to the server. code: start_failed, timed_out,
// cancelled, protocol_error, server_error, input_required.
class Error final : public std::runtime_error
{
public:
    Error(QString code, const QString &message)
        : std::runtime_error(message.toStdString()), m_code(std::move(code))
    {
    }
    [[nodiscard]] const QString &code() const { return m_code; }

private:
    QString m_code;
};

// The environment a server starts with (tests check it holds no secrets).
[[nodiscard]] QMap<QString, QString> environmentFor(const Server &server);

class Session final
{
public:
    explicit Session(Server server, std::function<bool()> cancelled = {});
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    // Starts the server and picks a protocol version: server/discover for
    // 2026-07-28, else the 2025-11-25 initialize handshake. Throws Error.
    void open();
    [[nodiscard]] QString version() const { return m_version; }
    [[nodiscard]] QJsonObject serverInfo() const { return m_serverInfo; }

    // Every tool, following nextCursor (at most 20 pages). Throws Error.
    [[nodiscard]] QJsonArray listTools();
    // The CallToolResult. A tool's own failure is isError: true in the
    // result, not an Error. Throws Error.
    [[nodiscard]] QJsonObject callTool(const QString &name, const QJsonObject &arguments);

private:
    QJsonObject send(const QString &method, QJsonObject params, bool *methodMissing = nullptr);
    QJsonObject readResponse(int id);
    QByteArray readLine();

    Server m_server;
    std::function<bool()> m_cancelled;
    std::unique_ptr<QProcess> m_process;
    QString m_version;
    QJsonObject m_serverInfo;
    int m_nextId = 1;
    qint64 m_deadline = 0;
};
} // namespace McpClient
