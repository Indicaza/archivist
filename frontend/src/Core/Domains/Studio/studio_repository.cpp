#include "studio_repository.h"

#include "studio_document.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

using namespace CoreValues;

namespace
{
const int kHistoryLimit = 80;

[[noreturn]] void refuse(const QString &code, const QString &message)
{
    throw CoreError(message, {{QStringLiteral("code"), code}});
}

template<typename Work>
auto atomically(CoreDatabase &database, Work &&work) -> decltype(work())
{
    if (database.inTransaction()) {
        return work();
    }
    return database.transaction(std::forward<Work>(work));
}

QVariant nullIfEmpty(const QString &value)
{
    return value.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(value);
}

QString titleOf(const QVariantMap &document)
{
    const QString title = document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("title")).toString().trimmed();
    return title.isEmpty() ? QStringLiteral("Untitled") : title;
}

QVariantMap trimmedHistory(const QVariantMap &history)
{
    QVariantMap out;
    for (const QString &key : {QStringLiteral("undo"), QStringLiteral("redo")}) {
        QVariantList list = history.value(key).toList();
        while (list.size() > kHistoryLimit) {
            list.removeFirst();
        }
        out.insert(key, list);
    }
    return out;
}

QVariantMap draftFromRow(const QVariantMap &row, bool full)
{
    QVariantMap out{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("title"), row.value(QStringLiteral("title"))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("revision"), row.value(QStringLiteral("revision")).toInt()},
        {QStringLiteral("savedVersion"), row.value(QStringLiteral("saved_version")).toInt()},
        {QStringLiteral("savedHash"), row.value(QStringLiteral("saved_hash")).toString()},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
    const QVariantMap document = JsonValues::parseObject(row.value(QStringLiteral("document_json")).toString());
    const QString hash = StudioDocument::definitionHash(document);
    out.insert(QStringLiteral("definitionHash"), hash);
    out.insert(QStringLiteral("dirty"), hash != row.value(QStringLiteral("saved_hash")).toString());
    out.insert(QStringLiteral("agents"), StudioDocument::memberIds(document).size());
    if (full) {
        out.insert(QStringLiteral("document"), document);
        out.insert(QStringLiteral("history"), trimmedHistory(JsonValues::parseObject(row.value(QStringLiteral("history_json")).toString())));
    }
    return out;
}

QVariantMap versionFromRow(const QVariantMap &row, bool full)
{
    QVariantMap out{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("version"), row.value(QStringLiteral("version")).toInt()},
        {QStringLiteral("label"), row.value(QStringLiteral("label"))},
        {QStringLiteral("definitionHash"), row.value(QStringLiteral("definition_hash"))},
        {QStringLiteral("executable"), row.value(QStringLiteral("executable")).toInt() == 1},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
    };
    if (full) {
        out.insert(QStringLiteral("document"), JsonValues::parseObject(row.value(QStringLiteral("document_json")).toString()));
    }
    return out;
}

QVariantMap runFromRow(const QVariantMap &row, bool withDocument)
{
    QVariantMap out{
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("draftId"), row.value(QStringLiteral("draft_id"))},
        {QStringLiteral("kind"), row.value(QStringLiteral("kind"))},
        {QStringLiteral("groupId"), row.value(QStringLiteral("group_id")).toString()},
        {QStringLiteral("label"), row.value(QStringLiteral("label"))},
        {QStringLiteral("memberId"), row.value(QStringLiteral("member_id")).toString()},
        {QStringLiteral("objective"), row.value(QStringLiteral("objective"))},
        {QStringLiteral("draftRevision"), row.value(QStringLiteral("draft_revision")).toInt()},
        {QStringLiteral("savedVersion"), row.value(QStringLiteral("saved_version")).toInt()},
        {QStringLiteral("definitionHash"), row.value(QStringLiteral("definition_hash"))},
        {QStringLiteral("models"), JsonValues::parseObject(row.value(QStringLiteral("models_json")).toString())},
        {QStringLiteral("authorization"), JsonValues::parseObject(row.value(QStringLiteral("authorization_json")).toString())},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("cancelRequested"), row.value(QStringLiteral("cancel_requested")).toInt() == 1},
        {QStringLiteral("result"), JsonValues::parseObject(row.value(QStringLiteral("result_json")).toString())},
        {QStringLiteral("errorCode"), row.value(QStringLiteral("error_code")).toString()},
        {QStringLiteral("errorMessage"), row.value(QStringLiteral("error_message")).toString()},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("startedAt"), row.value(QStringLiteral("started_at")).toString()},
        {QStringLiteral("completedAt"), row.value(QStringLiteral("completed_at")).toString()},
    };
    if (withDocument) {
        out.insert(QStringLiteral("document"), JsonValues::parseObject(row.value(QStringLiteral("document_json")).toString()));
    }
    return out;
}

