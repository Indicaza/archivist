#include "user_hats.h"

#include "Core/core_error.h"
#include "Core/Support/core_values.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QJsonObject>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");
const QString hatColumns = QStringLiteral(
    "id, name, icon, picture, color, description, about, working_style, communication, settings_json, "
    "sort_order, is_default, archived_at, created_at, updated_at"
);

QVariantMap parseJson(const QVariant &value)
{
    return QJsonDocument::fromJson(value.toString().toUtf8()).object().toVariantMap();
}

QString toJson(const QVariantMap &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(value)).toJson(QJsonDocument::Compact));
}

// Hat settings with every default filled in. Learning is on per Hat, but
// nothing is learned until the person turns it on globally (opt-in).
// Delegated Agents get nothing from a Hat unless the person allows it.
QVariantMap hatSettings(const QVariantMap &stored)
{
    return {
        {QStringLiteral("learning"), stored.value(QStringLiteral("learning"), true).toBool()},
        {QStringLiteral("shareWithDelegates"), stored.value(QStringLiteral("shareWithDelegates"), false).toBool()},
    };
}

// A Hat's picture is a file name in the profile's hat-images folder (the App
// copies the chosen picture there); never a path, so it can't point elsewhere.
QString imageName(const QVariant &value)
{
    const QString name = value.toString().trimmed();
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9-]{1,64}\\.(png|jpg|jpeg|webp|gif)$"));
    if (!name.isEmpty() && !valid.match(name).hasMatch()) {
        throw CoreError(QStringLiteral("That picture can't be used."));
    }
    return name;
}

QVariantMap profileSettings(const QVariantMap &stored)
{
    return {
        {QStringLiteral("learningEnabled"), stored.value(QStringLiteral("learningEnabled"), false).toBool()},
    };
}

QVariantMap mapHat(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("name"), row.value(QStringLiteral("name"))},
        {QStringLiteral("icon"), row.value(QStringLiteral("icon"))},
        {QStringLiteral("image"), row.value(QStringLiteral("picture"))},
        {QStringLiteral("color"), row.value(QStringLiteral("color"))},
        {QStringLiteral("description"), row.value(QStringLiteral("description"))},
        {QStringLiteral("about"), row.value(QStringLiteral("about"))},
        {QStringLiteral("workingStyle"), row.value(QStringLiteral("working_style"))},
        {QStringLiteral("communication"), row.value(QStringLiteral("communication"))},
        {QStringLiteral("settings"), hatSettings(parseJson(row.value(QStringLiteral("settings_json"))))},
        {QStringLiteral("sortOrder"), row.value(QStringLiteral("sort_order")).toInt()},
        {QStringLiteral("isDefault"), row.value(QStringLiteral("is_default")).toInt() == 1},
        {QStringLiteral("archivedAt"), nullable(row.value(QStringLiteral("archived_at")))},
        {QStringLiteral("createdAt"), row.value(QStringLiteral("created_at"))},
        {QStringLiteral("updatedAt"), row.value(QStringLiteral("updated_at"))},
    };
}

QString cleanText(const QVariant &value, int limit, const QString &field)
{
    if (!value.isValid() || value.isNull()) {
        return {};
    }
    if (value.typeId() != QMetaType::QString) {
        throw CoreError(QStringLiteral("%1 must be text.").arg(field));
    }
    const QString text = value.toString().trimmed();
    if (text.size() > limit) {
        throw CoreError(QStringLiteral("%1 is too long (at most %2 characters).").arg(field).arg(limit));
    }
    return text;
}

QString requiredName(const QVariant &value)
{
    const QString name = cleanText(value, UserHats::nameLimit, QStringLiteral("The name"));
    if (name.isEmpty()) {
        throw CoreError(QStringLiteral("Give the Hat a name."));
    }
    return name;
}

void ensureProfileRow(CoreDatabase &database)
{
    database.prepare(QStringLiteral("INSERT OR IGNORE INTO user_profile (id) VALUES (1)")).run();
}

void touchProfile(CoreDatabase &database)
{
    database.prepare(QStringLiteral("UPDATE user_profile SET updated_at = %1 WHERE id = 1").arg(nowSql)).run();
}
}

