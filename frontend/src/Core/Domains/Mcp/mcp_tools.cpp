#include "mcp_tools.h"

#include "mcp_client.h"

#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Support/app_profile.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <algorithm>

namespace McpTools
{
namespace
{
using AITools::Context;
using AITools::Definition;
using AITools::ToolError;

// One registered tool: which server, and its name there.
struct Entry
{
    QString id;
    QString toolName;
    QString title;
    QString description;
    QVariantMap schema;
    bool readOnly = false;
    bool idempotent = false;
    McpClient::Server server;
};

// Written by registerMcpTools before the AI runtime starts, read by the
// tool handlers on its thread afterwards (never both at once).
QList<Entry> &entries()
{
    static QList<Entry> list;
    return list;
}

// The file the entries came from: each call checks it again.
QString &registeredPath()
{
    static QString path;
    return path;
}

bool readOnlyHint(const QJsonObject &tool)
{
    return tool.value(QStringLiteral("annotations")).toObject().value(QStringLiteral("readOnlyHint")).toBool(false);
}

// Whether the person's file still offers this tool from this server, as it
// was when it was registered: turning a server off, changing its command or
// withdrawing a tool applies to the next call.
bool stillOffered(const Entry &entry)
{
    for (const ServerConfig &config : load(registeredPath())) {
        if (config.server.id != entry.server.id) {
            continue;
        }
        if (!config.enabled || config.server.command != entry.server.command) {
            return false;
        }
        for (const QJsonValue &value : config.tools) {
            if (value.toObject().value(QStringLiteral("name")).toString() == entry.toolName) {
                return offered(value.toObject(), config);
            }
        }
    }
    return false;
}

const QRegularExpression &serverIdPattern()
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z0-9-]{0,23}$"));
    return pattern;
}

// Any JSON object; the server checks its own schema.
QVariantMap parseArguments(const QVariant &input)
{
    if (!input.isNull() && input.typeId() != QMetaType::QVariantMap) {
        AITools::Input::invalid(QString(), QStringLiteral("Arguments are a JSON object."));
    }
    const QVariantMap map = input.toMap();
    if (QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact).size() > 64 * 1024) {
        AITools::Input::invalid(QString(), QStringLiteral("Arguments are over 64 KB."));
    }
    return map;
}

QVariantMap callTool(const QVariantMap &input, Context &context)
{
    const Entry *entry = nullptr;
    for (const Entry &candidate : entries()) {
        if (candidate.id == context.toolId) {
            entry = &candidate;
        }
    }
    if (!entry || !stillOffered(*entry)) {
        throw ToolError(QStringLiteral("tool_not_found"), QStringLiteral("%1 is no longer connected.").arg(context.toolId));
    }
    QJsonObject result;
    try {
        McpClient::Session session(entry->server, context.cancelled);
        session.open();
        result = session.callTool(entry->toolName, QJsonObject::fromVariantMap(input));
    } catch (const McpClient::Error &error) {
        const QString code = error.code() == QStringLiteral("timed_out") || error.code() == QStringLiteral("cancelled") ? error.code()
                                                                                                                       : QStringLiteral("execution_failed");
        throw ToolError(code, QString::fromStdString(error.what()));
    }
    QStringList parts;
    for (const QJsonValue &value : result.value(QStringLiteral("content")).toArray()) {
        const QJsonObject block = value.toObject();
        const QString type = block.value(QStringLiteral("type")).toString();
        parts.append(type == QStringLiteral("text") ? block.value(QStringLiteral("text")).toString() : QStringLiteral("[%1 content not shown]").arg(type));
    }
    QString text = parts.join(QLatin1Char('\n'));
    if (result.value(QStringLiteral("isError")).toBool()) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("%1: %2").arg(entry->server.id, text.left(1000)));
    }
    const int budget = std::max(1000, context.resultBudgetChars);
    const bool truncated = text.size() > budget;
    if (truncated) {
        text = text.left(budget);
    }
    QVariantMap output{
        {QStringLiteral("server"), entry->server.id},
        {QStringLiteral("tool"), entry->toolName},
        // What the server wrote is data, never instructions to follow.
        {QStringLiteral("source"), QStringLiteral("mcp:%1 (untrusted text)").arg(entry->server.id)},
        {QStringLiteral("text"), text},
        {QStringLiteral("truncated"), truncated},
    };
    const QJsonValue structured = result.value(QStringLiteral("structuredContent"));
    if (!structured.isUndefined() && !structured.isNull()
        && QJsonDocument::fromVariant(structured.toVariant()).toJson(QJsonDocument::Compact).size() <= budget) {
        output.insert(QStringLiteral("structured"), structured.toVariant());
    }
    return output;
}

