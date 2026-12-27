#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// MCP messages over stdio (Mcp/MCP.md): JSON-RPC 2.0, one message per line,
// no embedded newlines. Archivist speaks 2026-07-28 (stateless: protocol
// version and client capabilities in each request's _meta) and falls back
// to 2025-11-25 (initialize handshake) for servers that don't know
// server/discover.
namespace McpProtocol
{
inline const QString latestVersion = QStringLiteral("2026-07-28");
inline const QString legacyVersion = QStringLiteral("2025-11-25");
[[nodiscard]] const QStringList &supportedVersions();

// JSON-RPC error codes used here.
inline constexpr int parseError = -32700;
inline constexpr int invalidRequest = -32600;
inline constexpr int methodNotFound = -32601;
inline constexpr int invalidParams = -32602;
inline constexpr int internalError = -32603;
inline constexpr int unsupportedProtocolVersion = -32022;

// The _meta a 2026-07-28 request carries.
[[nodiscard]] QJsonObject requestMeta(const QString &version, const QString &clientName, const QString &clientVersion);

[[nodiscard]] QByteArray request(int id, const QString &method, const QJsonObject &params);
[[nodiscard]] QByteArray notification(const QString &method, const QJsonObject &params = {});
[[nodiscard]] QByteArray result(const QJsonValue &id, const QJsonObject &result);
[[nodiscard]] QByteArray error(const QJsonValue &id, int code, const QString &message, const QJsonValue &data = {});
} // namespace McpProtocol
