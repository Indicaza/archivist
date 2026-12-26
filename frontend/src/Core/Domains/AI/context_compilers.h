#pragma once

#include "Core/Domains/Memory/memory_store.h"
#include "Core/Database/core_database.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Native port of backend/src/core/cognition/conscious/context: the six
// registered Context Compilers, estimateTokens and the Chat-message FTS
// retrieval tool that the auto-balanced compilers use.
namespace ContextCompilers
{
struct SourceMessage
{
    QString id;
    QString role;
    QString content;
    QString createdAt;
};

struct ProviderMessage
{
    QString role;
    QString content;
};

struct Compiled
{
    QList<ProviderMessage> providerMessages;
    // {compiler {id, version, name}, includedMessageIds, omittedMessageIds,
    //  includedMessageCount, omittedMessageCount, estimatedInputTokens,
    //  responseTokenReserve, totalBudget, compilationTimeMs}
    QVariantMap manifest;
    QStringList warnings;
};

// Math.max(1, Math.ceil(length / 4)), or 0 for empty text.
[[nodiscard]] int estimateTokens(const QString &content);

// {id, version, name}; throws when the compiler is not registered.
[[nodiscard]] QVariantMap descriptor(const QString &id, int version);

// Validates the config and fills schema defaults, like registry.parseConfig.
[[nodiscard]] QVariantMap parseConfig(const QString &id, int version, const QVariantMap &config);

// Whether an Agent's context reads persistent memories: only the
// context-assembly:v3 pipeline does, unless its config turns them off
// (memoryRetrieval "off" or memoryTokens 0). `context` is the Agent's
// {compiler {id, version}, config}. An unregistered compiler reads none.
[[nodiscard]] bool readsMemories(const QVariantMap &context);
[[nodiscard]] bool readsMemoriesWith(const QVariantMap &parsedConfig);

// Runs the compiler. `config` must already be parsed.
[[nodiscard]] Compiled compile(
    CoreDatabase &database,
    const QString &id,
    int version,
    const QString &chatId,
    const QString &currentMessageId,
    const QList<SourceMessage> &messages,
    const QVariantMap &config,
    // The Agent executing this request: recall beyond the chat reaches only
    // its messages. Empty: recall stays in the current chat.
    const QString &agentId = {},
    // The Hat the run is pinned to: recall beyond the chat reaches only
    // messages written under it. Empty: recall stays in the current chat.
    const QString &hatId = {},
    // The Library the Agent may read in this chat (empty when it may read
    // none): recall beyond the chat reaches conversations in it or in no
    // Library (Memory::recallableMessageSql).
    const QString &libraryId = {}
);

// The distinctive terms auto-balanced v2 searches for: quoted phrases first,
// then words of at least `minimumLength` characters that are not stop words.
// At most 24.
[[nodiscard]] QStringList distinctiveSearchTerms(const QString &content, int minimumLength);

// ChatMessageFtsTool.search: {tool, query, candidates, searchedAt, durationMs, warnings}.
// Candidates: {id, source, content, estimatedTokens, score, reason, metadata}.
// `chatId` is the current chat. acrossAgentChats widens the search to every
// chat of the Agent that answers in it, and never to another Agent's: recall
// respects identity boundaries whatever a compiler's config says.
// acrossAgentChats reaches messages owned by `agentId` (the executing
// Agent) in other chats; with no agentId it stays in the current chat.
// Beyond the current chat it also needs `hatId`, the Hat the run is pinned
// to, and reaches only messages written under that Hat (messages.hat_id).
// Without a Library: conversations in a Library stay out (the overload
// below with the run's Memory::Reader is what the runtime uses).
[[nodiscard]] QVariantMap searchChatMessages(CoreDatabase &database, const QString &query, const QString &chatId, int limit, bool acrossAgentChats = false, const QString &agentId = {}, const QString &hatId = {});
// `reader.chatId` is the current chat (all of it is searched). With
// acrossChats, other conversations add what Memory::recallableMessageSql
// lets this reader see; `history` keeps statements whose memories were all
// replaced (the request asks about the past).
[[nodiscard]] QVariantMap searchChatMessages(CoreDatabase &database, const QString &query, int limit, const Memory::Reader &reader, bool acrossChats, bool history = false);
}
