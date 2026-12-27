#include "mcp_client.h"

#include "mcp_protocol.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>

namespace McpClient
{
namespace
{
constexpr qint64 maxLineBytes = 8 * 1024 * 1024;

qint64 now()
{
    return QDateTime::currentMSecsSinceEpoch();
}
}

QMap<QString, QString> environmentFor(const Server &server)
{
    // Only what a program needs to start; nothing that could carry a key.
    static const QStringList passed{
        QStringLiteral("PATH"), QStringLiteral("HOME"), QStringLiteral("USER"), QStringLiteral("LOGNAME"), QStringLiteral("LANG"),
        QStringLiteral("LC_ALL"), QStringLiteral("LC_CTYPE"), QStringLiteral("TMPDIR"), QStringLiteral("TEMP"), QStringLiteral("TMP"),
        QStringLiteral("SystemRoot"), QStringLiteral("SYSTEMROOT"), QStringLiteral("USERPROFILE"), QStringLiteral("APPDATA"),
        QStringLiteral("LOCALAPPDATA"), QStringLiteral("PATHEXT"), QStringLiteral("COMSPEC"),
    };
    const QProcessEnvironment system = QProcessEnvironment::systemEnvironment();
    QMap<QString, QString> environment;
    for (const QString &name : passed) {
        if (system.contains(name)) {
            environment.insert(name, system.value(name));
        }
    }
    for (auto it = server.environment.cbegin(); it != server.environment.cend(); ++it) {
        environment.insert(it.key(), it.value());
    }
    return environment;
}

Session::Session(Server server, std::function<bool()> cancelled)
    : m_server(std::move(server)), m_cancelled(std::move(cancelled))
{
}

Session::~Session()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->closeWriteChannel();
        if (!m_process->waitForFinished(500)) {
            m_process->kill();
            m_process->waitForFinished(2000);
        }
    }
}

void Session::open()
{
    if (m_server.command.isEmpty() || m_server.command.first().isEmpty()) {
        throw Error(QStringLiteral("start_failed"), QStringLiteral("The server \"%1\" has no command.").arg(m_server.id));
    }
    m_deadline = now() + qint64(std::max(1, m_server.timeoutSeconds)) * 1000;
    m_process = std::make_unique<QProcess>();
    QProcessEnvironment environment;
    const QMap<QString, QString> values = environmentFor(m_server);
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        environment.insert(it.key(), it.value());
    }
    m_process->setProcessEnvironment(environment);
    m_process->setProgram(m_server.command.first());
    m_process->setArguments(m_server.command.mid(1));
    m_process->setWorkingDirectory(m_server.workingDirectory.isEmpty() ? QDir::tempPath() : m_server.workingDirectory);
    // The server's log goes nowhere we read; stdout is the protocol.
    m_process->setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    m_process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) { args->flags |= 0x08000000; /* CREATE_NO_WINDOW */ });
#endif
    m_process->start();
    if (!m_process->waitForStarted(10000)) {
        throw Error(QStringLiteral("start_failed"), QStringLiteral("Couldn't start \"%1\": %2").arg(m_server.id, m_process->errorString()));
    }

    const QString clientVersion = QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("0") : QCoreApplication::applicationVersion();
    bool missing = false;
    m_version = McpProtocol::latestVersion;
    try {
        const QJsonObject discovered = send(QStringLiteral("server/discover"), {}, &missing);
        const QJsonArray versions = discovered.value(QStringLiteral("supportedVersions")).toArray();
        if (!versions.contains(McpProtocol::latestVersion)) {
            if (versions.contains(McpProtocol::legacyVersion)) {
                missing = true; // speaks only the older protocol
            } else {
                throw Error(QStringLiteral("protocol_error"), QStringLiteral("\"%1\" supports none of %2.").arg(m_server.id, McpProtocol::supportedVersions().join(QStringLiteral(", "))));
            }
        } else {
            m_serverInfo = discovered.value(QStringLiteral("_meta")).toObject().value(QStringLiteral("io.modelcontextprotocol/serverInfo")).toObject();
        }
    } catch (const Error &error) {
        // An older server answers server/discover with an error (method not
        // found, or "not initialized"): use its handshake instead.
        if (error.code() != QStringLiteral("server_error")) {
            throw;
        }
        missing = true;
    }
    if (missing) {
        m_version = McpProtocol::legacyVersion;
        const QJsonObject initialized = send(QStringLiteral("initialize"),
                                             {{QStringLiteral("protocolVersion"), McpProtocol::legacyVersion},
                                              {QStringLiteral("capabilities"), QJsonObject()},
                                              {QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("archivist")}, {QStringLiteral("version"), clientVersion}}}});
        const QString agreed = initialized.value(QStringLiteral("protocolVersion")).toString();
        if (!McpProtocol::supportedVersions().contains(agreed) && agreed != QStringLiteral("2025-06-18") && agreed != QStringLiteral("2025-03-26")) {
            throw Error(QStringLiteral("protocol_error"), QStringLiteral("\"%1\" answered with protocol %2.").arg(m_server.id, agreed));
        }
        m_version = agreed;
        m_serverInfo = initialized.value(QStringLiteral("serverInfo")).toObject();
        m_process->write(McpProtocol::notification(QStringLiteral("notifications/initialized")));
    }
}

