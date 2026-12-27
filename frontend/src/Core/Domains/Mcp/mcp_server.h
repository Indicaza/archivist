#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <optional>

// Archivist's narrow MCP server (tools/archivist-mcp, Mcp/MCP.md): one
// folder the person names when they configure the client, read-only. It
// lists, reads and searches text files under that folder and nothing else:
// no database, chats, memories, credentials, network or commands, and no
// listener (stdio only, started by the client as the person).
class McpFolderServer final
{
public:
    explicit McpFolderServer(QString root);

    [[nodiscard]] bool valid() const { return !m_root.isEmpty(); }
    [[nodiscard]] QString root() const { return m_root; }

    // One message in, the reply to write (nothing for a notification).
    [[nodiscard]] std::optional<QByteArray> handle(const QByteArray &line);

private:
    [[nodiscard]] QJsonObject tools() const;
    [[nodiscard]] QJsonObject call(const QString &name, const QJsonObject &arguments) const;
    [[nodiscard]] QString resolve(const QString &relative, QString *error) const;
    [[nodiscard]] QJsonObject listFiles(const QJsonObject &arguments) const;
    [[nodiscard]] QJsonObject readFile(const QJsonObject &arguments) const;
    [[nodiscard]] QJsonObject searchText(const QJsonObject &arguments) const;

    QString m_root;
    bool m_legacy = false; // the client used the 2025-11-25 handshake
};