namespace UserHats
{
QVariantList hats(CoreDatabase &database, bool archived)
{
    QVariantList result;
    const auto rows = database
                          .prepare(QStringLiteral("SELECT %1 FROM user_hats WHERE archived_at IS %2 NULL "
                                                  "ORDER BY is_default DESC, sort_order, created_at, id")
                                       .arg(hatColumns, archived ? QStringLiteral("NOT") : QString()))
                          .all();
    for (const QVariantMap &row : rows) {
        result.append(mapHat(row));
    }
    return result;
}

std::optional<QVariantMap> hatById(CoreDatabase &database, const QString &hatId)
{
    if (!isUuid(hatId)) {
        return std::nullopt;
    }
    const auto row = database.prepare(QStringLiteral("SELECT %1 FROM user_hats WHERE id = ?").arg(hatColumns)).bind(1, hatId).one();
    return row ? std::optional<QVariantMap>(mapHat(*row)) : std::nullopt;
}

QVariantMap requireHat(CoreDatabase &database, const QString &hatId)
{
    const auto hat = hatById(database, hatId);
    if (!hat) {
        throw CoreError(QStringLiteral("Hat not found."));
    }
    return *hat;
}

QVariantMap createHat(CoreDatabase &database, const QVariantMap &input)
{
    const QString id = newId();
    const int order = database.prepare(QStringLiteral("SELECT COALESCE(MAX(sort_order), 0) + 1 FROM user_hats")).scalar().toInt();
    database
        .prepare(QStringLiteral(
            "INSERT INTO user_hats (id, name, icon, color, description, about, working_style, communication, settings_json, sort_order, picture) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
        ))
        .bind(1, id)
        .bind(2, requiredName(input.value(QStringLiteral("name"))))
        .bind(3, cleanText(input.value(QStringLiteral("icon")), 40, QStringLiteral("The icon")))
        .bind(4, cleanText(input.value(QStringLiteral("color")), 16, QStringLiteral("The colour")))
        .bind(5, cleanText(input.value(QStringLiteral("description")), descriptionLimit, QStringLiteral("The description")))
        .bind(6, cleanText(input.value(QStringLiteral("about")), textLimit, QStringLiteral("About me")))
        .bind(7, cleanText(input.value(QStringLiteral("workingStyle")), textLimit, QStringLiteral("How I like to work")))
        .bind(8, cleanText(input.value(QStringLiteral("communication")), textLimit, QStringLiteral("How I like AI to communicate")))
        .bind(9, toJson(hatSettings(input.value(QStringLiteral("settings")).toMap())))
        .bind(10, order)
        .bind(11, imageName(input.value(QStringLiteral("image"))))
        .run();
    return requireHat(database, id);
}

QVariantMap updateHat(CoreDatabase &database, const QString &hatId, const QVariantMap &input)
{
    const QVariantMap current = requireHat(database, hatId);
    QStringList sets;
    QVariantList values;
    const auto text = [&](const QString &key, const QString &column, int limit, const QString &field) {
        if (input.contains(key)) {
            sets.append(column + QStringLiteral(" = ?"));
            values.append(cleanText(input.value(key), limit, field));
        }
    };
    if (input.contains(QStringLiteral("name"))) {
        sets.append(QStringLiteral("name = ?"));
        values.append(requiredName(input.value(QStringLiteral("name"))));
    }
    text(QStringLiteral("icon"), QStringLiteral("icon"), 40, QStringLiteral("The icon"));
    text(QStringLiteral("color"), QStringLiteral("color"), 16, QStringLiteral("The colour"));
    if (input.contains(QStringLiteral("image"))) {
        sets.append(QStringLiteral("picture = ?"));
        values.append(imageName(input.value(QStringLiteral("image"))));
    }
    text(QStringLiteral("description"), QStringLiteral("description"), descriptionLimit, QStringLiteral("The description"));
    text(QStringLiteral("about"), QStringLiteral("about"), textLimit, QStringLiteral("About me"));
    text(QStringLiteral("workingStyle"), QStringLiteral("working_style"), textLimit, QStringLiteral("How I like to work"));
    text(QStringLiteral("communication"), QStringLiteral("communication"), textLimit, QStringLiteral("How I like AI to communicate"));
    if (input.contains(QStringLiteral("settings"))) {
        QVariantMap merged = current.value(QStringLiteral("settings")).toMap();
        const QVariantMap changes = input.value(QStringLiteral("settings")).toMap();
        for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
            merged.insert(it.key(), it.value());
        }
        sets.append(QStringLiteral("settings_json = ?"));
        values.append(toJson(hatSettings(merged)));
        if (current.value(QStringLiteral("settings")).toMap().value(QStringLiteral("learning")).toBool()
            && !hatSettings(merged).value(QStringLiteral("learning")).toBool()) {
            resetLearning(database, hatId);
        }
    }
    if (sets.isEmpty()) {
        return current;
    }
    sets.append(QStringLiteral("updated_at = %1").arg(nowSql));
    values.append(hatId);
    database.prepare(QStringLiteral("UPDATE user_hats SET %1 WHERE id = ?").arg(sets.join(QStringLiteral(", ")))).bindAll(values).run();
    return requireHat(database, hatId);
}

