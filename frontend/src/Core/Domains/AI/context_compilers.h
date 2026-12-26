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
    // Who reads, and where the result goes: the executing Agent, the run's
    // Hat, the Library it may read now (empty when none), the chat, and
    // whether the reply is generated off this computer. Recall beyond the
    // chat follows searchChatMessages for this reader; a compiler can change
    // how context is assembled, never who may read what or where it goes.
    const Memory::Reader &reader
);

// The distinctive terms auto-balanced v2 searches for: quoted phrases first,
// then words of at least `minimumLength` characters that are not stop words.
// At most 24.
[[nodiscard]] QStringList distinctiveSearchTerms(const QString &content, int minimumLength);

// ChatMessageFtsTool.search: {tool, query, candidates, searchedAt, durationMs, warnings}.
// Candidates: {id, source, content, estimatedTokens, score, reason, metadata}.
// Recall from conversations: {tool, query, candidates, searchedAt,
// durationMs, warnings, dropped}. Candidates: {id, source, content,
// estimatedTokens, score, reason, metadata}. Every caller names its reader,
// so there is no call that forgets where the result goes.
// `reader.chatId` is the current chat (all of it is searched). With
// acrossChats, other conversations add what Memory::recallableMessageSql
// lets this reader see (needs the reader's Agent and Hat); `history` keeps
// statements whose memories were all replaced (the request asks about the
// past). A credential never comes from another conversation, and with
// `reader.external` nothing Memory::Admission::mayLeaveDevice refuses comes
// at all. Both are dropped before the limit (at most recallScanLimit rows
// are read to fill it).
inline constexpr int recallScanLimit = 200;
[[nodiscard]] QVariantMap searchChatMessages(CoreDatabase &database, const QString &query, int limit, const Memory::Reader &reader, bool acrossChats, bool history = false);
}
