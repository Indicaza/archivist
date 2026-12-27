#include "mcp_server.h"

#include "mcp_protocol.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace
{
constexpr qint64 maxFileBytes = 1024 * 1024;
constexpr int maxListed = 500;
constexpr int maxMatches = 50;
constexpr int maxSearchedFiles = 4000;

const QString serverName = QStringLiteral("archivist-folder");

QJsonObject text(const QString &value, bool isError = false)
{
    QJsonObject result{{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), value}}}}};
    if (isError) {
        result.insert(QStringLiteral("isError"), true);
    }
    return result;
}

// Folders that aren't the person's documents, and files that usually hold
// secrets: never listed, read or searched, even inside the shared folder.
bool skipped(const QString &name)
{
    static const QRegularExpression secret(QStringLiteral("^(\\.env(\\..*)?|.*\\.(pem|key|p12|pfx|keychain)|id_(rsa|dsa|ecdsa|ed25519)(\\.pub)?|"
                                                          "\\.npmrc|\\.netrc|\\.pypirc|credentials(\\..*)?|secrets?(\\..*)?)$"),
                                           QRegularExpression::CaseInsensitiveOption);
    return name == QStringLiteral(".git") || name == QStringLiteral("node_modules") || name == QStringLiteral(".archivist")
        || name == QStringLiteral(".ssh") || secret.match(name).hasMatch();
}

// Text a person would read: no NUL bytes near the start.
bool looksLikeText(const QByteArray &head)
{
    return !head.left(8192).contains('\0');
}

QJsonObject readOnly(const QString &title)
{
    return {{QStringLiteral("title"), title}, {QStringLiteral("readOnlyHint"), true}, {QStringLiteral("destructiveHint"), false},
            {QStringLiteral("idempotentHint"), true}, {QStringLiteral("openWorldHint"), false}};
}
}

McpFolderServer::McpFolderServer(QString root)
{
    const QFileInfo info(root);
    if (info.isDir()) {
        m_root = info.canonicalFilePath();
    }
}

QString McpFolderServer::resolve(const QString &relative, QString *error) const
{
    const QString cleaned = QDir::cleanPath(relative.isEmpty() ? QStringLiteral(".") : relative);
    if (QDir::isAbsolutePath(cleaned) || cleaned == QStringLiteral("..") || cleaned.startsWith(QStringLiteral("../"))) {
        *error = QStringLiteral("Paths are relative to the shared folder and stay inside it.");
        return {};
    }
    const QFileInfo info(QDir(m_root).filePath(cleaned));
    const QString canonical = info.canonicalFilePath();
    // canonicalFilePath resolves links, so a link out of the folder fails here.
    if (canonical.isEmpty() || (canonical != m_root && !canonical.startsWith(m_root + QLatin1Char('/')))) {
        *error = canonical.isEmpty() ? QStringLiteral("No such file or folder: %1").arg(cleaned) : QStringLiteral("That path leaves the shared folder.");
        return {};
    }
    if (canonical != m_root) {
        for (const QString &part : QDir(m_root).relativeFilePath(canonical).split(QLatin1Char('/'))) {
            if (skipped(part)) {
                *error = QStringLiteral("That isn't shared: secrets and tool folders stay private.");
                return {};
            }
        }
    }
    return canonical;
}

QJsonObject McpFolderServer::tools() const
{
    const auto schema = [](const QJsonObject &properties, const QJsonArray &required) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties},
                           {QStringLiteral("required"), required}, {QStringLiteral("additionalProperties"), false}};
    };
    const auto string = [](const QString &description) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("description"), description}};
    };
    const auto integer = [](int minimum, int maximum) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}, {QStringLiteral("minimum"), minimum}, {QStringLiteral("maximum"), maximum}};
    };
    // Sorted by name: a deterministic order lets clients cache the list.
    QJsonArray list{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("list_files")},
                    {QStringLiteral("description"), QStringLiteral("List files and folders in the shared folder (one level), with sizes.")},
                    {QStringLiteral("inputSchema"), schema({{QStringLiteral("path"), string(QStringLiteral("Folder relative to the shared folder; \"\" for its top."))}}, {})},
                    {QStringLiteral("annotations"), readOnly(QStringLiteral("List files"))}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("read_file")},
                    {QStringLiteral("description"), QStringLiteral("Read lines of a text file in the shared folder (at most 400 lines a call).")},
                    {QStringLiteral("inputSchema"), schema({{QStringLiteral("path"), string(QStringLiteral("File relative to the shared folder."))},
                                                            {QStringLiteral("startLine"), integer(1, 10000000)},
                                                            {QStringLiteral("lineCount"), integer(1, 400)}},
                                                           {QStringLiteral("path")})},
                    {QStringLiteral("annotations"), readOnly(QStringLiteral("Read file"))}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("search_text")},
                    {QStringLiteral("description"), QStringLiteral("Find lines containing some text (any case) in the shared folder's text files.")},
                    {QStringLiteral("inputSchema"), schema({{QStringLiteral("query"), string(QStringLiteral("Text to find."))},
                                                            {QStringLiteral("path"), string(QStringLiteral("Only under this folder; \"\" for all."))}},
                                                           {QStringLiteral("query")})},
                    {QStringLiteral("annotations"), readOnly(QStringLiteral("Search text"))}},
    };
    QJsonObject result{{QStringLiteral("tools"), list}, {QStringLiteral("ttlMs"), 3600000}, {QStringLiteral("cacheScope"), QStringLiteral("private")}};
    return result;
}

