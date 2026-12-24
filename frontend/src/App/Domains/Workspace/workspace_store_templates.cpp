// WorkspaceStore: workspace templates.
//
// A layout says where panels are. A template is a recipe: named slots, what
// kind of thing each holds, and how the room is shared. Its items are
// semantic ("the chat", "the Studio graph"), so applying one binds it to the
// conversation and the agent or swarm in front, never to fixed ids.
//
// Built-in templates ship in workspace_compose.cpp. The ones a person saves,
// or Archivist makes for them, are plain JSON files in the profile's
// workspace-templates folder, one per template, so they can be read, edited,
// copied and versioned by hand. A file that isn't a usable template is
// skipped and reported, never applied.

#include "workspace_store.h"

#include "Core/Support/app_profile.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

using namespace Workspace;

namespace
{
QVariantMap failed(const QString &code, const QString &message)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("code"), code}, {QStringLiteral("error"), message}};
}

QString slugOf(const QString &name)
{
    QString out;
    for (const QChar c : name.toLower()) {
        if ((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))) {
            out.append(c);
        } else if (!out.isEmpty() && !out.endsWith(QLatin1Char('_'))) {
            out.append(QLatin1Char('_'));
        }
    }
    while (out.endsWith(QLatin1Char('_'))) {
        out.chop(1);
    }
    if (out.isEmpty() || !out.at(0).isLetter()) {
        out.prepend(QStringLiteral("t_"));
    }
    return out.left(40);
}

bool isBuiltIn(const QString &id)
{
    for (const Compose::Template &recipe : Compose::builtInTemplates()) {
        if (recipe.id == id) {
            return true;
        }
    }
    return false;
}
}

QString WorkspaceStore::templatesFolder() const
{
    return QDir(AppProfile::dataLocation()).filePath(QStringLiteral("workspace-templates"));
}

void WorkspaceStore::loadTemplates()
{
    QList<Compose::Template> custom;
    m_templateProblems.clear();
    m_templateOrigins.clear();
    const QDir folder(templatesFolder());
    for (const QString &name : folder.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(folder.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonObject recipe = QJsonDocument::fromJson(file.readAll()).object();
        const QString problem = recipe.isEmpty() ? QStringLiteral("It isn't a JSON object.") : Compose::checkTemplate(recipe);
        const QString id = recipe.value(QStringLiteral("id")).toString();
        if (!problem.isEmpty() || isBuiltIn(id)) {
            m_templateProblems.append(QVariantMap{
                {QStringLiteral("file"), name},
                {QStringLiteral("problem"), problem.isEmpty() ? QStringLiteral("“%1” is the id of a built-in template.").arg(id) : problem},
            });
            continue;
        }
        custom.append({id, recipe.value(QStringLiteral("name")).toString(), recipe.value(QStringLiteral("version")).toInt(1),
                       recipe.value(QStringLiteral("description")).toString(), recipe});
        m_templateOrigins.insert(id, recipe.value(QStringLiteral("origin")).toString() == QStringLiteral("assistant") ? QStringLiteral("assistant") : QStringLiteral("user"));
    }
    Compose::setCustomTemplates(custom);
    emit templatesChanged();
}

QVariantList WorkspaceStore::templates() const
{
    QVariantList out;
    for (const Compose::Template &recipe : Compose::templates()) {
        QStringList slotNames;
        for (const QJsonValue &slot : recipe.recipe.value(QStringLiteral("slots")).toArray()) {
            slotNames.append(slot.toObject().value(QStringLiteral("name")).toString());
        }
        out.append(QVariantMap{
            {QStringLiteral("id"), recipe.id},
            {QStringLiteral("name"), recipe.name},
            {QStringLiteral("description"), recipe.description},
            {QStringLiteral("version"), recipe.version},
            {QStringLiteral("origin"), m_templateOrigins.value(recipe.id, QStringLiteral("builtin"))},
            {QStringLiteral("slots"), slotNames},
            {QStringLiteral("tree"), recipe.recipe.value(QStringLiteral("tree")).toObject().toVariantMap()},
        });
    }
    return out;
}

QVariantMap WorkspaceStore::writeTemplate(QJsonObject recipe, const QString &origin)
{
    const QString id = recipe.value(QStringLiteral("id")).toString();
    if (isBuiltIn(id)) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("“%1” is a built-in template. Save yours under another name.").arg(recipe.value(QStringLiteral("name")).toString()));
    }
    const QString problem = Compose::checkTemplate(recipe);
    if (!problem.isEmpty()) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), problem);
    }
    // Saving over a template makes its next version.
    int version = 1;
    for (const Compose::Template &existing : Compose::templates()) {
        if (existing.id == id) {
            version = existing.version + 1;
        }
    }
    recipe.insert(QStringLiteral("format"), QStringLiteral("archivist.workspace-template"));
    recipe.insert(QStringLiteral("version"), version);
    recipe.insert(QStringLiteral("origin"), origin == QStringLiteral("assistant") ? QStringLiteral("assistant") : QStringLiteral("user"));
    QDir().mkpath(templatesFolder());
    QSaveFile file(QDir(templatesFolder()).filePath(id + QStringLiteral(".json")));
    const QByteArray bytes = QJsonDocument(recipe).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        return failed(QStringLiteral("WRITE_FAILED"), QStringLiteral("Couldn't write the template file."));
    }
    loadTemplates();
    return {
        {QStringLiteral("ok"), true},
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), recipe.value(QStringLiteral("name")).toString()},
        {QStringLiteral("version"), version},
        {QStringLiteral("file"), file.fileName()},
    };
}

