#include "agent_portable.h"

#include "agent_legacy.h"
#include "agent_repository.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace
{
const QStringList &portableKeys()
{
    static const QStringList keys{
        QStringLiteral("name"),
        QStringLiteral("role"),
        QStringLiteral("personality"),
        QStringLiteral("instructions"),
        QStringLiteral("generation"),
        QStringLiteral("context"),
        QStringLiteral("policy"),
        QStringLiteral("skills"),
    };
    return keys;
}
}

namespace AgentPortable
{
QVariantMap definition(const QVariantMap &agent)
{
    QVariantMap result;

    for (const QString &key : portableKeys()) {
        if (agent.contains(key)) {
            result.insert(key, agent.value(key));
        }
    }

    return result;
}

QVariantMap canonical(const QVariantMap &stored, bool builtIn)
{
    if (!AgentLegacy::isLegacy(stored)) {
        return definition(stored);
    }
    const AgentLegacy::Consolidated consolidated = AgentLegacy::consolidate(stored, builtIn);
    QVariantMap result = definition(stored);
    result.insert(QStringLiteral("role"), consolidated.role);
    result.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("text"), consolidated.personality}, {QStringLiteral("extensions"), QVariantMap{}}});
    result.insert(QStringLiteral("instructions"), consolidated.instructions);
    return result;
}

QString definitionHash(const QVariantMap &definition)
{
    const QByteArray canonical = QJsonDocument(QJsonObject::fromVariantMap(definition)).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex());
}

QVariantMap exportAgent(CoreDatabase &database, const QString &agentId)
{
    const auto agent = AgentRepository::agentById(database, agentId);

    if (!agent) {
        throw CoreError(QStringLiteral("Agent not found."));
    }

    return {
        {QStringLiteral("format"), format},
        {QStringLiteral("formatVersion"), formatVersion},
        {QStringLiteral("definition"), definition(*agent)},
    };
}

QVariantMap importAgent(CoreDatabase &database, const QVariantMap &document, const QString &modelCachePath)
{
    if (document.value(QStringLiteral("format")).toString() != format) {
        throw CoreError(QStringLiteral("This file is not an Archivist Agent."));
    }

    const int version = document.value(QStringLiteral("formatVersion")).toInt();

    if (version < 1) {
        throw CoreError(QStringLiteral("This Agent file has no format version."));
    }

    if (version > formatVersion) {
        throw CoreError(QStringLiteral("This Agent was exported by a newer Archivist (format %1). Update Archivist to import it.")
                            .arg(version));
    }

    const QVariant body = document.value(QStringLiteral("definition"));

    if (body.typeId() != QMetaType::QVariantMap) {
        throw CoreError(QStringLiteral("This Agent file has no definition."));
    }

    // Format 1 files carry the old behavioural fields: the compatibility
    // adapter folds them into role, personality and instructions, exactly as
    // the database migration does. Only the portable keys are read, and
    // createAgent validates each of them.
    const QVariantMap input = version == 1 ? canonical(body.toMap(), false) : definition(body.toMap());
    return AgentRepository::createAgent(database, input, modelCachePath);
}

void writeFile(const QVariantMap &document, const QString &path)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        throw CoreError(QStringLiteral("Couldn't write %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
    }
    file.write(QJsonDocument(QJsonObject::fromVariantMap(document)).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        throw CoreError(QStringLiteral("Couldn't write %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
    }
}

QVariantMap readFile(const QString &path)
{
    QFile file(path);
    const QString name = QFileInfo(path).fileName();
    if (!file.open(QIODevice::ReadOnly)) {
        throw CoreError(QStringLiteral("Couldn't open %1: %2").arg(name, file.errorString()));
    }
    if (file.size() > maximumFileBytes) {
        throw CoreError(QStringLiteral("%1 is too large to be an exported Agent.").arg(name));
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        throw CoreError(QStringLiteral("%1 isn't an exported Agent (not a JSON object).").arg(name));
    }
    return document.object().toVariantMap();
}
}
