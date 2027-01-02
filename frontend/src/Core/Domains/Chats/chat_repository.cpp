#include "chat_repository.h"

#include "Core/Domains/UserIntelligence/user_hats.h"

#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/js_compat.h"
#include "Core/Support/json_values.h"
#include "Core/Support/transactions.h"
#include "Core/core_error.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <QJsonObject>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

const QString chatSelect = QStringLiteral(
    "SELECT chats.id, chats.library_id, libraries.name AS library_name, chats.title, chats.agent_id, "
    "chats.archived_at, chats.created_at, chats.updated_at, chats.hat_id "
    "FROM chats LEFT JOIN libraries ON libraries.id = chats.library_id "
);

// failure_reason: what the failed AI Run said, so a failed reply can say why.
const QString messageColumns = QStringLiteral(
    "id, chat_id, role, content, status, created_at, updated_at, turn_sources, "
    "(SELECT ai_runs.error_message FROM ai_runs WHERE ai_runs.assistant_message_id = messages.id "
    "AND ai_runs.status = 'failed') AS failure_reason");

const QString attachmentSelect = QStringLiteral(
    "SELECT chat_file_attachments.id, chat_file_attachments.chat_id, library_files.library_id, "
    "libraries.name AS library_name, library_files.id AS file_id, library_files.name AS file_name, "
    "library_files.relative_path, library_files.extension, library_files.size_bytes, "
    "library_files.status AS file_status, chat_file_attachments.created_at "
    "FROM chat_file_attachments "
    "INNER JOIN library_files ON library_files.id = chat_file_attachments.library_file_id "
    "INNER JOIN libraries ON libraries.id = library_files.library_id "
);

QString defaultAgentId()
{
    return AgentDefaults::defaultAgentId;
}

void requireUuid(const QString &value, const QString &message)
{
    if (!isUuid(value)) {
        throw CoreError(message);
    }
}

QVariantList chatAgentIds(CoreDatabase &database, const QString &chatId)
{
    QVariantList ids;
    const auto rows = database
        .prepare(QStringLiteral(
            "SELECT chat_agents.agent_id FROM chat_agents "
            "INNER JOIN agents ON agents.id = chat_agents.agent_id "
            "WHERE chat_agents.chat_id = ? AND agents.archived_at IS NULL "
            "ORDER BY chat_agents.position ASC, chat_agents.created_at ASC"
        ))
        .bind(1, chatId)
        .all();

    for (const QVariantMap &row : rows) {
        ids.append(row.value(QStringLiteral("agent_id")));
    }

    return ids;
}

