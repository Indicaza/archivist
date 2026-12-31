#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Organizing a conversation from inside it: an assistant proposes, a person
// applies (see docs/decisions/0005-chat-scope.md).
//
// The chats_* tools (AI/ai_tools_chats.cpp) read the overview and record a
// proposal; nothing else changes during the model's turn. Applying one
// revalidates its targets and makes the change with the same repository
// calls the sidebar uses: a project is a Collection, a move replaces the
// chat's active project memberships, a Library link is the chat's own
// Library. A target that was archived or deleted meanwhile leaves the
// action stale and changes nothing. None of these grant an Agent
// permissions; reading a linked Library still needs "Read the Library".
namespace ChatActions
{
// create_project {name, libraryId?, moveChat?}, move_chat {projectId: "" for
// none}, link_library {libraryId}, unlink_library {}, start_chat {title?,
// projectId?, libraryId?}.
[[nodiscard]] const QStringList &kinds();

// What the conversation can see to organize itself: its own project and
// Library, the projects and Libraries that exist (names and ids, never
// paths or contents) and, with a query, matching conversations by title.
[[nodiscard]] QVariantMap overview(CoreDatabase &database, const QString &chatId, const QString &query);

// Validates the targets now and records a pending action for the run's
// assistant message. Returns the action. Throws CoreError when a target
// doesn't exist or the action would change nothing.
QVariantMap propose(CoreDatabase &database, const QString &chatId, const QString &runId, const QString &action, const QVariantMap &input);

// The chat's actions, oldest first: {id, chatId, runId, messageId, action,
// input, summary, status, result, createdAt, decidedAt}.
[[nodiscard]] QVariantList forChat(CoreDatabase &database, const QString &chatId);

// Applies a pending action in one transaction. Returns {action, chatId,
// createdChatId?, projectId?}. A target that changed marks the action stale
// and returns {stale: true, error} having changed nothing else; anything not
// pending throws.
QVariantMap apply(CoreDatabase &database, const QString &actionId);
QVariantMap decline(CoreDatabase &database, const QString &actionId);
} // namespace ChatActions