QVariantMap WorkspaceStore::saveTemplate(const QString &name, const QString &description, const QString &origin)
{
    const QString trimmed = name.simplified();
    if (trimmed.isEmpty()) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("A template needs a name."));
    }
    // The same name saves over the same template.
    QString id = slugOf(trimmed);
    for (const Compose::Template &existing : Compose::templates()) {
        if (existing.name.compare(trimmed, Qt::CaseInsensitive) == 0 && !isBuiltIn(existing.id)) {
            id = existing.id;
        }
    }
    if (isBuiltIn(id)) {
        id += QStringLiteral("_custom");
    }
    QString problem;
    const auto recipe = Compose::captureTemplate(m_model, id, trimmed, description, &problem);
    if (!recipe) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), problem);
    }
    return writeTemplate(*recipe, origin);
}

QVariantMap WorkspaceStore::defineTemplate(const QVariantMap &recipe, const QString &origin)
{
    QJsonObject object = QJsonObject::fromVariantMap(recipe);
    if (object.value(QStringLiteral("id")).toString().isEmpty()) {
        object.insert(QStringLiteral("id"), slugOf(object.value(QStringLiteral("name")).toString()));
    }
    return writeTemplate(object, origin);
}

QString WorkspaceStore::templateText(const QString &templateId) const
{
    for (const Compose::Template &recipe : Compose::templates()) {
        if (recipe.id == templateId) {
            return QString::fromUtf8(QJsonDocument(recipe.recipe).toJson(QJsonDocument::Indented));
        }
    }
    return {};
}

QVariantMap WorkspaceStore::setTemplateText(const QString &templateId, const QString &text)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &parse);
    if (!document.isObject()) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("That isn't valid JSON: %1.").arg(parse.errorString()));
    }
    QJsonObject recipe = document.object();
    if (recipe.value(QStringLiteral("id")).toString() != templateId) {
        return failed(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("Keep the template's id (%1); to make another template, save it under a new name.").arg(templateId));
    }
    return writeTemplate(recipe, m_templateOrigins.value(templateId, QStringLiteral("user")));
}

bool WorkspaceStore::deleteTemplate(const QString &templateId)
{
    if (isBuiltIn(templateId) || !m_templateOrigins.contains(templateId)) {
        return false;
    }
    const bool removed = QFile::remove(QDir(templatesFolder()).filePath(templateId + QStringLiteral(".json")));
    loadTemplates();
    return removed;
}

QVariantMap WorkspaceStore::applyTemplate(const QString &templateId, const QString &chatId)
{
    return runAgentRequest({
        {QStringLiteral("action"), QStringLiteral("compose")},
        {QStringLiteral("template"), templateId},
        {QStringLiteral("slots"), QVariantList{}},
        {QStringLiteral("chatId"), chatId},
        {QStringLiteral("explicit"), true},
        {QStringLiteral("asked"), true},
        {QStringLiteral("origin"), QStringLiteral("template")},
    }, true);
}

// workspace_template: {op: list | apply | save | define | delete, name?, description?, recipe?}
QVariantMap WorkspaceStore::templateForAgent(const QVariantMap &request)
{
    const QString op = request.value(QStringLiteral("op")).toString();
    const QString name = request.value(QStringLiteral("name")).toString().simplified();
    const auto find = [&]() -> QString {
        for (const Compose::Template &recipe : Compose::templates()) {
            if (recipe.id == name || recipe.name.compare(name, Qt::CaseInsensitive) == 0) {
                return recipe.id;
            }
        }
        return {};
    };
    if (op == QStringLiteral("list")) {
        QVariantList list;
        for (const QVariant &item : templates()) {
            QVariantMap entry = item.toMap();
            entry.remove(QStringLiteral("tree"));
            list.append(entry);
        }
        return {{QStringLiteral("ok"), true}, {QStringLiteral("templates"), list}};
    }
    if (op == QStringLiteral("apply")) {
        const QString id = find();
        if (id.isEmpty()) {
            return failed(QStringLiteral("NOT_FOUND"), QStringLiteral("There's no template called “%1”.").arg(name));
        }
        QVariantMap compose = request;
        compose.insert(QStringLiteral("action"), QStringLiteral("compose"));
        compose.insert(QStringLiteral("template"), id);
        compose.insert(QStringLiteral("slots"), QVariantList{});
        return runAgentRequest(compose, true);
    }
    if (op == QStringLiteral("save")) {
        return saveTemplate(name, request.value(QStringLiteral("description")).toString(), QStringLiteral("assistant"));
    }
    if (op == QStringLiteral("define")) {
        QVariantMap recipe = request.value(QStringLiteral("recipe")).toMap();
        if (!name.isEmpty()) {
            recipe.insert(QStringLiteral("name"), name);
        }
        if (!request.value(QStringLiteral("description")).toString().trimmed().isEmpty()) {
            recipe.insert(QStringLiteral("description"), request.value(QStringLiteral("description")));
        }
        return defineTemplate(recipe, QStringLiteral("assistant"));
    }
    if (op == QStringLiteral("delete")) {
        const QString id = find();
        if (id.isEmpty() || !deleteTemplate(id)) {
            return failed(QStringLiteral("NOT_FOUND"), QStringLiteral("There's no saved template called “%1” (built-in templates can't be deleted).").arg(name));
        }
        return {{QStringLiteral("ok"), true}, {QStringLiteral("deleted"), id}};
    }
    return failed(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("op is list, apply, save, define or delete."));
}
