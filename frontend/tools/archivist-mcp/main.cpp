// archivist-mcp: Archivist's narrow MCP server (src/Core/Domains/Mcp/MCP.md).
//
//   archivist-mcp --folder <folder>
//
// Serves one folder, read-only, over stdio to the MCP client that started
// it (protocol 2026-07-28, or 2025-11-25 after an initialize handshake):
// list_files, read_file and search_text. It opens no database, holds no
// credentials, runs no commands and listens on no port, so a client gets
// what the person could read in that folder and nothing of Archivist's own
// authority. Secrets-like files (.env, keys) and tool folders (.git,
// node_modules) are never served.
#include "Core/Domains/Mcp/mcp_server.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <cstdio>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("archivist-mcp"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Serve one folder, read-only, to an MCP client over stdio."));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption folder(QStringLiteral("folder"), QStringLiteral("The folder to share (read-only)."), QStringLiteral("folder"));
    parser.addOption(folder);
    parser.process(app);

    McpFolderServer server(parser.value(folder));
    if (!server.valid()) {
        std::fprintf(stderr, "archivist-mcp: --folder must name an existing folder.\n");
        return 2;
    }

    QFile input;
    QFile output;
    if (!input.open(stdin, QIODevice::ReadOnly) || !output.open(stdout, QIODevice::WriteOnly)) {
        std::fprintf(stderr, "archivist-mcp: can't open stdio.\n");
        return 1;
    }
    for (;;) {
        const QByteArray line = input.readLine(8 * 1024 * 1024);
        if (line.isEmpty()) {
            return 0; // the client closed stdin
        }
        if (line.trimmed().isEmpty()) {
            continue;
        }
        if (const auto reply = server.handle(line.trimmed())) {
            output.write(*reply);
            output.flush();
        }
    }
}