QVariantMap conversationFromRow(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("draftId"), row.value(QStringLiteral("draft_id"))},
        {QStringLiteral("memberId"), row.value(QStringLiteral("member_id"))},
        {QStringLiteral("title"), row.value(QStringLiteral("title"))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
}

QVariantMap messageFromRow(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("conversationId"), row.value(QStringLiteral("conversation_id"))},
        {QStringLiteral("position"), row.value(QStringLiteral("position")).toInt()},
        {QStringLiteral("role"), row.value(QStringLiteral("role"))},
        {QStringLiteral("text"), row.value(QStringLiteral("text"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("runId"), row.value(QStringLiteral("run_id")).toString()},
        {QStringLiteral("details"), JsonValues::parseObject(row.value(QStringLiteral("details_json")).toString())},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
    };
}

QVariantMap requireDraftRow(CoreDatabase &database, const QString &draftId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_drafts WHERE id = ?")).bind(1, draftId).one();
    if (!row) {
        refuse(QStringLiteral("NOT_FOUND"), QStringLiteral("That Studio draft no longer exists."));
    }
    return *row;
}
}

namespace StudioRepository
{
QVariantMap createDraft(CoreDatabase &database, const QVariantMap &document, const QString &kind)
{
    const QString id = newId();
    database.prepare(QStringLiteral("INSERT INTO studio_drafts (id, title, kind, document_json) VALUES (?, ?, ?, ?)"))
        .bind(1, id)
        .bind(2, titleOf(document))
        .bind(3, kind == QStringLiteral("agent") ? kind : QStringLiteral("swarm"))
        .bind(4, JsonValues::toJsonString(document))
        .run();
    return draftFromRow(requireDraftRow(database, id), true);
}

std::optional<QVariantMap> draft(CoreDatabase &database, const QString &draftId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_drafts WHERE id = ?")).bind(1, draftId).one();
    return row ? std::optional<QVariantMap>(draftFromRow(*row, true)) : std::nullopt;
}

QVariantList drafts(CoreDatabase &database)
{
    QVariantList out;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM studio_drafts WHERE archived_at IS NULL ORDER BY COALESCE(opened_at, updated_at) DESC, rowid DESC")).all()) {
        out.append(draftFromRow(row, false));
    }
    return out;
}

QVariantMap writeDraft(CoreDatabase &database, const QString &draftId, int expectedRevision, const QVariantMap &document, const QVariantMap &history)
{
    return atomically(database, [&] {
        const QVariantMap row = requireDraftRow(database, draftId);
        const int revision = row.value(QStringLiteral("revision")).toInt();
        if (revision != expectedRevision) {
            refuse(QStringLiteral("STALE_DRAFT"),
                   QStringLiteral("This draft changed since it was read (it is at revision %1, the edit was made against %2). Read it again and repeat the edit.").arg(revision).arg(expectedRevision));
        }
        database.prepare(QStringLiteral(
            "UPDATE studio_drafts SET title = ?, document_json = ?, history_json = ?, revision = revision + 1, "
            "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?"))
            .bind(1, titleOf(document))
            .bind(2, JsonValues::toJsonString(document))
            .bind(3, JsonValues::toJsonString(trimmedHistory(history)))
            .bind(4, draftId)
            .run();
        return draftFromRow(requireDraftRow(database, draftId), true);
    });
}

void markOpened(CoreDatabase &database, const QString &draftId)
{
    database.prepare(QStringLiteral("UPDATE studio_drafts SET opened_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now'), archived_at = NULL WHERE id = ?")).bind(1, draftId).run();
}

void archiveDraft(CoreDatabase &database, const QString &draftId)
{
    database.prepare(QStringLiteral("UPDATE studio_drafts SET archived_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?")).bind(1, draftId).run();
}