QVariantMap duplicateHat(CoreDatabase &database, const QString &hatId)
{
    const QVariantMap source = requireHat(database, hatId);
    QString name = source.value(QStringLiteral("name")).toString() + QStringLiteral(" copy");
    if (name.size() > nameLimit) {
        name = name.right(nameLimit);
    }
    QVariantMap input = source;
    input.insert(QStringLiteral("name"), name);
    return createHat(database, input);
}

QVariantMap archiveHat(CoreDatabase &database, const QString &hatId)
{
    const QVariantMap hat = requireHat(database, hatId);
    if (hat.value(QStringLiteral("isDefault")).toBool()) {
        throw CoreError(QStringLiteral("The default Hat can't be archived."));
    }
    database
        .prepare(QStringLiteral("UPDATE user_hats SET archived_at = COALESCE(archived_at, %1), updated_at = %1 WHERE id = ?").arg(nowSql))
        .bind(1, hatId)
        .run();
    ensureProfileRow(database);
    database
        .prepare(QStringLiteral("UPDATE user_profile SET active_hat_id = ? WHERE id = 1 AND active_hat_id = ?"))
        .bind(1, defaultHatId(database))
        .bind(2, hatId)
        .run();
    return requireHat(database, hatId);
}

QVariantMap restoreHat(CoreDatabase &database, const QString &hatId)
{
    requireHat(database, hatId);
    database.prepare(QStringLiteral("UPDATE user_hats SET archived_at = NULL, updated_at = %1 WHERE id = ?").arg(nowSql)).bind(1, hatId).run();
    return requireHat(database, hatId);
}

void deleteHat(CoreDatabase &database, const QString &hatId)
{
    const QVariantMap hat = requireHat(database, hatId);
    if (hat.value(QStringLiteral("isDefault")).toBool()) {
        throw CoreError(QStringLiteral("The default Hat can't be deleted."));
    }
    const QString fallback = defaultHatId(database);
    ensureProfileRow(database);
    database
        .prepare(QStringLiteral("UPDATE user_profile SET active_hat_id = ? WHERE id = 1 AND active_hat_id = ?"))
        .bind(1, fallback)
        .bind(2, hatId)
        .run();
    // Conversations, runs and tasks keep their history but lose the Hat:
    // they are never moved into another Hat's private context.
    // "none" (not NULL) so the next reply doesn't bind them to the active Hat.
    database.prepare(QStringLiteral("UPDATE chats SET hat_id = 'none' WHERE hat_id = ?")).bind(1, hatId).run();
    for (const QString &table : {QStringLiteral("ai_runs"), QStringLiteral("agent_tasks"), QStringLiteral("messages")}) {
        database.prepare(QStringLiteral("UPDATE %1 SET hat_id = NULL WHERE hat_id = ?").arg(table)).bind(1, hatId).run();
    }
    database.prepare(QStringLiteral("DELETE FROM user_observations WHERE hat_id = ?")).bind(1, hatId).run();
    database.prepare(QStringLiteral("DELETE FROM user_hats WHERE id = ?")).bind(1, hatId).run();
}

QString defaultHatId(CoreDatabase &database)
{
    const QVariant id = database.prepare(QStringLiteral("SELECT id FROM user_hats WHERE is_default = 1")).scalar();
    if (!id.toString().isEmpty()) {
        return id.toString();
    }
    const QString created = newId();
    database
        .prepare(QStringLiteral("INSERT INTO user_hats (id, name, icon, is_default) VALUES (?, 'Everyday', 'home', 1)"))
        .bind(1, created)
        .run();
    return created;
}

QString activeHatId(CoreDatabase &database)
{
    const QVariant stored = database
                                .prepare(QStringLiteral(
                                    "SELECT user_hats.id FROM user_profile JOIN user_hats ON user_hats.id = user_profile.active_hat_id "
                                    "WHERE user_profile.id = 1 AND user_hats.archived_at IS NULL"
                                ))
                                .scalar();
    return stored.toString().isEmpty() ? defaultHatId(database) : stored.toString();
}

QVariantMap setActiveHat(CoreDatabase &database, const QString &hatId)
{
    const QVariantMap hat = requireHat(database, hatId);
    if (!isNullish(hat.value(QStringLiteral("archivedAt")))) {
        throw CoreError(QStringLiteral("Restore this Hat before wearing it."));
    }
    ensureProfileRow(database);
    database.prepare(QStringLiteral("UPDATE user_profile SET active_hat_id = ? WHERE id = 1")).bind(1, hatId).run();
    touchProfile(database);
    return hat;
}

QVariantMap profile(CoreDatabase &database)
{
    const auto row = database
                         .prepare(QStringLiteral("SELECT about, working_style, communication, settings_json FROM user_profile WHERE id = 1"))
                         .one();
    const QVariantMap values = row.value_or(QVariantMap{});
    return {
        {QStringLiteral("about"), values.value(QStringLiteral("about")).toString()},
        {QStringLiteral("workingStyle"), values.value(QStringLiteral("working_style")).toString()},
        {QStringLiteral("communication"), values.value(QStringLiteral("communication")).toString()},
        {QStringLiteral("settings"), profileSettings(parseJson(values.value(QStringLiteral("settings_json"), QStringLiteral("{}"))))},
        {QStringLiteral("activeHatId"), activeHatId(database)},
    };
}

