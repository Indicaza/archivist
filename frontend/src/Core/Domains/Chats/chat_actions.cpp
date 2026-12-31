#include "chat_actions.h"

#include "chat_repository.h"

#include "Core/Domains/Collections/collection_repository.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/Support/transactions.h"
#include "Core/core_error.h"

namespace ChatActions
{
using CoreValues::isNullish;
using CoreValues::newId;

namespace
{
const QString createProject = QStringLiteral("create_project");
const QString moveChat = QStringLiteral("move_chat");
const QString linkLibrary = QStringLiteral("link_library");
const QString unlinkLibrary = QStringLiteral("unlink_library");
const QString startChat = QStringLiteral("start_chat");

QString quoted(const QString &name)
{
    return QStringLiteral("\u201C%1\u201D").arg(name);
}

std::optional<QVariantMap> activeProject(CoreDatabase &database, const QString &projectId)
{
    if (projectId.isEmpty()) {
        return std::nullopt;
    }
    return database.prepare(QStringLiteral("SELECT id, name FROM collections WHERE id = ? AND archived_at IS NULL")).bind(1, projectId).one();
}

std::optional<QVariantMap> activeLibrary(CoreDatabase &database, const QString &libraryId)
{
    if (libraryId.isEmpty()) {
        return std::nullopt;
    }
    const auto library = LibraryRepository::libraryById(database, libraryId);
    if (!library || !isNullish(library->value(QStringLiteral("archivedAt")))) {
        return std::nullopt;
    }
    return library;
}

QVariantMap requireProject(CoreDatabase &database, const QString &projectId)
{
    const auto project = activeProject(database, projectId);
    if (!project) {
        throw CoreError(QStringLiteral("That project doesn't exist or is archived. Call chats_overview for current ids."));
    }
    return *project;
}

QVariantMap requireLibrary(CoreDatabase &database, const QString &libraryId)
{
    const auto library = activeLibrary(database, libraryId);
    if (!library) {
        throw CoreError(QStringLiteral("That Library doesn't exist or is archived. Call chats_overview for current ids."));
    }
    return *library;
}

// The chat's active projects (normally one).
QStringList projectsOf(CoreDatabase &database, const QString &chatId)
{
    QStringList ids;
    for (const QVariantMap &row : database.prepare(QStringLiteral(
             "SELECT c.id FROM collection_items i JOIN collections c ON c.id = i.collection_id "
             "WHERE i.item_type = 'chat' AND i.item_id = ? AND c.archived_at IS NULL ORDER BY c.position, c.name"))
                                      .bind(1, chatId)
                                      .all()) {
        ids.append(row.value(QStringLiteral("id")).toString());
    }
    return ids;
}

bool projectNameTaken(CoreDatabase &database, const QString &name)
{
    return database.prepare(QStringLiteral("SELECT 1 FROM collections WHERE archived_at IS NULL AND lower(trim(name)) = lower(trim(?))"))
        .bind(1, name)
        .scalar()
        .toBool();
}

QString chatLibraryId(CoreDatabase &database, const QString &chatId)
{
    return database.prepare(QStringLiteral("SELECT IFNULL(library_id, '') FROM chats WHERE id = ?")).bind(1, chatId).scalar().toString();
}

QVariantMap mapAction(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("chatId"), row.value(QStringLiteral("chat_id"))},
        {QStringLiteral("runId"), row.value(QStringLiteral("run_id"))},
        {QStringLiteral("messageId"), row.value(QStringLiteral("message_id"))},
        {QStringLiteral("action"), row.value(QStringLiteral("action"))},
        {QStringLiteral("input"), JsonValues::parseObject(row.value(QStringLiteral("input_json")).toString())},
        {QStringLiteral("summary"), row.value(QStringLiteral("summary"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("result"), JsonValues::parseObject(row.value(QStringLiteral("result_json")).toString())},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("decidedAt"), row.value(QStringLiteral("decided_at"))},
    };
}

QVariantMap requireAction(CoreDatabase &database, const QString &actionId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM chat_actions WHERE id = ?")).bind(1, actionId).one();
    if (!row) {
        throw CoreError(QStringLiteral("That action no longer exists."));
    }
    return mapAction(*row);
}

void finishAction(CoreDatabase &database, const QString &actionId, const QString &status, const QVariantMap &result)
{
    database
        .prepare(QStringLiteral("UPDATE chat_actions SET status = ?, result_json = ?, decided_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE id = ?"))
        .bind(1, status)
        .bind(2, JsonValues::toJsonString(result))
        .bind(3, actionId)
        .run();
}

// Checks an action's targets and describes it. Used when it is proposed and
// again when it is applied, so both see the same rules.
QString validate(CoreDatabase &database, const QString &chatId, const QString &action, const QVariantMap &input)
{
    const QString projectId = input.value(QStringLiteral("projectId")).toString();
    const QString libraryId = input.value(QStringLiteral("libraryId")).toString();

    if (action == createProject) {
        const QString name = input.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty() || name.size() > 120) {
            throw CoreError(QStringLiteral("A project needs a name of 1 to 120 characters."));
        }
        if (projectNameTaken(database, name)) {
            throw CoreError(QStringLiteral("A project called %1 already exists. Propose move_chat to it instead.").arg(quoted(name)));
        }
        QString summary = QStringLiteral("Create the project %1").arg(quoted(name));
        if (!libraryId.isEmpty()) {
            summary += QStringLiteral(" with the Library %1").arg(quoted(requireLibrary(database, libraryId).value(QStringLiteral("name")).toString()));
        }
        if (input.value(QStringLiteral("moveChat")).toBool()) {
            summary += QStringLiteral(", and move this chat into it");
        }
        return summary;
    }
    if (action == moveChat) {
        const QStringList current = projectsOf(database, chatId);
        if (projectId.isEmpty()) {
            if (current.isEmpty()) {
                throw CoreError(QStringLiteral("This chat isn't in a project."));
            }
            return QStringLiteral("Take this chat out of its project");
        }
        const QVariantMap project = requireProject(database, projectId);
        if (current == QStringList{projectId}) {
            throw CoreError(QStringLiteral("This chat is already in %1.").arg(quoted(project.value(QStringLiteral("name")).toString())));
        }
        return QStringLiteral("Move this chat to %1").arg(quoted(project.value(QStringLiteral("name")).toString()));
    }
    if (action == linkLibrary) {
        const QVariantMap library = requireLibrary(database, libraryId);
        if (chatLibraryId(database, chatId) == libraryId) {
            throw CoreError(QStringLiteral("This chat already uses %1.").arg(quoted(library.value(QStringLiteral("name")).toString())));
        }
        return QStringLiteral("Use the Library %1 in this chat").arg(quoted(library.value(QStringLiteral("name")).toString()));
    }
    if (action == unlinkLibrary) {
        const QString current = chatLibraryId(database, chatId);
        if (current.isEmpty()) {
            throw CoreError(QStringLiteral("This chat doesn't use a Library."));
        }
        const auto library = LibraryRepository::libraryById(database, current);
        return QStringLiteral("Stop using %1 in this chat").arg(quoted(library ? library->value(QStringLiteral("name")).toString() : QStringLiteral("its Library")));
    }
    if (action == startChat) {
        const QString title = input.value(QStringLiteral("title")).toString().trimmed();
        QString summary = title.isEmpty() ? QStringLiteral("Start a new chat") : QStringLiteral("Start a new chat, %1").arg(quoted(title));
        if (!projectId.isEmpty()) {
            summary += QStringLiteral(" in %1").arg(quoted(requireProject(database, projectId).value(QStringLiteral("name")).toString()));
        }
        if (!libraryId.isEmpty()) {
            summary += QStringLiteral(" using %1").arg(quoted(requireLibrary(database, libraryId).value(QStringLiteral("name")).toString()));
        }
        return summary;
    }
    throw CoreError(QStringLiteral("Unknown chat action."));
}
} // namespace