QVariantMap mapChat(CoreDatabase &database, const QVariantMap &row)
{
    const QString id = row.value(QStringLiteral("id")).toString();
    const QString agentId = row.value(QStringLiteral("agent_id")).toString();

    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("libraryId"), nullable(row.value(QStringLiteral("library_id")))},
        {QStringLiteral("libraryName"), nullable(row.value(QStringLiteral("library_name")))},
        {QStringLiteral("title"), row.value(QStringLiteral("title"))},
        {QStringLiteral("agentId"), agentId.isEmpty() ? defaultAgentId() : agentId},
        {QStringLiteral("agentIds"), chatAgentIds(database, id)},
        // The Hat the conversation belongs to: null before its first reply
        // binds it, "none" after its Hat was deleted (UserHats).
        {QStringLiteral("hatId"), nullable(row.value(QStringLiteral("hat_id")))},
        {QStringLiteral("archivedAt"), nullable(row.value(QStringLiteral("archived_at")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
}

QVariantMap mapMessage(const QVariantMap &row)
{
    QVariantMap message{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
        {QStringLiteral("role"), row.value(QStringLiteral("role"))},
        {QStringLiteral("content"), row.value(QStringLiteral("content"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
    const QString failure = row.value(QStringLiteral("failure_reason")).toString().trimmed();
    if (!failure.isEmpty() && row.value(QStringLiteral("status")).toString() == QStringLiteral("failed")) {
        message.insert(QStringLiteral("failureReason"), failure);
    }
    // Only messages that had one-turn files carry the key.
    const QString sources = row.value(QStringLiteral("turn_sources")).toString();
    if (!sources.isEmpty()) {
        message.insert(QStringLiteral("turnSources"), JsonValues::parse(sources).toList());
    }
    return message;
}

QVariantMap mapAttachment(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
        {QStringLiteral("libraryId"), row.value(QStringLiteral("library_id"))},
        {QStringLiteral("libraryName"), row.value(QStringLiteral("library_name"))},
        {QStringLiteral("fileId"), row.value(QStringLiteral("file_id"))},
        {QStringLiteral("fileName"), row.value(QStringLiteral("file_name"))},
        {QStringLiteral("relativePath"), row.value(QStringLiteral("relative_path"))},
        {QStringLiteral("extension"), row.value(QStringLiteral("extension"))},
        {QStringLiteral("sizeBytes"), row.value(QStringLiteral("size_bytes"))},
        {QStringLiteral("fileStatus"), row.value(QStringLiteral("file_status"))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
    };
}

QVariantList mapChats(CoreDatabase &database, const QList<QVariantMap> &rows)
{
    QVariantList chats;
    chats.reserve(rows.size());

    for (const QVariantMap &row : rows) {
        chats.append(mapChat(database, row));
    }

    return chats;
}

void requireActiveAgent(CoreDatabase &database, const QString &agentId)
{
    const auto agent = AgentRepository::agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("Agent not found."));
    }

    if (!isNullish(agent->value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("This Agent is archived. Restore it before assigning or using it."));
    }
}

void insertChatAgent(CoreDatabase &database, const QString &chatId, const QString &agentId)
{
    database
        .prepare(QStringLiteral(
            "INSERT OR IGNORE INTO chat_agents (chat_id, agent_id, position) VALUES (?, ?, "
            "COALESCE((SELECT MAX(position) + 1 FROM chat_agents WHERE chat_id = ?), 0))"
        ))
        .bind(1, chatId)
        .bind(2, agentId)
        .bind(3, chatId)
        .run();
}

void setSelectedChatId(CoreDatabase &database, const QVariant &chatId)
{
    database
        .prepare(QStringLiteral("UPDATE app_settings SET selected_chat_id = ?, updated_at = %1 WHERE id = 1").arg(nowSql))
        .bind(1, chatId)
        .run();
}

QVariant fallbackChatId(CoreDatabase &database, const QVariant &libraryId, const QString &excludedChatId)
{
    const auto row = database
        .prepare(QStringLiteral(
            "SELECT id FROM chats WHERE library_id IS ? AND type = 'standard' AND archived_at IS NULL "
            "AND id != ? ORDER BY updated_at DESC, created_at DESC LIMIT 1"
        ))
        .bind(1, isNullish(libraryId) ? QVariant() : libraryId)
        .bind(2, excludedChatId)
        .one();

    return row ? row->value(QStringLiteral("id")) : QVariant::fromValue(nullptr);
}

// After archiving or deleting, move the selection off the Chat if needed.
QVariant reselectAfterRemoving(CoreDatabase &database, const QVariantMap &chat)
{
    const QString chatId = chat.value(QStringLiteral("id")).toString();
    QVariant selected = ChatRepository::selectedChatId(database);

    if (selected.toString() == chatId) {
        selected = fallbackChatId(database, chat.value(QStringLiteral("libraryId")), chatId);
        setSelectedChatId(database, isNullish(selected) ? QVariant() : selected);
    }

    return selected;
}

QVariantMap requireChat(CoreDatabase &database, const QString &chatId)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));
    const auto chat = ChatRepository::chatById(database, chatId);

    if (!chat) {
        throw CoreError(QStringLiteral("Chat not found."));
    }

    return *chat;
}

QVariantMap reloadChat(CoreDatabase &database, const QString &chatId, const QString &failure)
{
    const auto chat = ChatRepository::chatById(database, chatId);

    if (!chat) {
        throw CoreError(failure);
    }

    return *chat;
}

// z.string().trim().min(1).max(120).optional()
std::optional<QString> optionalTitle(const QVariantMap &input, const QString &invalidMessage)
{
    if (!input.contains(QStringLiteral("title")) || !input.value(QStringLiteral("title")).isValid()) {
        return std::nullopt;
    }

    const QVariant value = input.value(QStringLiteral("title"));

    if (value.typeId() != QMetaType::QString) {
        throw CoreError(invalidMessage);
    }

    const QString title = JsCompat::trimmed(value.toString());

    if (title.isEmpty() || title.size() > 120) {
        throw CoreError(invalidMessage);
    }

    return title;
}

std::optional<QString> optionalUuid(const QVariantMap &input, const QString &key, const QString &invalidMessage)
{
    if (!input.contains(key) || !input.value(key).isValid()) {
        return std::nullopt;
    }

    const QVariant value = input.value(key);

    if (value.typeId() != QMetaType::QString || !isUuid(value.toString())) {
        throw CoreError(invalidMessage);
    }

    return value.toString();
}

void touchChat(CoreDatabase &database, const QString &chatId)
{
    database.prepare(QStringLiteral("UPDATE chats SET updated_at = %1 WHERE id = ?").arg(nowSql)).bind(1, chatId).run();
}
}