QVariantMap saveVersion(CoreDatabase &database, const QString &draftId, int expectedRevision, const QString &label)
{
    return atomically(database, [&] {
        const QVariantMap row = requireDraftRow(database, draftId);
        if (row.value(QStringLiteral("revision")).toInt() != expectedRevision) {
            refuse(QStringLiteral("STALE_DRAFT"), QStringLiteral("This draft changed since it was read. Read it again before saving a version."));
        }
        const QVariantMap document = JsonValues::parseObject(row.value(QStringLiteral("document_json")).toString());
        const QString hash = StudioDocument::definitionHash(document);
        const int savedVersion = row.value(QStringLiteral("saved_version")).toInt();
        if (savedVersion > 0 && hash == row.value(QStringLiteral("saved_hash")).toString()) {
            QVariantMap existing = versionFromRow(*database.prepare(QStringLiteral("SELECT * FROM studio_versions WHERE draft_id = ? AND version = ?")).bind(1, draftId).bind(2, savedVersion).one(), false);
            existing.insert(QStringLiteral("created"), false);
            return existing;
        }
        const int next = database.prepare(QStringLiteral("SELECT COALESCE(MAX(version), 0) + 1 FROM studio_versions WHERE draft_id = ?")).bind(1, draftId).scalar().toInt();
        database.prepare(QStringLiteral("INSERT INTO studio_versions (id, draft_id, version, label, definition_hash, executable, document_json) VALUES (?, ?, ?, ?, ?, ?, ?)"))
            .bind(1, newId())
            .bind(2, draftId)
            .bind(3, next)
            .bind(4, label.trimmed())
            .bind(5, hash)
            .bind(6, StudioDocument::validate(document).executable ? 1 : 0)
            .bind(7, JsonValues::toJsonString(document))
            .run();
        database.prepare(QStringLiteral("UPDATE studio_drafts SET saved_version = ?, saved_hash = ? WHERE id = ?")).bind(1, next).bind(2, hash).bind(3, draftId).run();
        QVariantMap saved = versionFromRow(*database.prepare(QStringLiteral("SELECT * FROM studio_versions WHERE draft_id = ? AND version = ?")).bind(1, draftId).bind(2, next).one(), false);
        saved.insert(QStringLiteral("created"), true);
        return saved;
    });
}

QVariantList versions(CoreDatabase &database, const QString &draftId)
{
    QVariantList out;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM studio_versions WHERE draft_id = ? ORDER BY version DESC")).bind(1, draftId).all()) {
        out.append(versionFromRow(row, false));
    }
    return out;
}

std::optional<QVariantMap> version(CoreDatabase &database, const QString &draftId, int versionNumber)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_versions WHERE draft_id = ? AND version = ?")).bind(1, draftId).bind(2, versionNumber).one();
    return row ? std::optional<QVariantMap>(versionFromRow(*row, true)) : std::nullopt;
}