QJsonArray Session::listTools()
{
    QJsonArray tools;
    QString cursor;
    for (int page = 0; page < 20; ++page) {
        QJsonObject params;
        if (!cursor.isEmpty()) {
            params.insert(QStringLiteral("cursor"), cursor);
        }
        const QJsonObject result = send(QStringLiteral("tools/list"), params);
        for (const QJsonValue &tool : result.value(QStringLiteral("tools")).toArray()) {
            tools.append(tool);
        }
        cursor = result.value(QStringLiteral("nextCursor")).toString();
        if (cursor.isEmpty()) {
            break;
        }
    }
    return tools;
}

QJsonObject Session::callTool(const QString &name, const QJsonObject &arguments)
{
    const QJsonObject result = send(QStringLiteral("tools/call"), {{QStringLiteral("name"), name}, {QStringLiteral("arguments"), arguments}});
    // Multi round-trip requests (a server asking the person for input) need
    // a person in the loop; a tool call can't answer them.
    if (result.value(QStringLiteral("resultType")).toString() == QStringLiteral("input_required")) {
        throw Error(QStringLiteral("input_required"), QStringLiteral("\"%1\" asked for input Archivist can't give from a tool call.").arg(m_server.id));
    }
    return result;
}

QJsonObject Session::send(const QString &method, QJsonObject params, bool *methodMissing)
{
    if (m_version == McpProtocol::latestVersion && method != QStringLiteral("initialize")) {
        const QString clientVersion = QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("0") : QCoreApplication::applicationVersion();
        params.insert(QStringLiteral("_meta"), McpProtocol::requestMeta(m_version, QStringLiteral("archivist"), clientVersion));
    }
    const int id = m_nextId++;
    m_process->write(McpProtocol::request(id, method, params));
    const QJsonObject response = readResponse(id);
    if (response.contains(QStringLiteral("error"))) {
        const QJsonObject error = response.value(QStringLiteral("error")).toObject();
        if (methodMissing && error.value(QStringLiteral("code")).toInt() == McpProtocol::methodNotFound) {
            *methodMissing = true;
        }
        throw Error(QStringLiteral("server_error"), QStringLiteral("\"%1\" refused %2: %3").arg(m_server.id, method, error.value(QStringLiteral("message")).toString().left(300)));
    }
    return response.value(QStringLiteral("result")).toObject();
}

QJsonObject Session::readResponse(int id)
{
    for (;;) {
        const QByteArray line = readLine();
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            throw Error(QStringLiteral("protocol_error"), QStringLiteral("\"%1\" wrote something that isn't a JSON-RPC message.").arg(m_server.id));
        }
        const QJsonObject message = document.object();
        if (message.contains(QStringLiteral("method"))) {
            // A request from the server (sampling, roots, elicitation in
            // older protocols): refused. A notification: ignored.
            if (message.contains(QStringLiteral("id"))) {
                m_process->write(McpProtocol::error(message.value(QStringLiteral("id")), McpProtocol::methodNotFound, QStringLiteral("Archivist doesn't serve this request.")));
            }
            continue;
        }
        if (message.value(QStringLiteral("id")).toInt(-1) == id) {
            return message;
        }
    }
}

QByteArray Session::readLine()
{
    for (;;) {
        if (m_process->canReadLine()) {
            QByteArray line = m_process->readLine(maxLineBytes);
            if (!line.endsWith('\n') && line.size() >= maxLineBytes - 1) {
                throw Error(QStringLiteral("protocol_error"), QStringLiteral("\"%1\" sent a message over 8 MB.").arg(m_server.id));
            }
            line = line.trimmed();
            if (!line.isEmpty()) {
                return line;
            }
            continue;
        }
        if (m_cancelled && m_cancelled()) {
            throw Error(QStringLiteral("cancelled"), QStringLiteral("Cancelled."));
        }
        if (now() >= m_deadline) {
            throw Error(QStringLiteral("timed_out"), QStringLiteral("\"%1\" didn't answer within %2 s.").arg(m_server.id).arg(m_server.timeoutSeconds));
        }
        if (m_process->state() == QProcess::NotRunning) {
            throw Error(QStringLiteral("protocol_error"), QStringLiteral("\"%1\" exited (code %2).").arg(m_server.id).arg(m_process->exitCode()));
        }
        m_process->waitForReadyRead(100);
    }
}
} // namespace McpClient