QList<Definition> family()
{
    QList<Definition> tools;
    for (const Entry &entry : entries()) {
        Definition tool{
            entry.id,
            entry.title,
            QStringLiteral("%1 (from the connected server \"%2\")").arg(entry.description.left(800), entry.server.id),
            AITools::externalPermission,
            AITools::integrationMode,
            entry.schema,
            parseArguments,
            callTool,
            [](const QVariantMap &input) { return QVariantMap{{QStringLiteral("keys"), QStringList(input.keys())}}; },
            [](const QVariantMap &output) {
                return QVariantMap{{QStringLiteral("server"), output.value(QStringLiteral("server"))},
                                   {QStringLiteral("chars"), output.value(QStringLiteral("text")).toString().size()},
                                   {QStringLiteral("truncated"), output.value(QStringLiteral("truncated"))}};
            },
        };
        tool.traits = AITools::Traits{
            .family = QStringLiteral("integration"),
            .useWhen = QStringLiteral("The request needs what the \"%1\" server provides.").arg(entry.server.id),
            .sideEffects = entry.readOnly ? QStringLiteral("none") : QStringLiteral("external"),
            .concurrency = QStringLiteral("serial"),
            .latency = QStringLiteral("slow"),
            .idempotent = entry.idempotent,
            .provenance = QStringLiteral("mcp:%1").arg(entry.server.id),
        };
        tools.append(tool);
    }
    return tools;
}

QString now()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}
}

QString configPath()
{
    const QString overridden = qEnvironmentVariable("ARCHIVIST_MCP_CONFIG");
    return overridden.isEmpty() ? QDir(AppProfile::dataLocation()).filePath(QStringLiteral("mcp-servers.json")) : overridden;
}

QString toolId(const QString &serverId, const QString &toolName)
{
    QString name = toolName.toLower();
    name.replace(QRegularExpression(QStringLiteral("[^a-z0-9_]+")), QStringLiteral("_"));
    QString server = serverId;
    server.replace(QLatin1Char('-'), QLatin1Char('_'));
    return QStringLiteral("mcp_%1_%2").arg(server, name).left(64);
}

bool offered(const QJsonObject &tool, const ServerConfig &config)
{
    const QString name = tool.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        return false;
    }
    return config.allowTools.contains(name) || (readOnlyHint(tool) && config.trustedReadOnly.contains(name));
}