QVariantMap createRun(CoreDatabase &database, const QVariantMap &input)
{
    const QString draftId = input.value(QStringLiteral("draftId")).toString();
    const QString kind = input.value(QStringLiteral("kind")).toString();
    if (kind != QStringLiteral("talk") && kind != QStringLiteral("test")) {
        refuse(QStringLiteral("INVALID_RUN"), QStringLiteral("A Studio run is a talk or a test."));
    }
    const QVariantMap document = input.value(QStringLiteral("document")).toMap();
    return atomically(database, [&] {
        const QVariantMap row = requireDraftRow(database, draftId);
        const QString id = newId();
        database.prepare(QStringLiteral(
            "INSERT INTO studio_runs (id, draft_id, kind, group_id, label, member_id, objective, draft_revision, saved_version, "
            "definition_hash, document_json, models_json, authorization_json) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))
            .bind(1, id)
            .bind(2, draftId)
            .bind(3, kind)
            .bind(4, nullIfEmpty(input.value(QStringLiteral("groupId")).toString()))
            .bind(5, input.value(QStringLiteral("label")).toString())
            .bind(6, nullIfEmpty(input.value(QStringLiteral("memberId")).toString()))
            .bind(7, input.value(QStringLiteral("objective")).toString())
            .bind(8, row.value(QStringLiteral("revision")).toInt())
            .bind(9, StudioDocument::definitionHash(document) == row.value(QStringLiteral("saved_hash")).toString() ? row.value(QStringLiteral("saved_version")).toInt() : 0)
            .bind(10, StudioDocument::definitionHash(document))
            .bind(11, JsonValues::toJsonString(document))
            .bind(12, JsonValues::toJsonString(input.value(QStringLiteral("models")).toMap()))
            .bind(13, JsonValues::toJsonString(input.value(QStringLiteral("authorization")).toMap()))
            .run();
        return *run(database, id);
    });
}

std::optional<QVariantMap> run(CoreDatabase &database, const QString &runId, bool withDocument)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_runs WHERE id = ?")).bind(1, runId).one();
    return row ? std::optional<QVariantMap>(runFromRow(*row, withDocument)) : std::nullopt;
}

QVariantList runs(CoreDatabase &database, const QString &draftId, const QString &kind, int limit)
{
    QVariantList out;
    auto statement = database.prepare(QStringLiteral("SELECT * FROM studio_runs WHERE draft_id = ? AND (? = '' OR kind = ?) ORDER BY created_at DESC, rowid DESC LIMIT ?"));
    for (const QVariantMap &row : statement.bind(1, draftId).bind(2, kind).bind(3, kind).bind(4, limit).all()) {
        out.append(runFromRow(row, false));
    }
    return out;
}

void markRunStarted(CoreDatabase &database, const QString &runId)
{
    database.prepare(QStringLiteral("UPDATE studio_runs SET status = 'running', started_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ? AND status = 'queued'")).bind(1, runId).run();
}

void finishRun(CoreDatabase &database, const QString &runId, const QString &status, const QVariantMap &result, const QString &errorCode, const QString &errorMessage)
{
    database.prepare(QStringLiteral(
        "UPDATE studio_runs SET status = ?, result_json = ?, error_code = ?, error_message = ?, "
        "completed_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ? AND status IN ('queued', 'running')"))
        .bind(1, status)
        .bind(2, JsonValues::toJsonString(result))
        .bind(3, nullIfEmpty(errorCode))
        .bind(4, nullIfEmpty(errorMessage))
        .bind(5, runId)
        .run();
}

bool requestCancel(CoreDatabase &database, const QString &runId)
{
    database.prepare(QStringLiteral("UPDATE studio_runs SET cancel_requested = 1 WHERE id = ? AND status IN ('queued', 'running')")).bind(1, runId).run();
    return database.changes() > 0;
}

bool cancelRequested(CoreDatabase &database, const QString &runId)
{
    return database.prepare(QStringLiteral("SELECT cancel_requested FROM studio_runs WHERE id = ?")).bind(1, runId).scalar().toInt() == 1;
}

int failInterruptedRuns(CoreDatabase &database)
{
    database.prepare(QStringLiteral(
        "UPDATE studio_runs SET status = 'failed', error_code = 'INTERRUPTED', "
        "error_message = 'Archivist closed before this run finished.', result_json = COALESCE(result_json, '{}'), "
        "completed_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE status IN ('queued', 'running')")).run();
    const int count = database.changes();
    database.prepare(QStringLiteral("UPDATE studio_messages SET status = 'failed', text = 'Archivist closed before this reply arrived.' WHERE status = 'pending'")).run();
    return count;
}

QVariantMap newConversation(CoreDatabase &database, const QString &draftId, const QString &memberId)
{
    requireDraftRow(database, draftId);
    const QString id = newId();
    database.prepare(QStringLiteral("INSERT INTO studio_conversations (id, draft_id, member_id) VALUES (?, ?, ?)")).bind(1, id).bind(2, draftId).bind(3, memberId).run();
    return *conversation(database, id);
}

QVariantMap conversationFor(CoreDatabase &database, const QString &draftId, const QString &memberId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_conversations WHERE draft_id = ? AND member_id = ? ORDER BY updated_at DESC, rowid DESC LIMIT 1")).bind(1, draftId).bind(2, memberId).one();
    return row ? conversationFromRow(*row) : newConversation(database, draftId, memberId);
}

QVariantList conversations(CoreDatabase &database, const QString &draftId, const QString &memberId)
{
    QVariantList out;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM studio_conversations WHERE draft_id = ? AND member_id = ? ORDER BY updated_at DESC, rowid DESC")).bind(1, draftId).bind(2, memberId).all()) {
        out.append(conversationFromRow(row));
    }
    return out;
}