namespace ChatRepository
{
QVariantList activeChats(CoreDatabase &database)
{
    return mapChats(
        database,
        database
            .prepare(chatSelect
                + QStringLiteral("WHERE chats.type = 'standard' AND chats.archived_at IS NULL "
                                 "ORDER BY chats.updated_at DESC, chats.created_at DESC"))
            .all()
    );
}

QVariantList archivedChats(CoreDatabase &database)
{
    return mapChats(
        database,
        database
            .prepare(chatSelect
                + QStringLiteral("WHERE chats.type = 'standard' AND chats.archived_at IS NOT NULL "
                                 "ORDER BY chats.archived_at DESC"))
            .all()
    );
}

QVariantList searchMessages(CoreDatabase &database, const QString &query, int limit)
{
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}_]+"));
    QStringList terms;
    for (auto it = word.globalMatch(query); it.hasNext() && terms.size() < 12;) {
        const QString token = it.next().captured(0);
        terms.append(QLatin1Char('"') + token + QStringLiteral("\"*"));
    }
    if (terms.isEmpty()) {
        return {};
    }
    const int bounded = std::clamp(limit, 1, 100);
    // Every word must appear; the newest matching message of each
    // conversation stands for it.
    const QList<QVariantMap> rows = database
        .prepare(QStringLiteral(
            "SELECT message_search.message_id AS messageId, message_search.chat_id AS chatId, message_search.role AS role, "
            "message_search.created_at AS createdAt, snippet(message_search, 3, '[', ']', ' … ', 12) AS excerpt "
            "FROM message_search INNER JOIN chats ON chats.id = message_search.chat_id "
            "WHERE message_search MATCH ? AND chats.type = 'standard' AND chats.archived_at IS NULL "
            "ORDER BY message_search.created_at DESC, message_search.rowid DESC LIMIT ?"))
        .bind(1, terms.join(QLatin1Char(' ')))
        .bind(2, bounded * 8)
        .all();
    QVariantList results;
    QSet<QString> seen;
    for (const QVariantMap &row : rows) {
        const QString chatId = row.value(QStringLiteral("chatId")).toString();
        if (seen.contains(chatId)) {
            continue;
        }
        seen.insert(chatId);
        results.append(QVariantMap{
            {QStringLiteral("chatId"), chatId},
            {QStringLiteral("messageId"), row.value(QStringLiteral("messageId"))},
            {QStringLiteral("role"), row.value(QStringLiteral("role"))},
            {QStringLiteral("createdAt"), row.value(QStringLiteral("createdAt"))},
            {QStringLiteral("excerpt"), row.value(QStringLiteral("excerpt")).toString().simplified()},
        });
        if (results.size() >= bounded) {
            break;
        }
    }
    return results;
}

std::optional<QVariantMap> chatById(CoreDatabase &database, const QString &chatId)
{
    const auto row = database
        .prepare(chatSelect + QStringLiteral("WHERE chats.id = ? AND chats.type = 'standard'"))
        .bind(1, chatId)
        .one();

    if (!row) {
        return std::nullopt;
    }

    return mapChat(database, *row);
}

QVariantMap requireActiveChat(CoreDatabase &database, const QString &chatId)
{
    const QVariantMap chat = requireChat(database, chatId);

    if (!isNullish(chat.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("This chat is archived. Restore it before continuing the conversation."));
    }

    return chat;
}

QVariantMap createChat(CoreDatabase &database, const QVariantMap &input)
{
    const QString invalid = QStringLiteral("Invalid Chat data.");
    const QVariant libraryValue = input.value(QStringLiteral("libraryId"));
    // No library (absent or null): a conversation that isn't about any
    // folder, the way a new person starts before adding one. It has no
    // retrieval and no file tools until a folder is attached.
    const bool folderless = isNullish(libraryValue);
    const QString libraryId = folderless ? QString() : libraryValue.toString();

    if (!folderless && (libraryValue.typeId() != QMetaType::QString || !isUuid(libraryId))) {
        throw CoreError(invalid);
    }

    const QString title = optionalTitle(input, invalid).value_or(QStringLiteral("New Chat"));
    const QString agentId = optionalUuid(input, QStringLiteral("agentId"), invalid).value_or(defaultAgentId());

    if (!folderless) {
        const auto library = LibraryRepository::libraryById(database, libraryId);

        if (!library) {
            throw CoreError(QStringLiteral("Library not found."));
        }

        if (!isNullish(library->value(QStringLiteral("archivedAt")))) {
            throw CoreError(QStringLiteral("Chats cannot be created in an archived Library."));
        }
    }

    requireActiveAgent(database, agentId);

    // New conversations belong to the Hat the person is wearing (or the one
    // they chose); existing ones keep theirs.
    const QString requestedHat = input.value(QStringLiteral("hatId")).toString();
    const QString hatId = requestedHat.isEmpty() ? UserHats::activeHatId(database)
                                                 : UserHats::requireHat(database, requestedHat).value(QStringLiteral("id")).toString();
    const QString chatId = newId();
    database
        .prepare(QStringLiteral("INSERT INTO chats (id, library_id, title, type, agent_id, hat_id) VALUES (?, ?, ?, 'standard', ?, ?)"))
        .bind(1, chatId)
        .bind(2, folderless ? QVariant() : QVariant(libraryId))
        .bind(3, title)
        .bind(4, agentId)
        .bind(5, hatId)
        .run();

    insertChatAgent(database, chatId, agentId);
    setSelectedChatId(database, chatId);
    return reloadChat(database, chatId, QStringLiteral("The newly created Chat could not be loaded."));
}