const QStringList &kinds()
{
    static const QStringList values{createProject, moveChat, linkLibrary, unlinkLibrary, startChat};
    return values;
}

QVariantMap overview(CoreDatabase &database, const QString &chatId, const QString &query)
{
    const auto chat = ChatRepository::chatById(database, chatId);
    if (!chat) {
        throw CoreError(QStringLiteral("This chat no longer exists."));
    }

    QVariantList projects;
    QHash<QString, QString> projectNames;
    for (const QVariantMap &row : database.prepare(QStringLiteral(
             "SELECT c.id, c.name, "
             "(SELECT count(*) FROM collection_items i JOIN chats ch ON ch.id = i.item_id "
             " WHERE i.collection_id = c.id AND i.item_type = 'chat' AND ch.archived_at IS NULL) AS chats "
             "FROM collections c WHERE c.archived_at IS NULL ORDER BY c.position, lower(c.name)"))
                                      .all()) {
        const QString id = row.value(QStringLiteral("id")).toString();
        projectNames.insert(id, row.value(QStringLiteral("name")).toString());
        QVariantList libraries;
        for (const QVariantMap &library : database.prepare(QStringLiteral(
                 "SELECT l.id, l.name FROM collection_items i JOIN libraries l ON l.id = i.item_id "
                 "WHERE i.collection_id = ? AND i.item_type = 'library' AND l.archived_at IS NULL ORDER BY i.position"))
                                              .bind(1, id)
                                              .all()) {
            libraries.append(QVariantMap{{QStringLiteral("id"), library.value(QStringLiteral("id"))}, {QStringLiteral("name"), library.value(QStringLiteral("name"))}});
        }
        projects.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), row.value(QStringLiteral("name"))},
            {QStringLiteral("libraries"), libraries},
            {QStringLiteral("chatCount"), row.value(QStringLiteral("chats"))},
        });
    }

    QVariantList libraries;
    QHash<QString, QString> libraryNames;
    for (const QVariant &value : LibraryRepository::activeLibraries(database)) {
        const QVariantMap library = value.toMap();
        libraryNames.insert(library.value(QStringLiteral("id")).toString(), library.value(QStringLiteral("name")).toString());
        libraries.append(QVariantMap{{QStringLiteral("id"), library.value(QStringLiteral("id"))}, {QStringLiteral("name"), library.value(QStringLiteral("name"))}});
    }

    const auto reference = [](const QString &id, const QHash<QString, QString> &names) {
        return id.isEmpty() || !names.contains(id) ? QVariant::fromValue(nullptr)
                                                   : QVariant(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), names.value(id)}});
    };
    const QStringList chatProjects = projectsOf(database, chatId);
    QVariantMap result{
        {QStringLiteral("chat"), QVariantMap{
            {QStringLiteral("id"), chatId},
            {QStringLiteral("title"), chat->value(QStringLiteral("title"))},
            {QStringLiteral("project"), reference(chatProjects.value(0), projectNames)},
            {QStringLiteral("library"), reference(chatLibraryId(database, chatId), libraryNames)},
        }},
        {QStringLiteral("projects"), projects},
        {QStringLiteral("libraries"), libraries},
    };

    const QString needle = query.trimmed();
    if (!needle.isEmpty()) {
        QVariantList chats;
        QString pattern = needle;
        pattern.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('%'), QStringLiteral("\\%")).replace(QLatin1Char('_'), QStringLiteral("\\_"));
        for (const QVariantMap &row : database.prepare(QStringLiteral(
                 "SELECT id, title, updated_at FROM chats WHERE archived_at IS NULL AND id <> ? AND title LIKE ? ESCAPE '\\' "
                 "ORDER BY updated_at DESC LIMIT 20"))
                                          .bind(1, chatId)
                                          .bind(2, QStringLiteral("%") + pattern + QStringLiteral("%"))
                                          .all()) {
            const QString id = row.value(QStringLiteral("id")).toString();
            chats.append(QVariantMap{
                {QStringLiteral("id"), id},
                {QStringLiteral("title"), row.value(QStringLiteral("title"))},
                {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
                {QStringLiteral("project"), reference(projectsOf(database, id).value(0), projectNames)},
            });
        }
        result.insert(QStringLiteral("chats"), chats);
    }
    return result;
}

