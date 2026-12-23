#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

// Durable Studio state (migration 28): drafts, their saved versions, test
// runs, private agent conversations and workspace templates.
//
// A draft is the one working copy every Studio surface edits. Writes carry
// the revision the writer read; a write against an older revision throws
// STALE_DRAFT and changes nothing, so two surfaces (or a conversation and a
// person) can't silently overwrite each other. A version is an explicit,
// immutable save. A run copies the document it runs, so a draft edited while
// a run is in flight never changes that run.
//
// Every function throws CoreError with a `code` on refusal.
namespace StudioRepository
{
// {id, title, kind, document, revision, savedVersion, savedHash,
//  definitionHash, dirty, history {undo, redo}, createdAt, updatedAt}
QVariantMap createDraft(CoreDatabase &database, const QVariantMap &document, const QString &kind = QStringLiteral("swarm"));
[[nodiscard]] std::optional<QVariantMap> draft(CoreDatabase &database, const QString &draftId);
// Summaries, newest first, without documents or history.
[[nodiscard]] QVariantList drafts(CoreDatabase &database);
// Replaces the document (and the undo history) if `expectedRevision` is
// still current. Throws STALE_DRAFT otherwise.
QVariantMap writeDraft(CoreDatabase &database, const QString &draftId, int expectedRevision, const QVariantMap &document, const QVariantMap &history);
void markOpened(CoreDatabase &database, const QString &draftId);
void archiveDraft(CoreDatabase &database, const QString &draftId);

// Saves the current document as the next version. Saving an unchanged
// definition returns the version that already holds it ({created: false}).
// -> {version, label, definitionHash, executable, created, createdAt}
QVariantMap saveVersion(CoreDatabase &database, const QString &draftId, int expectedRevision, const QString &label = {});
[[nodiscard]] QVariantList versions(CoreDatabase &database, const QString &draftId);
// With its document.
[[nodiscard]] std::optional<QVariantMap> version(CoreDatabase &database, const QString &draftId, int version);

// input: {draftId, kind, groupId?, label?, memberId?, objective, document,
//         models?, authorization?}. The draft's revision and saved version
// are recorded with it.
QVariantMap createRun(CoreDatabase &database, const QVariantMap &input);
[[nodiscard]] std::optional<QVariantMap> run(CoreDatabase &database, const QString &runId, bool withDocument = false);
[[nodiscard]] QVariantList runs(CoreDatabase &database, const QString &draftId, const QString &kind = {}, int limit = 60);
void markRunStarted(CoreDatabase &database, const QString &runId);
// status: completed, failed, cancelled or refused. A finished run is never
// finished twice.
void finishRun(CoreDatabase &database, const QString &runId, const QString &status, const QVariantMap &result, const QString &errorCode = {}, const QString &errorMessage = {});
// True when the run was still going.
bool requestCancel(CoreDatabase &database, const QString &runId);
[[nodiscard]] bool cancelRequested(CoreDatabase &database, const QString &runId);
// Runs left queued or running by a previous session can't finish: they are
// marked failed (INTERRUPTED). Returns how many.
int failInterruptedRuns(CoreDatabase &database);

// The newest private conversation with one agent of a draft, created when
// there is none. {id, draftId, memberId, title, createdAt, updatedAt}
QVariantMap conversationFor(CoreDatabase &database, const QString &draftId, const QString &memberId);
QVariantMap newConversation(CoreDatabase &database, const QString &draftId, const QString &memberId);
[[nodiscard]] QVariantList conversations(CoreDatabase &database, const QString &draftId, const QString &memberId);
[[nodiscard]] std::optional<QVariantMap> conversation(CoreDatabase &database, const QString &conversationId);
// [{id, position, role, text, status, runId, details, createdAt}]
[[nodiscard]] QVariantList messages(CoreDatabase &database, const QString &conversationId);
QVariantMap appendMessage(CoreDatabase &database, const QString &conversationId, const QString &role, const QString &text,
                          const QString &status = QStringLiteral("completed"), const QString &runId = {}, const QVariantMap &details = {});
void updateMessage(CoreDatabase &database, const QString &messageId, const QString &text, const QString &status, const QVariantMap &details);
// A member renamed in the draft keeps its conversations.
void renameConversationMember(CoreDatabase &database, const QString &draftId, const QString &from, const QString &to);

// Workspace templates a person or Archivist saved: [{id, title, origin,
// version, definition, updatedAt}]. Saving an existing id adds one to its
// version.
[[nodiscard]] QVariantList templates(CoreDatabase &database);
QVariantMap saveTemplate(CoreDatabase &database, const QString &id, const QString &title, const QString &origin, const QVariantMap &definition);
bool removeTemplate(CoreDatabase &database, const QString &id);
}