QVariantMap updateChat(CoreDatabase &database, const QString &chatId, const QVariantMap &input)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));
    const QString invalid = QStringLiteral("Invalid Chat data.");

    if (input.isEmpty()) {
        throw CoreError(invalid);
    }

    for (const auto &key : {QStringLiteral("projectId"), QStringLiteral("contextLibraryId")}) {
        if (input.contains(key) && (input.size() != 1 || input.value(key).typeId() != QMetaType::QString)) {
            throw CoreError(invalid);
        }
    }
    if (input.contains(QStringLiteral("projectId"))) {
        const QString projectId = input.value(QStringLiteral("projectId")).toString();
        requireActiveChat(database, chatId);
        return Transactions::join(database, [&]() {
            if (!projectId.isEmpty() && !database.prepare(QStringLiteral(
                    "SELECT 1 FROM collections WHERE id = ? AND archived_at IS NULL")).bind(1, projectId).scalar().toBool()) {
                throw CoreError(QStringLiteral("Project unavailable. Refresh and try again."));
            }
            database.prepare(QStringLiteral(
                "DELETE FROM collection_items WHERE item_type = 'chat' AND item_id = ? "
                "AND collection_id IN (SELECT id FROM collections WHERE archived_at IS NULL)")).bind(1, chatId).run();
            if (!projectId.isEmpty()) {
                database.prepare(QStringLiteral(
                    "INSERT INTO collection_items (id, collection_id, item_type, item_id, position) "
                    "SELECT ?, ?, 'chat', ?, COALESCE(MAX(position), -1) + 1 FROM collection_items WHERE collection_id = ?"))
                    .bind(1, newId()).bind(2, projectId).bind(3, chatId).bind(4, projectId).run();
            }
            return requireActiveChat(database, chatId);
        });
    }
    if (input.contains(QStringLiteral("contextLibraryId"))) {
        requireActiveChat(database, chatId);
        const QString id = input.value(QStringLiteral("contextLibraryId")).toString();
        if (!id.isEmpty()) {
            const auto library = LibraryRepository::libraryById(database, id);
            if (!library || !isNullish(library->value(QStringLiteral("archivedAt")))) {
                throw CoreError(QStringLiteral("Library unavailable. Select an active Library."));
            }
        }
        database.prepare(QStringLiteral("UPDATE chats SET library_id = ? WHERE id = ?"))
            .bind(1, id.isEmpty() ? QVariant() : QVariant(id)).bind(2, chatId).run();
        return requireActiveChat(database, chatId);
    }
    const auto title = optionalTitle(input, invalid);
    const auto requestedAgentId = optionalUuid(input, QStringLiteral("agentId"), invalid);
    const QVariantMap chat = requireChat(database, chatId);
    const QString agentId = requestedAgentId.value_or(chat.value(QStringLiteral("agentId")).toString());

    requireActiveAgent(database, agentId);
    insertChatAgent(database, chatId, agentId);
    database
        .prepare(QStringLiteral("UPDATE chats SET title = ?, agent_id = ?, updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, title.value_or(chat.value(QStringLiteral("title")).toString()))
        .bind(2, agentId)
        .bind(3, chatId)
        .run();

    return reloadChat(database, chatId, QStringLiteral("The updated Chat could not be loaded."));
}

QVariantMap attachAgent(CoreDatabase &database, const QString &chatId, const QString &agentId)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));
    requireUuid(agentId, QStringLiteral("Invalid Chat Agent."));
    requireActiveChat(database, chatId);
    requireActiveAgent(database, agentId);
    insertChatAgent(database, chatId, agentId);
    return reloadChat(database, chatId, QStringLiteral("The updated Chat Agent roster could not be loaded."));
}

