#include "agent_schemas.h"

#include "agent_policy.h"
#include "personality_extensions.h"

#include <QRegularExpression>
#include <QHash>

#include <QStringList>
#include <QVariantList>
#include <cmath>
#include <functional>

namespace AgentSchemas
{
bool isNull(const QVariant &value)
{
    return value.typeId() == QMetaType::Nullptr || (value.isValid() && value.isNull() && !isString(value));
}

bool isString(const QVariant &value)
{
    return value.typeId() == QMetaType::QString;
}

bool isNumber(const QVariant &value)
{
    switch (value.typeId()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::Long:
    case QMetaType::ULong:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Float:
    case QMetaType::Double:
        return std::isfinite(value.toDouble());
    default:
        return false;
    }
}
}

using namespace AgentSchemas;

namespace
{
// One field check: returns the normalized value or nullopt.
using FieldCheck = std::function<std::optional<QVariant>(const QVariant &)>;

struct Field
{
    QString key;
    FieldCheck check;
};

bool isMap(const QVariant &value)
{
    return value.typeId() == QMetaType::QVariantMap;
}

bool isList(const QVariant &value)
{
    return value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList;
}

std::optional<QVariant> trimmedString(const QVariant &value, int minimum, int maximum)
{
    if (!isString(value)) {
        return std::nullopt;
    }

    const QString trimmed = value.toString().trimmed();

    if (trimmed.size() < minimum || trimmed.size() > maximum) {
        return std::nullopt;
    }

    return QVariant(trimmed);
}

FieldCheck nullableTrimmedString(int maximum)
{
    return [maximum](const QVariant &value) -> std::optional<QVariant> {
        if (isNull(value)) {
            return QVariant::fromValue(nullptr);
        }

        return trimmedString(value, 0, maximum);
    };
}

FieldCheck requiredString(int minimum, int maximum)
{
    return [minimum, maximum](const QVariant &value) { return trimmedString(value, minimum, maximum); };
}

FieldCheck stringList()
{
    return [](const QVariant &value) -> std::optional<QVariant> {
        if (!isList(value)) {
            return std::nullopt;
        }

        const QVariantList items = value.toList();

        if (items.size() > 100) {
            return std::nullopt;
        }

        QVariantList normalized;

        for (const QVariant &item : items) {
            const auto text = trimmedString(item, 1, 500);

            if (!text) {
                return std::nullopt;
            }

            normalized.append(*text);
        }

        return QVariant(normalized);
    };
}

FieldCheck oneOf(const QStringList &options)
{
    return [options](const QVariant &value) -> std::optional<QVariant> {
        if (!isString(value) || !options.contains(value.toString())) {
            return std::nullopt;
        }

        return value;
    };
}

QVariant numberValue(double number)
{
    if (std::floor(number) == number && std::abs(number) < 9.0e15) {
        return QVariant(static_cast<qlonglong>(number));
    }

    return QVariant(number);
}

FieldCheck number(double minimum, double maximum, bool integer, bool nullable)
{
    return [=](const QVariant &value) -> std::optional<QVariant> {
        if (nullable && isNull(value)) {
            return QVariant::fromValue(nullptr);
        }

        if (!isNumber(value)) {
            return std::nullopt;
        }

        const double number = value.toDouble();

        if ((integer && std::floor(number) != number) || number < minimum || number > maximum) {
            return std::nullopt;
        }

        return numberValue(number);
    };
}

std::optional<QVariantMap> object(const QVariant &value, const QList<Field> &fields, bool partial)
{
    if (!isMap(value)) {
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    QVariantMap output;

    for (const Field &field : fields) {
        const auto found = input.constFind(field.key);

        if (found == input.constEnd() || !found->isValid()) {
            if (partial) {
                continue;
            }

            return std::nullopt;
        }

        const auto checked = field.check(*found);

        if (!checked) {
            return std::nullopt;
        }

        output.insert(field.key, *checked);
    }

    return output;
}

const QList<Field> &identityFields()
{
    static const QList<Field> fields{
        {QStringLiteral("personality"), nullableTrimmedString(2000)},
        {QStringLiteral("temperament"), nullableTrimmedString(2000)},
        {QStringLiteral("voice"), nullableTrimmedString(2000)},
        {QStringLiteral("backstory"), nullableTrimmedString(10000)},
    };
    return fields;
}

const QList<Field> &professionFields()
{
    static const QList<Field> fields{
        {QStringLiteral("jobTitle"), nullableTrimmedString(500)},
        {QStringLiteral("mission"), nullableTrimmedString(10000)},
        {QStringLiteral("expertise"), stringList()},
        {QStringLiteral("responsibilities"), stringList()},
        {QStringLiteral("successCriteria"), stringList()},
        {QStringLiteral("limitations"), stringList()},
    };
    return fields;
}

const QList<Field> &outputContractFields()
{
    static const QList<Field> fields{
        {QStringLiteral("responseStyle"), nullableTrimmedString(5000)},
        {QStringLiteral("verbosity"),
         oneOf({QStringLiteral("concise"), QStringLiteral("balanced"), QStringLiteral("detailed")})},
        {QStringLiteral("formattingRules"), stringList()},
        {QStringLiteral("codeOutputPreferences"), stringList()},
        {QStringLiteral("citationRequirements"), nullableTrimmedString(5000)},
        {QStringLiteral("followUpBehavior"), nullableTrimmedString(5000)},
    };
    return fields;
}

const QList<Field> &generationFields()
{
    static const QList<Field> fields{
        {QStringLiteral("provider"), oneOf({QStringLiteral("openai"), QStringLiteral("local")})},
        {QStringLiteral("model"), requiredString(1, 200)},
        {QStringLiteral("temperature"), number(0, 2, false, true)},
        {QStringLiteral("maxOutputTokens"), number(1, 128000, true, true)},
        {QStringLiteral("topP"), number(0, 1, false, true)},
        {QStringLiteral("frequencyPenalty"), number(-2, 2, false, true)},
        {QStringLiteral("presencePenalty"), number(-2, 2, false, true)},
    };
    return fields;
}

// A present key whose value is null or a valid nested object.
using Normalizer = std::function<std::optional<QVariant>(const QVariant &)>;

Normalizer partialObject(std::optional<QVariantMap> (*schema)(const QVariant &, bool))
{
    return [schema](const QVariant &value) -> std::optional<QVariant> {
        const auto result = schema(value, true);
        return result ? std::optional<QVariant>(QVariant(*result)) : std::nullopt;
    };
}
}

namespace AgentSchemas
{
std::optional<QVariantMap> identity(const QVariant &value, bool partial)
{
    return object(value, identityFields(), partial);
}

std::optional<QVariantMap> profession(const QVariant &value, bool partial)
{
    return object(value, professionFields(), partial);
}

std::optional<QVariantMap> outputContract(const QVariant &value, bool partial)
{
    return object(value, outputContractFields(), partial);
}

std::optional<QVariantMap> generation(const QVariant &value, bool partial)
{
    auto output = object(value, generationFields(), partial);
    // Optional even in a complete object, so settings saved before it read
    // unchanged: the tool profile (AIModelProfiles ids), or null to choose it
    // from the model's name.
    if (output && value.toMap().contains(QStringLiteral("toolProfile"))) {
        const QVariant profile = value.toMap().value(QStringLiteral("toolProfile"));
        if (isNull(profile) || !profile.isValid()) {
            output->insert(QStringLiteral("toolProfile"), QVariant::fromValue(nullptr));
        } else if (const auto checked = oneOf({QStringLiteral("frontier"), QStringLiteral("standard"), QStringLiteral("compact")})(profile)) {
            output->insert(QStringLiteral("toolProfile"), *checked);
        } else {
            return std::nullopt;
        }
    }
    return output;
}

QVariantMap defaultSkills()
{
    return {{QStringLiteral("mode"), QStringLiteral("auto")}, {QStringLiteral("assigned"), QVariantList{}}, {QStringLiteral("pinned"), QVariantMap{}}};
}

std::optional<QVariantMap> skills(const QVariant &value)
{
    if (!value.isValid() || value.isNull()) {
        return defaultSkills();
    }
    // From QML the setting can arrive as a JavaScript object (QJSValue),
    // which converts to a map; text never does.
    if (value.typeId() == QMetaType::QString || !value.canConvert<QVariantMap>()) {
        return std::nullopt;
    }
    static const QRegularExpression name(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    const QVariantMap input = value.toMap();
    QVariantMap output = defaultSkills();
    if (input.contains(QStringLiteral("mode"))) {
        const QString mode = input.value(QStringLiteral("mode")).toString();
        if (mode != QStringLiteral("auto") && mode != QStringLiteral("assigned") && mode != QStringLiteral("off")) {
            return std::nullopt;
        }
        output.insert(QStringLiteral("mode"), mode);
    }
    if (input.contains(QStringLiteral("assigned"))) {
        const QVariant assigned = input.value(QStringLiteral("assigned"));
        if (assigned.typeId() == QMetaType::QString || !assigned.canConvert<QVariantList>()) {
            return std::nullopt;
        }
        QVariantList names;
        for (const QVariant &item : assigned.toList()) {
            const QString text = item.toString().trimmed();
            if (text.size() > 64 || !name.match(text).hasMatch() || names.size() >= 32) {
                return std::nullopt;
            }
            if (!names.contains(text)) {
                names.append(text);
            }
        }
        output.insert(QStringLiteral("assigned"), names);
    }
    if (input.contains(QStringLiteral("pinned"))) {
        if (input.value(QStringLiteral("pinned")).typeId() == QMetaType::QString || !input.value(QStringLiteral("pinned")).canConvert<QVariantMap>()) {
            return std::nullopt;
        }
        QVariantMap pinned;
        const QVariantMap given = input.value(QStringLiteral("pinned")).toMap();
        for (auto it = given.begin(); it != given.end(); ++it) {
            if (!name.match(it.key()).hasMatch() || !hex.match(it.value().toString()).hasMatch()) {
                return std::nullopt;
            }
            pinned.insert(it.key(), it.value().toString());
        }
        output.insert(QStringLiteral("pinned"), pinned);
    }
    return output;
}

std::optional<QVariantMap> context(const QVariant &value)
{
    if (!isMap(value)) {
        return std::nullopt;
    }

    const QVariantMap input = value.toMap();
    const QVariant compilerValue = input.value(QStringLiteral("compiler"));
    const QVariant configValue = input.value(QStringLiteral("config"));

    if (!isMap(compilerValue) || !isMap(configValue)) {
        return std::nullopt;
    }

    const QVariantMap compiler = compilerValue.toMap();
    const auto id = trimmedString(compiler.value(QStringLiteral("id")), 1, 100);
    const auto version = number(1, 9.0e15, true, false)(compiler.value(QStringLiteral("version")));

    if (!id || !version) {
        return std::nullopt;
    }

    return QVariantMap{
        {QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), *id}, {QStringLiteral("version"), *version}}},
        {QStringLiteral("config"), configValue.toMap()},
    };
}

