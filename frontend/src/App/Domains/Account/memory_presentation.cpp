#include "memory_presentation.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Memory/memory_store.h"

#include <QHash>

// Who a memory belongs to and where it came from, in words the list shows.
QVariantList MemoryPresentation::described(CoreDatabase &database, const QVariantList &memories)
{
    QHash<QString, QString> agentNames;
    QHash<QString, QString> chatTitles;
    QHash<QString, QString> hatNames;
    QHash<QString, QString> libraryNames;
    QVariantList result;
    for (const QVariant &value : memories) {
        QVariantMap memory = value.toMap();
        const QString agentId = memory.value(QStringLiteral("agentId")).toString();
        if (!agentId.isEmpty() && !agentNames.contains(agentId)) {
            const auto agent = AgentRepository::agentById(database, agentId);
            agentNames.insert(agentId, agent ? agent->value(QStringLiteral("name")).toString() : QString());
        }
        memory.insert(QStringLiteral("agentName"), agentNames.value(agentId));
        const QString hatId = memory.value(QStringLiteral("hatId")).toString();
        if (!hatId.isEmpty() && !hatNames.contains(hatId)) {
            const auto row = database.prepare(QStringLiteral("SELECT name FROM user_hats WHERE id = ?")).bind(1, hatId).one();
            hatNames.insert(hatId, row ? row->value(QStringLiteral("name")).toString() : QString());
        }
        memory.insert(QStringLiteral("hatName"), hatNames.value(hatId));
        const QString libraryId = memory.value(QStringLiteral("libraryId")).toString();
        if (!libraryId.isEmpty() && !libraryNames.contains(libraryId)) {
            const auto row = database.prepare(QStringLiteral("SELECT name FROM libraries WHERE id = ?")).bind(1, libraryId).one();
            libraryNames.insert(libraryId, row ? row->value(QStringLiteral("name")).toString() : QString());
        }
        memory.insert(QStringLiteral("libraryName"), libraryNames.value(libraryId));

        QString chatId;
        QString excerpt;
        int messages = 0;
        for (const QVariant &sourceValue : memory.value(QStringLiteral("sources")).toList()) {
            const QVariantMap source = sourceValue.toMap();
            if (source.value(QStringLiteral("type")).toString() != QStringLiteral("chat-message")) {
                continue;
            }
            ++messages;
            if (chatId.isEmpty()) {
                chatId = source.value(QStringLiteral("chatId")).toString();
            }
            if (excerpt.isEmpty()) {
                const auto row = database.prepare(QStringLiteral("SELECT content FROM messages WHERE id = ?"))
                                     .bind(1, source.value(QStringLiteral("messageId")))
                                     .one();
                if (row) {
                    excerpt = row->value(QStringLiteral("content")).toString().simplified().left(220);
                }
            }
        }
        if (chatId.isEmpty()) {
            chatId = memory.value(QStringLiteral("chatId")).toString();
        }
        if (!chatId.isEmpty() && !chatTitles.contains(chatId)) {
            const auto row = database.prepare(QStringLiteral("SELECT title FROM chats WHERE id = ?")).bind(1, chatId).one();
            chatTitles.insert(chatId, row ? row->value(QStringLiteral("title")).toString() : QString());
        }
        // What replaced it, in its own words.
        if (!memory.value(QStringLiteral("supersededBy")).toString().isEmpty()) {
            memory.insert(QStringLiteral("replacedByContent"), Memory::currentReplacement(database, memory.value(QStringLiteral("id")).toString()));
        }
        memory.insert(QStringLiteral("sourceSummary"), QVariantMap{
            {QStringLiteral("chatId"), chatId},
            {QStringLiteral("chatTitle"), chatTitles.value(chatId)},
            {QStringLiteral("excerpt"), excerpt},
            {QStringLiteral("messages"), messages},
        });
        result.append(memory);
    }
    return result;
}
