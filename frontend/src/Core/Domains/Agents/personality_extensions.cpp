#include "personality_extensions.h"

#include "hexaco_extension.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <cmath>

QVariantMap PersonalityExtension::neutralSettings() const
{
    QVariantMap values;
    for (const Dimension &dimension : dimensions()) {
        values.insert(dimension.id, dimension.neutral);
    }
    return {
        {QStringLiteral("enabled"), false},
        {QStringLiteral("version"), version()},
        {QStringLiteral("traits"), values},
    };
}

QVariantMap PersonalityExtension::describe() const
{
    QVariantList dimensionList;
    for (const Dimension &dimension : dimensions()) {
        dimensionList.append(QVariantMap{
            {QStringLiteral("id"), dimension.id},
            {QStringLiteral("title"), dimension.title},
            {QStringLiteral("summary"), dimension.summary},
            {QStringLiteral("lowLabel"), dimension.lowLabel},
            {QStringLiteral("highLabel"), dimension.highLabel},
            {QStringLiteral("neutral"), dimension.neutral},
            {QStringLiteral("minimum"), dimension.minimum},
            {QStringLiteral("maximum"), dimension.maximum},
        });
    }
    QVariantList presetList;
    for (const Preset &preset : presets()) {
        presetList.append(QVariantMap{
            {QStringLiteral("id"), preset.id},
            {QStringLiteral("title"), preset.title},
            {QStringLiteral("values"), preset.values},
        });
    }
    return {
        {QStringLiteral("id"), id()},
        {QStringLiteral("version"), version()},
        {QStringLiteral("title"), title()},
        {QStringLiteral("summary"), summary()},
        {QStringLiteral("dimensions"), dimensionList},
        {QStringLiteral("presets"), presetList},
    };
}

namespace PersonalityExtensions
{
namespace
{
// Unknown settings are stored, not run; this keeps one from bloating a
// definition.
constexpr int maximumOpaqueBytes = 16 * 1024;

bool fail(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
    return false;
}
}

const QList<const PersonalityExtension *> &registry()
{
    static const HexacoExtension hexaco;
    static const QList<const PersonalityExtension *> extensions{&hexaco};
    return extensions;
}

const PersonalityExtension *find(const QString &id)
{
    for (const PersonalityExtension *extension : registry()) {
        if (extension->id() == id) {
            return extension;
        }
    }
    return nullptr;
}

QVariantList catalog()
{
    QVariantList list;
    for (const PersonalityExtension *extension : registry()) {
        list.append(extension->describe());
    }
    return list;
}

bool isValidId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z0-9]*([.-][a-z0-9]+)*$"));
    return id.size() <= 64 && pattern.match(id).hasMatch();
}

std::optional<QVariantMap> normalize(const QVariant &extensions, QString *error)
{
    if (!extensions.isValid() || extensions.isNull()) {
        return QVariantMap{};
    }
    if (extensions.typeId() != QMetaType::QVariantMap) {
        fail(error, QStringLiteral("personality.extensions must be a map of extension id to settings."));
        return std::nullopt;
    }
    QVariantMap output;
    const QVariantMap input = extensions.toMap();
    for (auto entry = input.constBegin(); entry != input.constEnd(); ++entry) {
        const QString id = entry.key();
        if (!isValidId(id)) {
            fail(error, QStringLiteral("\"%1\" isn't a personality extension id.").arg(id));
            return std::nullopt;
        }
        if (entry.value().typeId() != QMetaType::QVariantMap) {
            fail(error, QStringLiteral("personality.extensions.%1 must be a map.").arg(id));
            return std::nullopt;
        }
        const QVariantMap settings = entry.value().toMap();
        const PersonalityExtension *extension = find(id);
        const int storedVersion = settings.value(QStringLiteral("version"), 1).toInt();
        if (!extension || storedVersion > extension->version()) {
            // Kept verbatim and never interpreted.
            const QByteArray bytes = QJsonDocument(QJsonObject::fromVariantMap(settings)).toJson(QJsonDocument::Compact);
            if (bytes.size() > maximumOpaqueBytes) {
                fail(error, QStringLiteral("personality.extensions.%1 is larger than %2 KB.").arg(id).arg(maximumOpaqueBytes / 1024));
                return std::nullopt;
            }
            output.insert(id, settings);
            continue;
        }
        QString reason;
        const auto normalized = extension->normalize(settings, &reason);
        if (!normalized) {
            fail(error, QStringLiteral("%1: %2").arg(extension->title(), reason));
            return std::nullopt;
        }
        output.insert(id, *normalized);
    }
    return output;
}

QList<Contribution> contributions(const QVariantMap &normalizedExtensions)
{
    QList<Contribution> list;
    for (const PersonalityExtension *extension : registry()) {
        const QVariantMap settings = normalizedExtensions.value(extension->id()).toMap();
        if (settings.isEmpty() || settings.value(QStringLiteral("version"), 1).toInt() > extension->version()) {
            continue;
        }
        const QStringList lines = extension->guidance(settings);
        if (!lines.isEmpty()) {
            list.append({extension->id(), extension->title(), lines});
        }
    }
    return list;
}

QStringList inertIds(const QVariantMap &extensions)
{
    QStringList ids;
    for (auto entry = extensions.constBegin(); entry != extensions.constEnd(); ++entry) {
        const PersonalityExtension *extension = find(entry.key());
        if (!extension || entry.value().toMap().value(QStringLiteral("version"), 1).toInt() > extension->version()) {
            ids.append(entry.key());
        }
    }
    return ids;
}
}