QJsonObject McpFolderServer::listFiles(const QJsonObject &arguments) const
{
    QString error;
    const QString folder = resolve(arguments.value(QStringLiteral("path")).toString(), &error);
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        return text(error.isEmpty() ? QStringLiteral("Not a folder.") : error, true);
    }
    QStringList lines;
    const QFileInfoList entries = QDir(folder).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::DirsFirst | QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (skipped(entry.fileName())) {
            continue;
        }
        if (lines.size() >= maxListed) {
            lines.append(QStringLiteral("… %1 more").arg(entries.size() - maxListed));
            break;
        }
        const QString relative = QDir(m_root).relativeFilePath(entry.absoluteFilePath());
        lines.append(entry.isDir() ? relative + QLatin1Char('/') : QStringLiteral("%1 (%2 bytes)").arg(relative).arg(entry.size()));
    }
    return text(lines.isEmpty() ? QStringLiteral("(empty)") : lines.join(QLatin1Char('\n')));
}

QJsonObject McpFolderServer::readFile(const QJsonObject &arguments) const
{
    QString error;
    const QString path = resolve(arguments.value(QStringLiteral("path")).toString(), &error);
    if (path.isEmpty() || !QFileInfo(path).isFile()) {
        return text(error.isEmpty() ? QStringLiteral("Not a file.") : error, true);
    }
    QFile file(path);
    if (QFileInfo(path).size() > maxFileBytes || !file.open(QIODevice::ReadOnly)) {
        return text(QStringLiteral("The file is over 1 MB or can't be read."), true);
    }
    const QByteArray bytes = file.readAll();
    if (!looksLikeText(bytes)) {
        return text(QStringLiteral("Not a text file."), true);
    }
    const QStringList all = QString::fromUtf8(bytes).split(QLatin1Char('\n'));
    const int start = std::max(1, arguments.value(QStringLiteral("startLine")).toInt(1));
    const int count = std::clamp(arguments.value(QStringLiteral("lineCount")).toInt(200), 1, 400);
    QStringList lines;
    for (int number = start; number < start + count && number <= all.size(); ++number) {
        lines.append(QStringLiteral("%1: %2").arg(number).arg(all.at(number - 1)));
    }
    QString header = QStringLiteral("%1, lines %2-%3 of %4").arg(QDir(m_root).relativeFilePath(path)).arg(start).arg(std::min<qsizetype>(start + count - 1, all.size())).arg(all.size());
    return text(header + QLatin1Char('\n') + lines.join(QLatin1Char('\n')));
}