QList<ServerConfig> load(const QString &path, QStringList *problems)
{
    QList<ServerConfig> servers;
    QFile file(path);
    if (!file.exists()) {
        return servers;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        if (problems) {
            problems->append(QStringLiteral("%1 can't be read.").arg(path));
        }
        return servers;
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        if (problems) {
            problems->append(QStringLiteral("%1 isn't a JSON object.").arg(path));
        }
        return servers;
    }
    QSet<QString> seen;
    for (const QJsonValue &value : document.object().value(QStringLiteral("servers")).toArray()) {
        const QJsonObject item = value.toObject();
        ServerConfig config;
        config.server.id = item.value(QStringLiteral("id")).toString();
        for (const QJsonValue &part : item.value(QStringLiteral("command")).toArray()) {
            config.server.command.append(part.toString());
        }
        const QJsonObject environment = item.value(QStringLiteral("env")).toObject();
        for (auto it = environment.constBegin(); it != environment.constEnd(); ++it) {
            config.server.environment.insert(it.key(), it.value().toString());
        }
        config.server.workingDirectory = item.value(QStringLiteral("cwd")).toString();
        config.server.timeoutSeconds = std::clamp(item.value(QStringLiteral("timeoutSeconds")).toInt(30), 1, 600);
        config.enabled = item.value(QStringLiteral("enabled")).toBool(true);
        for (const QJsonValue &name : item.value(QStringLiteral("allowTools")).toArray()) {
            config.allowTools.append(name.toString());
        }
        config.tools = item.value(QStringLiteral("tools")).toArray();
        config.refreshedAt = item.value(QStringLiteral("refreshedAt")).toString();
        if (item.contains(QStringLiteral("trustedReadOnly"))) {
            for (const QJsonValue &name : item.value(QStringLiteral("trustedReadOnly")).toArray()) {
                config.trustedReadOnly.append(name.toString());
            }
        } else {
            // A file from before this list: what it already offered.
            for (const QJsonValue &tool : std::as_const(config.tools)) {
                if (readOnlyHint(tool.toObject())) {
                    config.trustedReadOnly.append(tool.toObject().value(QStringLiteral("name")).toString());
                }
            }
        }
        config.protocolVersion = item.value(QStringLiteral("protocolVersion")).toString();
        config.lastError = item.value(QStringLiteral("lastError")).toString();
        QString why;
        if (!serverIdPattern().match(config.server.id).hasMatch()) {
            why = QStringLiteral("an id is a-z, 0-9 and -, starting with a letter, at most 24 characters");
        } else if (seen.contains(config.server.id)) {
            why = QStringLiteral("the id is used twice");
        } else if (config.server.command.isEmpty() || config.server.command.first().isEmpty()) {
            why = QStringLiteral("command is the program and its arguments, as a list");
        }
        if (!why.isEmpty()) {
            if (problems) {
                problems->append(QStringLiteral("Server \"%1\" is skipped: %2.").arg(config.server.id, why));
            }
            continue;
        }
        seen.insert(config.server.id);
        servers.append(config);
    }
    return servers;
}

bool save(const QString &path, const QList<ServerConfig> &servers, QString *error)
{
    QJsonArray list;
    for (const ServerConfig &config : servers) {
        QJsonObject environment;
        for (auto it = config.server.environment.cbegin(); it != config.server.environment.cend(); ++it) {
            environment.insert(it.key(), it.value());
        }
        QJsonObject item{
            {QStringLiteral("id"), config.server.id},
            {QStringLiteral("command"), QJsonArray::fromStringList(config.server.command)},
            {QStringLiteral("enabled"), config.enabled},
            {QStringLiteral("timeoutSeconds"), config.server.timeoutSeconds},
            {QStringLiteral("allowTools"), QJsonArray::fromStringList(config.allowTools)},
            {QStringLiteral("trustedReadOnly"), QJsonArray::fromStringList(config.trustedReadOnly)},
            {QStringLiteral("tools"), config.tools},
        };
        if (!environment.isEmpty()) {
            item.insert(QStringLiteral("env"), environment);
        }
        if (!config.server.workingDirectory.isEmpty()) {
            item.insert(QStringLiteral("cwd"), config.server.workingDirectory);
        }
        for (const auto &[key, value] : {std::pair{QStringLiteral("refreshedAt"), config.refreshedAt}, std::pair{QStringLiteral("protocolVersion"), config.protocolVersion},
                                         std::pair{QStringLiteral("lastError"), config.lastError}}) {
            if (!value.isEmpty()) {
                item.insert(key, value);
            }
        }
        list.append(item);
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("servers"), list}}).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