std::optional<QVariantMap> conversation(CoreDatabase &database, const QString &conversationId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM studio_conversations WHERE id = ?")).bind(1, conversationId).one();
    return row ? std::optional<QVariantMap>(conversationFromRow(*row)) : std::nullopt;
}

QVariantList messages(CoreDatabase &database, const QString &conversationId)
{
    QVariantList out;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM studio_messages WHERE conversation_id = ? ORDER BY position")).bind(1, conversationId).all()) {
        out.append(messageFromRow(row));
    }
    return out;
}

QVariantMap appendMessage(CoreDatabase &database, const QString &conversationId, const QString &role, const QString &text, const QString &status, const QString &runId, const QVariantMap &details)
{
    return atomically(database, [&] {
        const QString id = newId();
        const int position = database.prepare(QStringLiteral("SELECT COALESCE(MAX(position), 0) + 1 FROM studio_messages WHERE conversation_id = ?")).bind(1, conversationId).scalar().toInt();
        database.prepare(QStringLiteral("INSERT INTO studio_messages (id, conversation_id, position, role, text, status, run_id, details_json) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"))
            .bind(1, id)
            .bind(2, conversationId)
            .bind(3, position)
            .bind(4, role)
            .bind(5, text)
            .bind(6, status)
            .bind(7, nullIfEmpty(runId))
            .bind(8, JsonValues::toJsonString(details))
            .run();
        database.prepare(QStringLiteral("UPDATE studio_conversations SET updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?")).bind(1, conversationId).run();
        return messageFromRow(*database.prepare(QStringLiteral("SELECT * FROM studio_messages WHERE id = ?")).bind(1, id).one());
    });
}

void updateMessage(CoreDatabase &database, const QString &messageId, const QString &text, const QString &status, const QVariantMap &details)
{
    database.prepare(QStringLiteral("UPDATE studio_messages SET text = ?, status = ?, details_json = ? WHERE id = ?"))
        .bind(1, text)
        .bind(2, status)
        .bind(3, JsonValues::toJsonString(details))
        .bind(4, messageId)
        .run();
}

void renameConversationMember(CoreDatabase &database, const QString &draftId, const QString &from, const QString &to)
{
    database.prepare(QStringLiteral("UPDATE studio_conversations SET member_id = ? WHERE draft_id = ? AND member_id = ?")).bind(1, to).bind(2, draftId).bind(3, from).run();
}

QVariantList templates(CoreDatabase &database)
{
    QVariantList out;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM workspace_templates ORDER BY title COLLATE NOCASE")).all()) {
        out.append(QVariantMap{
            {QStringLiteral("id"), row.value(QStringLiteral("id"))},
            {QStringLiteral("title"), row.value(QStringLiteral("title"))},
            {QStringLiteral("origin"), row.value(QStringLiteral("origin"))},
            {QStringLiteral("version"), row.value(QStringLiteral("version")).toInt()},
            {QStringLiteral("definition"), JsonValues::parseObject(row.value(QStringLiteral("definition_json")).toString())},
            {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
        });
    }
    return out;
}

QVariantMap saveTemplate(CoreDatabase &database, const QString &id, const QString &title, const QString &origin, const QVariantMap &definition)
{
    if (id.trimmed().isEmpty() || title.trimmed().isEmpty()) {
        refuse(QStringLiteral("INVALID_TEMPLATE"), QStringLiteral("A template needs an id and a title."));
    }
    database.prepare(QStringLiteral(
        "INSERT INTO workspace_templates (id, title, origin, definition_json) VALUES (?, ?, ?, ?) "
        "ON CONFLICT(id) DO UPDATE SET title = excluded.title, definition_json = excluded.definition_json, version = version + 1, "
        "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')"))
        .bind(1, id.trimmed())
        .bind(2, title.trimmed())
        .bind(3, origin == QStringLiteral("assistant") ? origin : QStringLiteral("user"))
        .bind(4, JsonValues::toJsonString(definition))
        .run();
    for (const QVariant &item : templates(database)) {
        if (item.toMap().value(QStringLiteral("id")).toString() == id.trimmed()) {
            return item.toMap();
        }
    }
    return {};
}

bool removeTemplate(CoreDatabase &database, const QString &id)
{
    database.prepare(QStringLiteral("DELETE FROM workspace_templates WHERE id = ?")).bind(1, id).run();
    return database.changes() > 0;
}
}