QVariantMap updateProfile(CoreDatabase &database, const QVariantMap &input)
{
    ensureProfileRow(database);
    const QVariantMap current = profile(database);
    QStringList sets;
    QVariantList values;
    const auto text = [&](const QString &key, const QString &column, const QString &field) {
        if (input.contains(key)) {
            sets.append(column + QStringLiteral(" = ?"));
            values.append(cleanText(input.value(key), textLimit, field));
        }
    };
    text(QStringLiteral("about"), QStringLiteral("about"), QStringLiteral("About me"));
    text(QStringLiteral("workingStyle"), QStringLiteral("working_style"), QStringLiteral("How I like to work"));
    text(QStringLiteral("communication"), QStringLiteral("communication"), QStringLiteral("How I like AI to communicate"));
    if (input.contains(QStringLiteral("settings"))) {
        QVariantMap merged = current.value(QStringLiteral("settings")).toMap();
        const QVariantMap changes = input.value(QStringLiteral("settings")).toMap();
        for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
            merged.insert(it.key(), it.value());
        }
        sets.append(QStringLiteral("settings_json = ?"));
        values.append(toJson(profileSettings(merged)));
        if (current.value(QStringLiteral("settings")).toMap().value(QStringLiteral("learningEnabled")).toBool()
            && !profileSettings(merged).value(QStringLiteral("learningEnabled")).toBool()) {
            resetLearning(database, {});
        }
    }
    if (!sets.isEmpty()) {
        sets.append(QStringLiteral("updated_at = %1").arg(nowSql));
        database.prepare(QStringLiteral("UPDATE user_profile SET %1 WHERE id = 1").arg(sets.join(QStringLiteral(", ")))).bindAll(values).run();
    }
    return profile(database);
}

void resetLearning(CoreDatabase &database, const QString &hatId)
{
    auto statement = database.prepare(
        QStringLiteral("UPDATE user_hats SET learning_reset_at = %1%2").arg(nowSql, hatId.isEmpty() ? QString() : QStringLiteral(" WHERE id = ?"))
    );
    if (!hatId.isEmpty()) {
        statement.bind(1, hatId);
    }
    statement.run();
}

bool learningResetSince(CoreDatabase &database, const QString &hatId, const QString &since)
{
    return database
               .prepare(QStringLiteral("SELECT NOT EXISTS (SELECT 1 FROM user_hats WHERE id = ?2 AND COALESCE(learning_reset_at, '') < ?1)"))
               .bind(1, since)
               .bind(2, hatId)
               .scalar()
               .toInt() == 1;
}

QString now(CoreDatabase &database)
{
    return database.prepare(QStringLiteral("SELECT %1").arg(nowSql)).scalar().toString();
}

bool learningEnabled(CoreDatabase &database, const QString &hatId)
{
    if (!profile(database).value(QStringLiteral("settings")).toMap().value(QStringLiteral("learningEnabled")).toBool()) {
        return false;
    }
    const auto hat = hatById(database, hatId);
    return hat && isNullish(hat->value(QStringLiteral("archivedAt")))
        && hat->value(QStringLiteral("settings")).toMap().value(QStringLiteral("learning")).toBool();
}

QString chatHatId(CoreDatabase &database, const QString &chatId)
{
    return database.prepare(QStringLiteral("SELECT hat_id FROM chats WHERE id = ?")).bind(1, chatId).scalar().toString();
}

QString bindChatToActiveHat(CoreDatabase &database, const QString &chatId)
{
    const QString existing = chatHatId(database, chatId);
    if (!existing.isEmpty()) {
        return existing;
    }
    const QString hatId = activeHatId(database);
    database.prepare(QStringLiteral("UPDATE chats SET hat_id = ? WHERE id = ? AND hat_id IS NULL")).bind(1, hatId).bind(2, chatId).run();
    return chatHatId(database, chatId);
}

QString setChatHat(CoreDatabase &database, const QString &chatId, const QString &hatId)
{
    const QVariantMap hat = requireHat(database, hatId);
    if (!hat.value(QStringLiteral("archivedAt")).toString().isEmpty()) {
        throw CoreError(QStringLiteral("Restore the Hat before wearing it."));
    }
    database.prepare(QStringLiteral("UPDATE chats SET hat_id = ? WHERE id = ?")).bind(1, hatId).bind(2, chatId).run();
    if (database.changes() == 0) {
        throw CoreError(QStringLiteral("Conversation not found."));
    }
    return hatId;
}
}
