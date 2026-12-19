#include "capability_registry.h"

#include "Core/Domains/Shell/shell_navigation.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace Capabilities
{
namespace
{
QStringList stringList(const QJsonValue &value)
{
    QStringList out;
    if (value.isString()) {
        const QString text = value.toString().trimmed();
        if (!text.isEmpty()) {
            out.append(text);
        }
        return out;
    }
    for (const QJsonValue &item : value.toArray()) {
        const QString text = item.toString().trimmed();
        if (!text.isEmpty()) {
            out.append(text);
        }
    }
    return out;
}

QString text(const QJsonObject &object, const char *key)
{
    return object.value(QLatin1String(key)).toString().trimmed();
}

Action readAction(const QJsonObject &object, const QString &capabilityId)
{
    Action action;
    action.id = text(object, "id");
    action.capabilityId = capabilityId;
    action.title = text(object, "title");
    action.summary = text(object, "summary");
    action.instruction = text(object, "instruction");
    action.target = text(object, "target");
    action.fallback = text(object, "fallback");
    action.preconditions = stringList(object.value(QStringLiteral("requires")));
    action.produces = text(object, "produces");
    action.operation = text(object, "operation");
    action.argument = text(object, "argument");
    action.narration = text(object, "narration");
    action.permission = text(object, "permission");
    action.reversibility = text(object, "reversibility");
    action.sideEffects = text(object, "sideEffects");
    for (const QJsonValue &value : object.value(QStringLiteral("parameters")).toArray()) {
        const QJsonObject item = value.toObject();
        Parameter parameter;
        parameter.name = text(item, "name");
        const QString type = text(item, "type");
        if (!type.isEmpty()) {
            parameter.type = type;
        }
        parameter.values = stringList(item.value(QStringLiteral("values")));
        parameter.summary = text(item, "summary");
        parameter.required = item.value(QStringLiteral("required")).toBool(true);
        action.parameters.append(parameter);
    }
    return action;
}

// "{panel}" placeholders in a string.
QStringList placeholders(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("\\{([a-zA-Z][a-zA-Z0-9_]*)\\}"));
    QStringList out;
    for (auto match = pattern.globalMatch(value); match.hasNext();) {
        out.append(match.next().captured(1));
    }
    return out;
}

// Targets of fields only a person may touch.
bool credentialTarget(const QString &target)
{
    return target.startsWith(QLatin1String("settings.ai."));
}

QStringList validateCapability(const Capability &capability, const QSet<QString> &states)
{
    QStringList errors;
    const QString name = capability.id.isEmpty() ? QStringLiteral("(no id)") : capability.id;
    if (capability.id.isEmpty() || capability.title.isEmpty()) {
        errors.append(QStringLiteral("Capability %1 needs an id and a title.").arg(name));
    }
    QSet<QString> actionIds;
    for (const Action &action : capability.actions) {
        const QString where = QStringLiteral("Action %1 (%2)").arg(action.id.isEmpty() ? QStringLiteral("(no id)") : action.id, name);
        if (action.id.isEmpty() || actionIds.contains(action.id)) {
            errors.append(QStringLiteral("%1 needs an id of its own.").arg(where));
        }
        actionIds.insert(action.id);
        if (action.title.isEmpty() || action.instruction.isEmpty()) {
            errors.append(QStringLiteral("%1 needs a title and an instruction.").arg(where));
        }
        for (const QString &state : action.preconditions) {
            if (!states.contains(state)) {
                errors.append(QStringLiteral("%1 requires unknown state \"%2\".").arg(where, state));
            }
        }
        if (!action.produces.isEmpty() && !states.contains(action.produces)) {
            errors.append(QStringLiteral("%1 produces unknown state \"%2\".").arg(where, action.produces));
        }
        if (!permissions().contains(action.permission)) {
            errors.append(QStringLiteral("%1 has unknown permission \"%2\".").arg(where, action.permission));
        }
        if (!reversibilities().contains(action.reversibility)) {
            errors.append(QStringLiteral("%1 has unknown reversibility \"%2\".").arg(where, action.reversibility));
        }
        if (action.sideEffects.isEmpty()) {
            errors.append(QStringLiteral("%1 must say what it changes (sideEffects).").arg(where));
        }
        if (!action.operation.isEmpty()) {
            if (!operations().contains(action.operation)) {
                errors.append(QStringLiteral("%1 has unknown operation \"%2\".").arg(where, action.operation));
            }
            if (action.permission != QLatin1String("arrange")) {
                errors.append(QStringLiteral("%1 is the person's to do, so it can't have an operation.").arg(where));
            }
            if (action.narration.isEmpty()) {
                errors.append(QStringLiteral("%1 has an operation with nothing to say.").arg(where));
            }
            if (action.operation == QLatin1String("panel") && action.argument.isEmpty()) {
                errors.append(QStringLiteral("%1 opens a panel but doesn't name it.").arg(where));
            }
        }
        // Only the person enters credentials.
        if (credentialTarget(action.target) && action.permission != QLatin1String("person")) {
            errors.append(QStringLiteral("%1 points at a credential control, so it must be the person's.").arg(where));
        }
        if (!action.target.isEmpty() && action.fallback.isEmpty()) {
            errors.append(QStringLiteral("%1 points at %2 but has no fallback.").arg(where, action.target));
        }
        QSet<QString> parameterNames;
        for (const Parameter &parameter : action.parameters) {
            if (parameter.name.isEmpty() || parameterNames.contains(parameter.name)) {
                errors.append(QStringLiteral("%1 has a parameter without a name of its own.").arg(where));
            }
            parameterNames.insert(parameter.name);
            if (parameter.type != QLatin1String("enum") && parameter.type != QLatin1String("string")) {
                errors.append(QStringLiteral("%1 parameter %2 has unknown type \"%3\".").arg(where, parameter.name, parameter.type));
            }
            if (parameter.type == QLatin1String("enum") && allowedValues(parameter).isEmpty()) {
                errors.append(QStringLiteral("%1 parameter %2 allows no values.").arg(where, parameter.name));
            }
        }
        for (const QString &used : placeholders(action.target) + placeholders(action.argument)) {
            if (!parameterNames.contains(used)) {
                errors.append(QStringLiteral("%1 uses {%2}, which isn't a parameter.").arg(where, used));
            }
        }
    }
    return errors;
}

Registry readBuiltIn()
{
    QFile file(QStringLiteral(":/archivist/capabilities/capabilities.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        Registry missing;
        missing.errors.append(QStringLiteral("The built-in capability registry is missing."));
        return missing;
    }
    return parse(file.readAll());
}

QMutex &registryMutex()
{
    static QMutex mutex;
    return mutex;
}

Registry &registryInstance()
{
    static Registry registry = readBuiltIn();
    return registry;
}

QMutex &stateMutex()
{
    static QMutex mutex;
    return mutex;
}

struct StateHolder
{
    QHash<QString, bool> states;
    bool reported = false;
};

StateHolder &stateInstance()
{
    static StateHolder holder;
    return holder;
}
} // namespace

const Capability *Registry::capability(const QString &id) const
{
    for (const Capability &item : capabilities) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

const Action *Registry::action(const QString &id) const
{
    for (const Capability &item : capabilities) {
        for (const Action &action : item.actions) {
            if (action.id == id) {
                return &action;
            }
        }
    }
    return nullptr;
}

const State *Registry::state(const QString &id) const
{
    for (const State &item : states) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

QStringList Registry::stateIds() const
{
    QStringList out;
    for (const State &item : states) {
        out.append(item.id);
    }
    return out;
}

QStringList operations()
{
    return {
        QStringLiteral("home"),
        QStringLiteral("workspace"),
        QStringLiteral("panel"),
        QStringLiteral("split"),
        QStringLiteral("terminal"),
    };
}

QStringList permissions()
{
    return {QStringLiteral("arrange"), QStringLiteral("person")};
}

QStringList reversibilities()
{
    return {QStringLiteral("undoable"), QStringLiteral("persistent")};
}

QStringList resolveValues(const QString &source)
{
    if (source == QLatin1String("shell.panels")) {
        QStringList out;
        for (const Shell::RailItem &item : Shell::railItems()) {
            if (item.isPanel() && !item.placeholder) {
                out.append(item.id);
            }
        }
        return out;
    }
    return {};
}

QStringList allowedValues(const Parameter &parameter)
{
    if (parameter.values.size() == 1 && !resolveValues(parameter.values.first()).isEmpty()) {
        return resolveValues(parameter.values.first());
    }
    return parameter.values;
}

Registry parse(const QByteArray &json)
{
    Registry registry;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        registry.errors.append(QStringLiteral("The capability registry isn't a JSON object: %1").arg(error.errorString()));
        return registry;
    }
    const QJsonObject root = document.object();
    for (const QJsonValue &value : root.value(QStringLiteral("states")).toArray()) {
        const QJsonObject object = value.toObject();
        registry.states.append({text(object, "id"), text(object, "summary"), text(object, "unmet")});
    }
    for (const QJsonValue &value : root.value(QStringLiteral("capabilities")).toArray()) {
        const QJsonObject object = value.toObject();
        Capability capability;
        capability.id = text(object, "id");
        capability.title = text(object, "title");
        capability.summary = text(object, "summary");
        capability.owner = text(object, "owner");
        capability.keywords = stringList(object.value(QStringLiteral("keywords")));
        for (const QJsonValue &action : object.value(QStringLiteral("actions")).toArray()) {
            capability.actions.append(readAction(action.toObject(), capability.id));
        }
        registry.capabilities.append(capability);
    }
    registry.errors.append(validate(registry));
    return registry;
}

QStringList validate(const Registry &registry)
{
    QStringList errors;
    QSet<QString> states;
    for (const State &state : registry.states) {
        if (state.id.isEmpty() || state.unmet.isEmpty()) {
            errors.append(QStringLiteral("State %1 needs an id and an unmet reason.").arg(state.id));
        } else if (states.contains(state.id)) {
            errors.append(QStringLiteral("State %1 is listed twice.").arg(state.id));
        }
        states.insert(state.id);
    }
    QSet<QString> capabilityIds;
    QSet<QString> actionIds;
    for (const Capability &capability : registry.capabilities) {
        if (capabilityIds.contains(capability.id)) {
            errors.append(QStringLiteral("Capability %1 is listed twice.").arg(capability.id));
        }
        capabilityIds.insert(capability.id);
        for (const Action &action : capability.actions) {
            if (actionIds.contains(action.id)) {
                errors.append(QStringLiteral("Action %1 is listed twice.").arg(action.id));
            }
            actionIds.insert(action.id);
        }
        errors.append(validateCapability(capability, states));
    }
    return errors;
}

Registry shared()
{
    QMutexLocker lock(&registryMutex());
    return registryInstance();
}

bool registerCapability(const Capability &capability, QString *error)
{
    QMutexLocker lock(&registryMutex());
    Registry &registry = registryInstance();
    const auto refuse = [error](const QString &why) {
        if (error) {
            *error = why;
        }
        return false;
    };
    if (registry.capability(capability.id)) {
        return refuse(QStringLiteral("Capability %1 is already registered.").arg(capability.id));
    }
    for (const Action &action : capability.actions) {
        if (registry.action(action.id)) {
            return refuse(QStringLiteral("Action %1 is already registered.").arg(action.id));
        }
    }
    Capability added = capability;
    for (Action &action : added.actions) {
        action.capabilityId = added.id;
    }
    QSet<QString> states;
    for (const QString &id : registry.stateIds()) {
        states.insert(id);
    }
    const QStringList problems = validateCapability(added, states);
    if (!problems.isEmpty()) {
        return refuse(problems.join(QLatin1Char(' ')));
    }
    registry.capabilities.append(added);
    return true;
}

std::optional<Action> bind(const Action &action, const QVariantMap &arguments, QString *error)
{
    Action bound = action;
    for (const Parameter &parameter : action.parameters) {
        const QString value = arguments.value(parameter.name).toString().trimmed();
        if (value.isEmpty()) {
            if (parameter.required) {
                if (error) {
                    *error = QStringLiteral("%1 needs %2.").arg(action.id, parameter.name);
                }
                return std::nullopt;
            }
            continue;
        }
        if (parameter.type == QLatin1String("enum") && !allowedValues(parameter).contains(value)) {
            if (error) {
                *error = QStringLiteral("%1's %2 must be one of: %3.").arg(action.id, parameter.name, allowedValues(parameter).join(QStringLiteral(", ")));
            }
            return std::nullopt;
        }
        const QString placeholder = QLatin1Char('{') + parameter.name + QLatin1Char('}');
        bound.target.replace(placeholder, value);
        bound.argument.replace(placeholder, value);
    }
    for (auto it = arguments.cbegin(); it != arguments.cend(); ++it) {
        const bool known = std::any_of(action.parameters.cbegin(), action.parameters.cend(), [&](const Parameter &parameter) {
            return parameter.name == it.key();
        });
        if (!known) {
            if (error) {
                *error = QStringLiteral("%1 has no parameter %2.").arg(action.id, it.key());
            }
            return std::nullopt;
        }
    }
    return bound;
}

QVariantMap toVariant(const Action &action)
{
    QVariantList parameters;
    for (const Parameter &parameter : action.parameters) {
        QVariantMap row{
            {QStringLiteral("name"), parameter.name},
            {QStringLiteral("type"), parameter.type},
            {QStringLiteral("summary"), parameter.summary},
            {QStringLiteral("required"), parameter.required},
        };
        if (parameter.type == QLatin1String("enum")) {
            row.insert(QStringLiteral("values"), allowedValues(parameter));
        }
        parameters.append(row);
    }
    return {
        {QStringLiteral("id"), action.id},
        {QStringLiteral("capability"), action.capabilityId},
        {QStringLiteral("title"), action.title},
        {QStringLiteral("summary"), action.summary},
        {QStringLiteral("instruction"), action.instruction},
        {QStringLiteral("target"), action.target},
        {QStringLiteral("otherWay"), action.fallback},
        {QStringLiteral("requires"), action.preconditions},
        {QStringLiteral("produces"), action.produces},
        {QStringLiteral("parameters"), parameters},
        {QStringLiteral("permission"), action.permission},
        {QStringLiteral("reversibility"), action.reversibility},
        {QStringLiteral("sideEffects"), action.sideEffects},
        {QStringLiteral("modes"), QVariantMap{
            {QStringLiteral("explain"), true},
            {QStringLiteral("guide"), !action.target.isEmpty() || !action.produces.isEmpty()},
            {QStringLiteral("demonstrate"), action.demonstrable()},
            {QStringLiteral("execute"), action.performable()},
        }},
    };
}

QVariantMap toVariant(const Capability &capability)
{
    QVariantList actions;
    for (const Action &action : capability.actions) {
        actions.append(toVariant(action));
    }
    return {
        {QStringLiteral("id"), capability.id},
        {QStringLiteral("title"), capability.title},
        {QStringLiteral("summary"), capability.summary},
        {QStringLiteral("owner"), capability.owner},
        {QStringLiteral("actions"), actions},
    };
}

namespace LiveState
{
void report(const QHash<QString, bool> &states)
{
    QMutexLocker lock(&stateMutex());
    stateInstance().states = states;
    stateInstance().reported = true;
}

QHash<QString, bool> snapshot()
{
    QMutexLocker lock(&stateMutex());
    return stateInstance().states;
}

bool reported()
{
    QMutexLocker lock(&stateMutex());
    return stateInstance().reported;
}

void clear()
{
    QMutexLocker lock(&stateMutex());
    stateInstance() = {};
}
} // namespace LiveState

QStringList unmetRequirements(const Action &action, const QHash<QString, bool> &states)
{
    QStringList out;
    if (states.isEmpty()) {
        return out;
    }
    for (const QString &state : action.preconditions) {
        if (!states.value(state, false)) {
            out.append(state);
        }
    }
    return out;
}
} // namespace Capabilities