QVariantMap detachAgent(CoreDatabase &database, const QString &chatId, const QString &agentId)
{
    if (!isUuid(chatId) || !isUuid(agentId)) {
        throw CoreError(QStringLiteral("Invalid Chat Agent ID."));
    }

    const QVariantMap chat = requireActiveChat(database, chatId);

    if (chat.value(QStringLiteral("agentId")).toString() == agentId) {
        throw CoreError(QStringLiteral("Select another active Agent before detaching this one."));
    }

    database
        .prepare(QStringLiteral("DELETE FROM chat_agents WHERE chat_id = ? AND agent_id = ?"))
        .bind(1, chatId)
        .bind(2, agentId)
        .run();

    if (database.changes() == 0) {
        throw CoreError(QStringLiteral("This Agent is not attached to the Chat."));
    }

    return reloadChat(database, chatId, QStringLiteral("The updated Chat Agent roster could not be loaded."));
}

QVariantMap archiveChat(CoreDatabase &database, const QString &chatId)
{
    const QVariantMap chat = requireChat(database, chatId);

    if (!isNullish(chat.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Chat is already archived."));
    }

    database
        .prepare(QStringLiteral("UPDATE chats SET archived_at = %1, updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, chatId)
        .run();

    const QVariant selected = reselectAfterRemoving(database, chat);

    return {
        {QStringLiteral("chat"), reloadChat(database, chatId, QStringLiteral("The archived chat could not be loaded."))},
        {QStringLiteral("selectedChatId"), nullable(selected)},
    };
}

QVariantMap restoreChat(CoreDatabase &database, const QString &chatId)
{
    const QVariantMap chat = requireChat(database, chatId);

    if (isNullish(chat.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Chat is already active."));
    }

    database
        .prepare(QStringLiteral("UPDATE chats SET archived_at = NULL, updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, chatId)
        .run();

    return reloadChat(database, chatId, QStringLiteral("The restored chat could not be loaded."));
}

QVariant deleteChat(CoreDatabase &database, const QString &chatId)
{
    const QVariantMap chat = requireChat(database, chatId);
    database.prepare(QStringLiteral("DELETE FROM chats WHERE id = ?")).bind(1, chatId).run();
    return nullable(reselectAfterRemoving(database, chat));
}

QVariant selectChat(CoreDatabase &database, const QString &chatId)
{
    if (!chatId.isEmpty()) {
        requireUuid(chatId, QStringLiteral("Invalid selected Chat."));
        requireActiveChat(database, chatId);
    }

    setSelectedChatId(database, chatId.isEmpty() ? QVariant() : QVariant(chatId));
    return selectedChatId(database);
}

QVariant selectedChatId(CoreDatabase &database)
{
    const auto row = database.prepare(QStringLiteral("SELECT selected_chat_id FROM app_settings WHERE id = 1")).one();

    if (!row) {
        throw CoreError(QStringLiteral("Archivist app settings could not be loaded."));
    }

    return nullable(row->value(QStringLiteral("selected_chat_id")));
}

QVariantList messages(CoreDatabase &database, const QString &chatId)
{
    requireActiveChat(database, chatId);
    QVariantList result;
    const auto rows = database
        .prepare(QStringLiteral("SELECT %1 FROM messages WHERE chat_id = ? ORDER BY created_at ASC, rowid ASC").arg(messageColumns))
        .bind(1, chatId)
        .all();

    for (const QVariantMap &row : rows) {
        result.append(mapMessage(row));
    }

    return result;
}

QVariantMap messagePage(CoreDatabase &database, const QString &chatId, int limit, const QString &beforeMessageId)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));

    if (limit < 1 || limit > 250 || (!beforeMessageId.isEmpty() && !isUuid(beforeMessageId))) {
        throw CoreError(QStringLiteral("Invalid message page query."));
    }

    requireActiveChat(database, chatId);
    QVariant beforeRowId;

    if (!beforeMessageId.isEmpty()) {
        const auto cursor = database
            .prepare(QStringLiteral("SELECT rowid FROM messages WHERE id = ? AND chat_id = ?"))
            .bind(1, beforeMessageId)
            .bind(2, chatId)
            .one();

        if (!cursor) {
            throw CoreError(QStringLiteral("Message cursor not found for this Chat."));
        }

        beforeRowId = cursor->value(QStringLiteral("rowid"));
    }

    const auto rows = database
        .prepare(QStringLiteral(
                     "SELECT %1 FROM messages WHERE chat_id = ? AND (? IS NULL OR rowid < ?) ORDER BY rowid DESC LIMIT ?"
        )
                     .arg(messageColumns))
        .bind(1, chatId)
        .bind(2, beforeRowId)
        .bind(3, beforeRowId)
        .bind(4, limit + 1)
        .all();

    const bool hasMore = rows.size() > limit;
    QVariantList page;

    for (qsizetype index = std::min<qsizetype>(rows.size(), limit) - 1; index >= 0; --index) {
        page.append(mapMessage(rows.at(index)));
    }

    return {
        {QStringLiteral("messages"), page},
        {
            QStringLiteral("pagination"),
            QVariantMap{
                {QStringLiteral("hasMore"), hasMore},
                {
                    QStringLiteral("nextBeforeMessageId"),
                    hasMore && !page.isEmpty() ? page.first().toMap().value(QStringLiteral("id")) : QVariant::fromValue(nullptr),
                },
            },
        },
    };
}

QVariantMap createMessage(CoreDatabase &database, const QString &chatId, const QVariantMap &input)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));
    static const QStringList roles{QStringLiteral("user"), QStringLiteral("assistant"), QStringLiteral("system")};
    static const QStringList statuses{
        QStringLiteral("streaming"), QStringLiteral("complete"), QStringLiteral("cancelled"), QStringLiteral("failed"),
    };
    const QString role = input.value(QStringLiteral("role")).toString();
    const QString content = JsCompat::trimmed(input.value(QStringLiteral("content")).toString());
    const QVariant statusValue = input.value(QStringLiteral("status"));
    const QString status = statusValue.isValid() ? statusValue.toString() : QStringLiteral("complete");

    if (!roles.contains(role) || input.value(QStringLiteral("content")).typeId() != QMetaType::QString
        || content.isEmpty() || content.size() > 100000 || !statuses.contains(status)) {
        throw CoreError(QStringLiteral("Invalid message data."));
    }

    requireActiveChat(database, chatId);
    const QString messageId = newId();
    database
        .prepare(QStringLiteral("INSERT INTO messages (id, chat_id, role, content, status, agent_id, hat_id) VALUES (?, ?, ?, ?, ?, "
                                    "(SELECT COALESCE(agent_id, '%1') FROM chats WHERE id = ?2), "
                                    // The Hat the conversation wears as it is written; fixed from then on.
                                    "(SELECT NULLIF(hat_id, 'none') FROM chats WHERE id = ?2))").arg(AgentDefaults::defaultAgentId))
        .bind(1, messageId)
        .bind(2, chatId)
        .bind(3, role)
        .bind(4, content)
        .bind(5, status)
        .run();
    touchChat(database, chatId);

    const auto message = messageById(database, messageId);

    if (!message) {
        throw CoreError(QStringLiteral("The newly created message could not be loaded."));
    }

    return *message;
}

