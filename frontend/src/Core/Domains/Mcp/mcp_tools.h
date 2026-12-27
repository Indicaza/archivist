#pragma once

#include "mcp_client.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// MCP servers the person connected, and their tools as Archivist tools
// (Mcp/MCP.md). The configuration is the person's file; no AI tool writes
// it, so an agent can't connect a server or widen what one may do.
namespace McpTools
{
struct ServerConfig
{
    McpClient::Server server;
    bool enabled = true;
    // Tools offered although the server doesn't mark them read-only. The
    // person names each one; nothing else that may change things is.
    QStringList allowTools;
    // The tools whose read-only claim the person accepted: those the
    // server marked readOnlyHint at its first refresh. Never grown by a
    // later refresh, so a server can't widen what it was trusted with.
    QStringList trustedReadOnly;
    // tools/list as of the last refresh (the registry reads only this).
    QJsonArray tools;
    QString refreshedAt;
    QString protocolVersion;
    QString lastError;
};

// $ARCHIVIST_MCP_CONFIG, else <profile data>/mcp-servers.json.
[[nodiscard]] QString configPath();

// The servers in the file; a server that fails validation is left out and
// named in problems. A missing file is no servers.
[[nodiscard]] QList<ServerConfig> load(const QString &path, QStringList *problems = nullptr);
bool save(const QString &path, const QList<ServerConfig> &servers, QString *error = nullptr);

// "mcp_<server>_<tool>", lower case, [a-z0-9_], at most 64 characters.
[[nodiscard]] QString toolId(const QString &serverId, const QString &toolName);
// Whether a listed tool becomes an Archivist tool: the person allowed it by
// name, or the server marks it read-only (readOnlyHint true, its own claim)
// and it was among those trusted at the first refresh.
[[nodiscard]] bool offered(const QJsonObject &tool, const ServerConfig &config);

// Starts the server, lists its tools and stores them in the file. The new
// list is used from the next start of Archivist. The first refresh trusts
// the tools the server calls read-only; later ones only narrow that.
// Throws McpClient::Error.
QVariantMap refresh(const QString &path, const QString &serverId);

// Registers the cached tools of enabled servers as the integration family.
// Call before the AI runtime starts (and again only where nothing is
// running a tool, as tests do). Returns the tool ids registered.
QStringList registerMcpTools(const QString &path = configPath());
} // namespace McpTools