QVariantMap propose(CoreDatabase &database, const QString &chatId, const QString &runId, const QString &action, const QVariantMap &input)
{
    if (!kinds().contains(action)) {
        throw CoreError(QStringLiteral("Unknown chat action."));
    }
    const auto chat = ChatRepository::chatById(database, chatId);
    if (!chat || !isNullish(chat->value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("This chat is archived or gone."));
    }
    const QString summary = validate(database, chatId, action, input);
    const QString id = newId();
    const QVariant messageId = runId.isEmpty()
        ? QVariant()
        : database.prepare(QStringLiteral("SELECT assistant_message_id FROM ai_runs WHERE id = ?")).bind(1, runId).scalar();
    database
        .prepare(QStringLiteral("INSERT INTO chat_actions (id, chat_id, run_id, message_id, action, input_json, summary) VALUES (?, ?, ?, ?, ?, ?, ?)"))
        .bind(1, id)
        .bind(2, chatId)
        .bind(3, runId.isEmpty() ? QVariant() : QVariant(runId))
        .bind(4, messageId)
        .bind(5, action)
        .bind(6, JsonValues::toJsonString(input))
        .bind(7, summary)
        .run();
    return requireAction(database, id);
}

QVariantList forChat(CoreDatabase &database, const QString &chatId)
{
    QVariantList result;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT * FROM chat_actions WHERE chat_id = ? ORDER BY created_at, rowid")).bind(1, chatId).all()) {
        result.append(mapAction(row));
    }
    return result;
}

