#include "agent_portable.h"

#include "agent_repository.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace
{
const QStringList &portableKeys()
{
    static const QStringList keys{
        QStringLiteral("name"),
        QStringLiteral("description"),
        QStringLiteral("identity"),
        QStringLiteral("profession"),
        QStringLiteral("doctrine"),
        QStringLiteral("outputContract"),
        QStringLiteral("systemInstructions"),
        QStringLiteral("generation"),
        QStringLiteral("context"),
        QStringLiteral("policy"),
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

    // Only the portable keys, and createAgent validates each of them.
    return AgentRepository::createAgent(database, definition(body.toMap()), modelCachePath);
}
}