std::optional<QVariantMap> messageById(CoreDatabase &database, const QString &messageId)
{
    const auto row = database
        .prepare(QStringLiteral("SELECT %1 FROM messages WHERE id = ?").arg(messageColumns))
        .bind(1, messageId)
        .one();

    return row ? std::optional<QVariantMap>(mapMessage(*row)) : std::nullopt;
}

QVariantMap setTurnSources(CoreDatabase &database, const QString &messageId, const QVariantList &sources)
{
    database.prepare(QStringLiteral("UPDATE messages SET turn_sources = ? WHERE id = ? AND role = 'user'"))
        .bind(1, sources.isEmpty() ? QVariant() : QVariant(JsonValues::toJsonString(sources)))
        .bind(2, messageId)
        .run();
    const auto message = messageById(database, messageId);
    if (!message) {
        throw CoreError(QStringLiteral("The message could not be loaded."));
    }
    return *message;
}

QString titleFromMessage(const QString &content)
{
    QString line;
    for (const QString &candidate : content.split(QLatin1Char('\n'))) {
        line = candidate.trimmed();
        // Skip markup-only lines (fences, rules, bare headings marks).
        line.remove(QRegularExpression(QStringLiteral("^[#>*`\\-\\s]+")));
        if (!line.isEmpty()) {
            break;
        }
    }
    line = line.simplified();
    constexpr int maximumCharacters = 48;
    // A first sentence that fits is the best name.
    const QRegularExpressionMatch sentence = QRegularExpression(QStringLiteral("^(.{12,}?[.?!])\\s")).match(line);
    if (sentence.hasMatch() && sentence.captured(1).size() <= maximumCharacters) {
        QString first = sentence.captured(1);
        if (first.endsWith(QLatin1Char('.'))) {
            first.chop(1);
        }
        return first;
    }
    if (line.size() <= maximumCharacters) {
        return line;
    }
    QString cut = line.left(maximumCharacters);
    const qsizetype space = cut.lastIndexOf(QLatin1Char(' '));
    if (space > maximumCharacters / 2) {
        cut = cut.left(space);
    }
    while (!cut.isEmpty() && QStringLiteral(",.;:-").contains(cut.back())) {
        cut.chop(1);
    }
    return cut + QStringLiteral("…");
}