QVariantMap apply(CoreDatabase &database, const QString &actionId)
{
    const QVariantMap action = requireAction(database, actionId);
    if (action.value(QStringLiteral("status")).toString() != QStringLiteral("pending")) {
        throw CoreError(QStringLiteral("This action was already %1.").arg(action.value(QStringLiteral("status")).toString()));
    }
    const QString chatId = action.value(QStringLiteral("chatId")).toString();
    const QString kind = action.value(QStringLiteral("action")).toString();
    const QVariantMap input = action.value(QStringLiteral("input")).toMap();

    // Stale: the world changed since it was proposed. Fail closed, say why,
    // and keep the record.
    try {
        validate(database, chatId, kind, input);
        const auto chat = ChatRepository::chatById(database, chatId);
        if (!chat || !isNullish(chat->value(QStringLiteral("archivedAt")))) {
            throw CoreError(QStringLiteral("This chat is archived."));
        }
    } catch (const CoreError &error) {
        // Recorded, not thrown: the caller's transaction must keep it.
        const QVariantMap result{{QStringLiteral("error"), error.message()}};
        finishAction(database, actionId, QStringLiteral("stale"), result);
        return QVariantMap{{QStringLiteral("chatId"), chatId}, {QStringLiteral("action"), kind}, {QStringLiteral("stale"), true}, {QStringLiteral("error"), error.message()}};
    }

    return Transactions::join(database, [&]() {
        QVariantMap result{{QStringLiteral("chatId"), chatId}, {QStringLiteral("action"), kind}};
        const QString projectId = input.value(QStringLiteral("projectId")).toString();
        const QString libraryId = input.value(QStringLiteral("libraryId")).toString();

        if (kind == createProject) {
            QVariantMap collection{{QStringLiteral("name"), input.value(QStringLiteral("name")).toString().trimmed()}};
            if (!libraryId.isEmpty()) {
                collection.insert(QStringLiteral("libraryIds"), QStringList{libraryId});
            }
            const QString created = CollectionRepository::createCollection(database, collection).value(QStringLiteral("id")).toString();
            if (input.value(QStringLiteral("moveChat")).toBool()) {
                ChatRepository::updateChat(database, chatId, {{QStringLiteral("projectId"), created}});
            }
            result.insert(QStringLiteral("projectId"), created);
        } else if (kind == moveChat) {
            ChatRepository::updateChat(database, chatId, {{QStringLiteral("projectId"), projectId}});
            result.insert(QStringLiteral("projectId"), projectId);
        } else if (kind == linkLibrary) {
            ChatRepository::updateChat(database, chatId, {{QStringLiteral("contextLibraryId"), libraryId}});
            result.insert(QStringLiteral("libraryId"), libraryId);
        } else if (kind == unlinkLibrary) {
            ChatRepository::updateChat(database, chatId, {{QStringLiteral("contextLibraryId"), QString()}});
        } else if (kind == startChat) {
            const auto chat = ChatRepository::chatById(database, chatId);
            QVariantMap create{{QStringLiteral("agentId"), chat->value(QStringLiteral("agentId"))}};
            const QString title = input.value(QStringLiteral("title")).toString().trimmed();
            if (!title.isEmpty()) {
                create.insert(QStringLiteral("title"), title.left(200));
            }
            if (!libraryId.isEmpty()) {
                create.insert(QStringLiteral("libraryId"), libraryId);
            }
            const QString created = ChatRepository::createChat(database, create).value(QStringLiteral("id")).toString();
            if (!projectId.isEmpty()) {
                ChatRepository::updateChat(database, created, {{QStringLiteral("projectId"), projectId}});
            }
            result.insert(QStringLiteral("createdChatId"), created);
            result.insert(QStringLiteral("projectId"), projectId);
        }
        finishAction(database, actionId, QStringLiteral("applied"), result);
        return result;
    });
}

QVariantMap decline(CoreDatabase &database, const QString &actionId)
{
    const QVariantMap action = requireAction(database, actionId);
    if (action.value(QStringLiteral("status")).toString() != QStringLiteral("pending")) {
        return action;
    }
    finishAction(database, actionId, QStringLiteral("declined"), {});
    return requireAction(database, actionId);
}
} // namespace ChatActions