QJsonObject McpFolderServer::searchText(const QJsonObject &arguments) const
{
    const QString query = arguments.value(QStringLiteral("query")).toString();
    if (query.trimmed().isEmpty() || query.size() > 200) {
        return text(QStringLiteral("query is 1 to 200 characters."), true);
    }
    QString error;
    const QString folder = resolve(arguments.value(QStringLiteral("path")).toString(), &error);
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        return text(error.isEmpty() ? QStringLiteral("Not a folder.") : error, true);
    }
    QStringList matches;
    int searched = 0;
    QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext() && matches.size() < maxMatches && searched < maxSearchedFiles) {
        const QString path = it.next();
        const QString relative = QDir(m_root).relativeFilePath(path);
        bool hidden = false;
        for (const QString &part : relative.split(QLatin1Char('/'))) {
            hidden = hidden || skipped(part);
        }
        // Skip what the folder excludes, links out of it and large files.
        const QString canonical = QFileInfo(path).canonicalFilePath();
        if (hidden || !canonical.startsWith(m_root + QLatin1Char('/')) || QFileInfo(path).size() > maxFileBytes) {
            continue;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        ++searched;
        const QByteArray bytes = file.readAll();
        if (!looksLikeText(bytes)) {
            continue;
        }
        const QStringList lines = QString::fromUtf8(bytes).split(QLatin1Char('\n'));
        for (qsizetype index = 0; index < lines.size() && matches.size() < maxMatches; ++index) {
            if (lines.at(index).contains(query, Qt::CaseInsensitive)) {
                matches.append(QStringLiteral("%1:%2: %3").arg(relative).arg(index + 1).arg(lines.at(index).trimmed().left(240)));
            }
        }
    }
    std::sort(matches.begin(), matches.end());
    return text(matches.isEmpty() ? QStringLiteral("No matches in %1 files.").arg(searched) : matches.join(QLatin1Char('\n')));
}

QJsonObject McpFolderServer::call(const QString &name, const QJsonObject &arguments) const
{
    if (name == QStringLiteral("list_files")) {
        return listFiles(arguments);
    }
    if (name == QStringLiteral("read_file")) {
        return readFile(arguments);
    }
    if (name == QStringLiteral("search_text")) {
        return searchText(arguments);
    }
    return text(QStringLiteral("No tool named %1.").arg(name), true);
}

std::optional<QByteArray> McpFolderServer::handle(const QByteArray &line)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return McpProtocol::error(QJsonValue::Null, McpProtocol::parseError, QStringLiteral("Not JSON."));
    }
    const QJsonObject message = document.object();
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonValue id = message.value(QStringLiteral("id"));
    if (id.isUndefined()) {
        return std::nullopt; // a notification (notifications/initialized and the like)
    }
    if (method.isEmpty()) {
        return McpProtocol::error(id, McpProtocol::invalidRequest, QStringLiteral("No method."));
    }
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    const QJsonObject serverInfo{{QStringLiteral("name"), serverName}, {QStringLiteral("version"), QStringLiteral("1")}};
    const QJsonObject capabilities{{QStringLiteral("tools"), QJsonObject()}};

    // The older handshake.
    if (method == QStringLiteral("initialize")) {
        m_legacy = true;
        return McpProtocol::result(id, {{QStringLiteral("protocolVersion"), McpProtocol::legacyVersion}, {QStringLiteral("capabilities"), capabilities},
                                        {QStringLiteral("serverInfo"), serverInfo}});
    }
    const QJsonObject meta{{QStringLiteral("io.modelcontextprotocol/serverInfo"), serverInfo}};
    const auto complete = [&](QJsonObject result) {
        result.insert(QStringLiteral("resultType"), QStringLiteral("complete"));
        result.insert(QStringLiteral("_meta"), meta);
        return McpProtocol::result(id, result);
    };
    if (method == QStringLiteral("server/discover")) {
        return complete({{QStringLiteral("supportedVersions"), QJsonArray::fromStringList(McpProtocol::supportedVersions())},
                         {QStringLiteral("capabilities"), capabilities},
                         {QStringLiteral("instructions"), QStringLiteral("Read-only access to one folder the person shared. Paths are relative to it.")},
                         {QStringLiteral("ttlMs"), 3600000},
                         {QStringLiteral("cacheScope"), QStringLiteral("private")}});
    }
    // Every other request states its version (or follows the handshake).
    if (!m_legacy) {
        const QString requested = params.value(QStringLiteral("_meta")).toObject().value(QStringLiteral("io.modelcontextprotocol/protocolVersion")).toString();
        if (requested != McpProtocol::latestVersion) {
            return McpProtocol::error(id, McpProtocol::unsupportedProtocolVersion, QStringLiteral("Unsupported protocol version"),
                                      QJsonObject{{QStringLiteral("supported"), QJsonArray::fromStringList(McpProtocol::supportedVersions())},
                                                  {QStringLiteral("requested"), requested}});
        }
    }
    if (method == QStringLiteral("tools/list")) {
        return complete(tools());
    }
    if (method == QStringLiteral("tools/call")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            return McpProtocol::error(id, McpProtocol::invalidParams, QStringLiteral("tools/call needs a name."));
        }
        return complete(call(name, params.value(QStringLiteral("arguments")).toObject()));
    }
    return McpProtocol::error(id, McpProtocol::methodNotFound, QStringLiteral("Method not found: %1").arg(method));
}