QString nameFromFirstMessage(CoreDatabase &database, const QString &chatId, const QString &content)
{
    const QString title = titleFromMessage(content);
    if (title.isEmpty()) {
        return {};
    }
    // Only an unnamed chat with exactly this one user message.
    database
        .prepare(QStringLiteral("UPDATE chats SET title = ? WHERE id = ? AND title = 'New Chat' "
                                "AND (SELECT COUNT(*) FROM messages WHERE chat_id = ?2 AND role = 'user') <= 1"))
        .bind(1, title)
        .bind(2, chatId)
        .run();
    return database.changes() > 0 ? title : QString();
}

QVariantMap insertMessage(CoreDatabase &database, const QString &chatId, const QString &role, const QString &content, const QString &status)
{
    requireActiveChat(database, chatId);
    const QString messageId = newId();

    Transactions::join(database, [&]() {
        database
            .prepare(QStringLiteral("INSERT INTO messages (id, chat_id, role, content, status, agent_id, hat_id) VALUES (?, ?, ?, ?, ?, "
                                    "(SELECT COALESCE(agent_id, '%1') FROM chats WHERE id = ?2), "
                                    // The Hat the conversation wears as it is written; fixed from then on.
                                    "(SELECT NULLIF(hat_id, 'none') FROM chats WHERE id = ?2))").arg(AgentDefaults::defaultAgentId))
            .bind(1, messageId)
            .bind(2, chatId)
            .bind(3, role)
            .bind(4, JsCompat::trimmed(content))
            .bind(5, status)
            .run();
        touchChat(database, chatId);
        return QVariant();
    });

    const auto message = messageById(database, messageId);

    if (!message) {
        throw CoreError(QStringLiteral("The newly created message could not be loaded."));
    }

    return *message;
}

QVariantMap updateMessage(CoreDatabase &database, const QString &messageId, const QVariant &content, const QVariant &status)
{
    const auto current = messageById(database, messageId);

    if (!current) {
        throw CoreError(QStringLiteral("Message not found."));
    }

    database
        .prepare(QStringLiteral(
            "UPDATE messages SET content = ?, status = ?, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?"
        ))
        .bind(1, content.isValid() ? content : current->value(QStringLiteral("content")))
        .bind(2, status.isValid() ? status : current->value(QStringLiteral("status")))
        .bind(3, messageId)
        .run();

    const auto updated = messageById(database, messageId);

    if (!updated) {
        throw CoreError(QStringLiteral("The updated message could not be loaded."));
    }

    return *updated;
}

QString createContextRun(CoreDatabase &database, const QVariantMap &input)
{
    const QString id = newId();
    const QVariantMap snapshot{
        {QStringLiteral("compiler"), input.value(QStringLiteral("compiler"))},
        {QStringLiteral("manifest"), input.value(QStringLiteral("manifest"))},
        {QStringLiteral("warnings"), input.value(QStringLiteral("warnings"))},
        {QStringLiteral("sources"), input.value(QStringLiteral("sources"))},
    };

    database
        .prepare(QStringLiteral(
            "INSERT INTO context_runs (id, chat_id, user_message_id, assistant_message_id, provider, model, agent_id, snapshot_json) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?)"
        ))
        .bind(1, id)
        .bind(2, input.value(QStringLiteral("chatId")))
        .bind(3, input.value(QStringLiteral("userMessageId")))
        .bind(4, input.value(QStringLiteral("assistantMessageId")))
        .bind(5, input.value(QStringLiteral("provider")))
        .bind(6, input.value(QStringLiteral("model")))
        .bind(7, input.value(QStringLiteral("agentId")))
        .bind(8, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(snapshot)).toJson(QJsonDocument::Compact)))
        .run();

    return id;
}

QVariantList attachments(CoreDatabase &database, const QString &chatId)
{
    requireActiveChat(database, chatId);
    QVariantList result;
    const auto rows = database
        .prepare(attachmentSelect
            + QStringLiteral("WHERE chat_file_attachments.chat_id = ? "
                             "ORDER BY chat_file_attachments.created_at ASC, chat_file_attachments.rowid ASC"))
        .bind(1, chatId)
        .all();

    for (const QVariantMap &row : rows) {
        result.append(mapAttachment(row));
    }

    return result;
}

