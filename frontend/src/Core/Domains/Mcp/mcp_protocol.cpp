#include "mcp_protocol.h"

#include <QJsonDocument>

namespace McpProtocol
{
namespace
{
QByteArray line(const QJsonObject &message)
{
    // Compact JSON has no raw newlines (strings escape them).
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}
}

const QStringList &supportedVersions()
{
    static const QStringList versions{latestVersion, legacyVersion};
    return versions;
}

QJsonObject requestMeta(const QString &version, const QString &clientName, const QString &clientVersion)
{
    return {
        {QStringLiteral("io.modelcontextprotocol/protocolVersion"), version},
        {QStringLiteral("io.modelcontextprotocol/clientCapabilities"), QJsonObject()},
        {QStringLiteral("io.modelcontextprotocol/clientInfo"), QJsonObject{{QStringLiteral("name"), clientName}, {QStringLiteral("version"), clientVersion}}},
    };
}

QByteArray request(int id, const QString &method, const QJsonObject &params)
{
    QJsonObject message{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("method"), method}};
    if (!params.isEmpty()) {
        message.insert(QStringLiteral("params"), params);
    }
    return line(message);
}

QByteArray notification(const QString &method, const QJsonObject &params)
{
    QJsonObject message{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), method}};
    if (!params.isEmpty()) {
        message.insert(QStringLiteral("params"), params);
    }
    return line(message);
}

QByteArray result(const QJsonValue &id, const QJsonObject &result)
{
    return line({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
}

QByteArray error(const QJsonValue &id, int code, const QString &message, const QJsonValue &data)
{
    QJsonObject body{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!data.isUndefined() && !data.isNull()) {
        body.insert(QStringLiteral("data"), data);
    }
    return line({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("error"), body}});
}
} // namespace McpProtocol