std::optional<QVariantMap> personality(const QVariant &value, QString *error)
{
    auto fail = [error](const QString &message) -> std::optional<QVariantMap> {
        if (error) {
            *error = message;
        }
        return std::nullopt;
    };
    if (isNull(value) || !value.isValid()) {
        return QVariantMap{{QStringLiteral("text"), QString()}, {QStringLiteral("extensions"), QVariantMap{}}};
    }
    // A bare string is the text alone (YAML and the conversation write it so).
    if (isString(value)) {
        const auto text = trimmedString(value, 0, maximumPersonalityLength);
        if (!text) {
            return fail(QStringLiteral("The personality is longer than %1 characters.").arg(maximumPersonalityLength));
        }
        return QVariantMap{{QStringLiteral("text"), *text}, {QStringLiteral("extensions"), QVariantMap{}}};
    }
    if (!isMap(value)) {
        return fail(QStringLiteral("personality must be text or {text, extensions}."));
    }
    const QVariantMap input = value.toMap();
    for (auto key = input.constBegin(); key != input.constEnd(); ++key) {
        if (key.key() != QLatin1String("text") && key.key() != QLatin1String("extensions")) {
            return fail(QStringLiteral("personality has an unknown key \"%1\" (known: text, extensions).").arg(key.key()));
        }
    }
    QString text;
    if (input.contains(QStringLiteral("text")) && !isNull(input.value(QStringLiteral("text")))) {
        const auto checked = trimmedString(input.value(QStringLiteral("text")), 0, maximumPersonalityLength);
        if (!checked) {
            return fail(QStringLiteral("The personality must be text of at most %1 characters.").arg(maximumPersonalityLength));
        }
        text = checked->toString();
    }
    QString reason;
    const auto extensions = PersonalityExtensions::normalize(input.value(QStringLiteral("extensions")), &reason);
    if (!extensions) {
        return fail(reason);
    }
    return QVariantMap{{QStringLiteral("text"), text}, {QStringLiteral("extensions"), *extensions}};
}