QVariantMap createAttachment(CoreDatabase &database, const QString &chatId, const QString &libraryId, const QString &fileId)
{
    requireUuid(chatId, QStringLiteral("Invalid Chat ID."));

    if (!isUuid(libraryId) || !isUuid(fileId)) {
        throw CoreError(QStringLiteral("Invalid Chat attachment."));
    }

    requireActiveChat(database, chatId);
    const auto library = LibraryRepository::libraryById(database, libraryId);

    if (!library) {
        throw CoreError(QStringLiteral("Library not found."));
    }

    if (!isNullish(library->value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Files from archived Libraries cannot be attached."));
    }

    const auto file = LibraryFileRepository::fileById(database, libraryId, fileId);

    if (!file) {
        throw CoreError(QStringLiteral("Library file not found."));
    }

    const QString status = file->value(QStringLiteral("status")).toString();

    if (status != QStringLiteral("available")) {
        throw CoreError(QStringLiteral("This file is marked %1. Rescan the Library before attaching it.").arg(status));
    }

    auto loadAttachment = [&](const QString &attachmentId) {
        const auto row = database
            .prepare(attachmentSelect + QStringLiteral("WHERE chat_file_attachments.id = ? AND chat_file_attachments.chat_id = ?"))
            .bind(1, attachmentId)
            .bind(2, chatId)
            .one();

        if (!row) {
            throw CoreError(QStringLiteral("The Chat attachment could not be loaded."));
        }

        return mapAttachment(*row);
    };

    const auto existing = database
        .prepare(QStringLiteral("SELECT id FROM chat_file_attachments WHERE chat_id = ? AND library_file_id = ?"))
        .bind(1, chatId)
        .bind(2, fileId)
        .one();

    if (existing) {
        return loadAttachment(existing->value(QStringLiteral("id")).toString());
    }

    const qint64 count = database
        .prepare(QStringLiteral("SELECT COUNT(*) FROM chat_file_attachments WHERE chat_id = ?"))
        .bind(1, chatId)
        .scalar()
        .toLongLong();

    if (count >= maximumFileAttachments) {
        throw CoreError(QStringLiteral("A Chat can have at most %1 attached files.").arg(maximumFileAttachments));
    }

    const QString attachmentId = newId();
    database
        .prepare(QStringLiteral("INSERT INTO chat_file_attachments (id, chat_id, library_file_id) VALUES (?, ?, ?)"))
        .bind(1, attachmentId)
        .bind(2, chatId)
        .bind(3, fileId)
        .run();

    return loadAttachment(attachmentId);
}

void deleteAttachment(CoreDatabase &database, const QString &chatId, const QString &attachmentId)
{
    if (!isUuid(chatId) || !isUuid(attachmentId)) {
        throw CoreError(QStringLiteral("Invalid Chat attachment ID."));
    }

    requireActiveChat(database, chatId);
    database
        .prepare(QStringLiteral("DELETE FROM chat_file_attachments WHERE id = ? AND chat_id = ?"))
        .bind(1, attachmentId)
        .bind(2, chatId)
        .run();

    if (database.changes() != 1) {
        throw CoreError(QStringLiteral("Chat attachment not found."));
    }
}

QVariantMap contextRun(CoreDatabase &database, const QString &chatId, const QString &assistantMessageId)
{
    if (!isUuid(chatId) || !isUuid(assistantMessageId)) {
        throw CoreError(QStringLiteral("Invalid Chat message ID."));
    }

    requireActiveChat(database, chatId);
    const auto row = database
        .prepare(QStringLiteral(
            "SELECT id, chat_id, user_message_id, assistant_message_id, provider, model, agent_id, snapshot_json, created_at "
            "FROM context_runs WHERE chat_id = ? AND assistant_message_id = ? LIMIT 1"
        ))
        .bind(1, chatId)
        .bind(2, assistantMessageId)
        .one();

    if (!row) {
        throw CoreError(QStringLiteral("No stored context is available for this response."));
    }

    const QString id = row->value(QStringLiteral("id")).toString();
    const QJsonDocument snapshot = QJsonDocument::fromJson(row->value(QStringLiteral("snapshot_json")).toString().toUtf8());
    const QJsonObject object = snapshot.object();

    if (!snapshot.isObject() || !object.value(QStringLiteral("compiler")).isObject()
        || !object.value(QStringLiteral("manifest")).isObject() || !object.value(QStringLiteral("warnings")).isArray()
        || !object.value(QStringLiteral("sources")).isArray()) {
        throw CoreError(QStringLiteral("Context run %1 contains an invalid snapshot.").arg(id));
    }

    QVariantMap result = object.toVariantMap();
    result.insert(QStringLiteral("id"), id);
    result.insert(QStringLiteral("chatId"), row->value(QStringLiteral("chat_id")));
    result.insert(QStringLiteral("userMessageId"), row->value(QStringLiteral("user_message_id")));
    result.insert(QStringLiteral("assistantMessageId"), row->value(QStringLiteral("assistant_message_id")));
    result.insert(QStringLiteral("provider"), row->value(QStringLiteral("provider")));
    result.insert(QStringLiteral("model"), row->value(QStringLiteral("model")));
    result.insert(QStringLiteral("agentId"), row->value(QStringLiteral("agent_id")));
    result.insert(QStringLiteral("createdAt"), row->value(QStringLiteral("created_at")));
    return result;
}
}