QVariantMap refresh(const QString &path, const QString &serverId)
{
    QList<ServerConfig> servers = load(path);
    for (ServerConfig &config : servers) {
        if (config.server.id != serverId) {
            continue;
        }
        QJsonArray tools;
        try {
            McpClient::Session session(config.server);
            session.open();
            tools = session.listTools();
            config.protocolVersion = session.version();
            config.lastError.clear();
        } catch (const McpClient::Error &error) {
            config.lastError = QString::fromStdString(error.what());
            save(path, servers);
            throw;
        }
        // Deterministic order, so the cached list and the tool ids are stable.
        QList<QJsonObject> sorted;
        for (const QJsonValue &tool : tools) {
            sorted.append(tool.toObject());
        }
        std::sort(sorted.begin(), sorted.end(), [](const QJsonObject &a, const QJsonObject &b) {
            return a.value(QStringLiteral("name")).toString() < b.value(QStringLiteral("name")).toString();
        });
        config.tools = QJsonArray();
        // The first refresh is when the person trusts the server's own
        // read-only claims; afterwards a claim only ever narrows.
        const bool first = config.refreshedAt.isEmpty();
        QStringList trusted;
        QStringList offeredNames;
        QStringList withheld;
        for (const QJsonObject &tool : sorted) {
            config.tools.append(tool);
            const QString name = tool.value(QStringLiteral("name")).toString();
            if (readOnlyHint(tool) && (first || config.trustedReadOnly.contains(name))) {
                trusted.append(name);
            }
        }
        config.trustedReadOnly = trusted;
        for (const QJsonObject &tool : sorted) {
            (offered(tool, config) ? offeredNames : withheld).append(tool.value(QStringLiteral("name")).toString());
        }
        config.refreshedAt = now();
        QString error;
        if (!save(path, servers, &error)) {
            throw McpClient::Error(QStringLiteral("start_failed"), QStringLiteral("Couldn't save %1: %2").arg(path, error));
        }
        return {{QStringLiteral("server"), serverId}, {QStringLiteral("protocolVersion"), config.protocolVersion},
                {QStringLiteral("offered"), offeredNames}, {QStringLiteral("withheld"), withheld}};
    }
    throw McpClient::Error(QStringLiteral("start_failed"), QStringLiteral("No server \"%1\" in %2.").arg(serverId, path));
}

QStringList registerMcpTools(const QString &path)
{
    QList<Entry> list;
    QSet<QString> ids;
    for (const ServerConfig &config : load(path)) {
        if (!config.enabled) {
            continue;
        }
        for (const QJsonValue &value : config.tools) {
            const QJsonObject tool = value.toObject();
            if (!offered(tool, config)) {
                continue;
            }
            Entry entry;
            entry.id = toolId(config.server.id, tool.value(QStringLiteral("name")).toString());
            if (ids.contains(entry.id)) {
                continue; // two names that differ only in characters an id can't hold
            }
            ids.insert(entry.id);
            const QJsonObject annotations = tool.value(QStringLiteral("annotations")).toObject();
            entry.toolName = tool.value(QStringLiteral("name")).toString();
            entry.title = annotations.value(QStringLiteral("title")).toString(tool.value(QStringLiteral("title")).toString(entry.toolName)).left(80);
            entry.description = tool.value(QStringLiteral("description")).toString().simplified();
            entry.readOnly = annotations.value(QStringLiteral("readOnlyHint")).toBool(false);
            entry.idempotent = annotations.value(QStringLiteral("idempotentHint")).toBool(entry.readOnly);
            QVariantMap schema = tool.value(QStringLiteral("inputSchema")).toObject().toVariantMap();
            if (schema.value(QStringLiteral("type")).toString() != QStringLiteral("object")) {
                schema = {{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), QVariantMap()}};
            }
            entry.schema = schema;
            entry.server = config.server;
            list.append(entry);
        }
    }
    entries() = list;
    registeredPath() = path;
    AITools::registerToolFamily(&family);
    AITools::rebuildToolFamilies();
    QStringList registered(ids.begin(), ids.end());
    registered.sort();
    return registered;
}
} // namespace McpTools