std::optional<QVariantMap> agentInput(const QVariantMap &input, QString *error)
{
    auto fail = [error](const QString &message) -> std::optional<QVariantMap> {
        if (error) {
            *error = message;
        }
        return std::nullopt;
    };
    const QList<QPair<QString, Normalizer>> fields{
        {QStringLiteral("name"), requiredString(1, maximumNameLength)},
        {QStringLiteral("role"), nullableTrimmedString(maximumRoleLength)},
        {QStringLiteral("instructions"), nullableTrimmedString(maximumInstructionsLength)},
        {QStringLiteral("generation"), partialObject(&AgentSchemas::generation)},
        {QStringLiteral("context"),
         [](const QVariant &value) -> std::optional<QVariant> {
             const auto result = AgentSchemas::context(value);
             return result ? std::optional<QVariant>(QVariant(*result)) : std::nullopt;
         }},
        {QStringLiteral("policy"),
         [](const QVariant &value) -> std::optional<QVariant> {
             const auto result = AgentPolicy::normalize(value, true);
             return result ? std::optional<QVariant>(QVariant(*result)) : std::nullopt;
         }},
        {QStringLiteral("skills"),
         [](const QVariant &value) -> std::optional<QVariant> {
             const auto result = AgentSchemas::skills(value);
             return result ? std::optional<QVariant>(QVariant(*result)) : std::nullopt;
         }},
    };
    static const QHash<QString, QString> fieldNames{
        {QStringLiteral("name"), QStringLiteral("The name must be 1 to 120 characters.")},
        {QStringLiteral("role"), QStringLiteral("The role must be at most %1 characters.").arg(maximumRoleLength)},
        {QStringLiteral("instructions"), QStringLiteral("The instructions must be at most %1 characters.").arg(maximumInstructionsLength)},
        {QStringLiteral("generation"), QStringLiteral("The model settings aren't valid.")},
        {QStringLiteral("context"), QStringLiteral("The context settings aren't valid.")},
        {QStringLiteral("policy"), QStringLiteral("The permissions and limits aren't valid.")},
        {QStringLiteral("skills"), QStringLiteral("The skills setting isn't valid: mode auto, assigned or off, and skill names of lowercase letters, digits and hyphens.")},
    };

    QVariantMap output;

    for (const auto &[key, normalize] : fields) {
        const auto found = input.constFind(key);

        if (found == input.constEnd() || !found->isValid()) {
            continue;
        }

        const auto normalized = normalize(*found);

        if (!normalized) {
            return fail(fieldNames.value(key));
        }

        output.insert(key, *normalized);
    }

    if (input.contains(QStringLiteral("personality"))) {
        QString reason;
        const auto normalized = personality(input.value(QStringLiteral("personality")), &reason);
        if (!normalized) {
            return fail(reason);
        }
        output.insert(QStringLiteral("personality"), *normalized);
    }

    // Blank text is stored as "", never null: a definition has one way to
    // say "nothing here".
    for (const QString &key : {QStringLiteral("role"), QStringLiteral("instructions")}) {
        if (output.contains(key) && isNull(output.value(key))) {
            output.insert(key, QString());
        }
    }

    return output;
}

std::optional<QVariantMap> duplicateInput(const QVariantMap &input)
{
    QVariantMap output;
    const auto found = input.constFind(QStringLiteral("name"));

    if (found != input.constEnd() && found->isValid()) {
        const auto name = trimmedString(*found, 1, 120);

        if (!name) {
            return std::nullopt;
        }

        output.insert(QStringLiteral("name"), *name);
    }

    return output;
}
}
