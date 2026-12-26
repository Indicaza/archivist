#include "agent_commands.h"

#include "agent_defaults.h"
#include "agent_policy.h"
#include "agent_portable.h"
#include "agent_schemas.h"
#include "context_compiler_catalog.h"
#include "Core/core_error.h"
#include "personality_extensions.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace
{
using AgentCommands::Result;

Result refuse(const QString &code, const QString &message)
{
    Result result;
    result.code = code;
    result.message = message;
    return result;
}

QByteArray json(const QVariant &value)
{
    return QJsonDocument::fromVariant(QVariantList{value}).toJson(QJsonDocument::Compact);
}

const QStringList &generationFields()
{
    static const QStringList fields{
        QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("temperature"), QStringLiteral("maxOutputTokens"), QStringLiteral("topP"),
    };
    return fields;
}

const QStringList &policyFields()
{
    static const QStringList fields{
        QStringLiteral("permissions"),     QStringLiteral("approvalRequired"),   QStringLiteral("taskBudgetMicros"),
        QStringLiteral("maxAttempts"),     QStringLiteral("maxDelegationDepth"), QStringLiteral("maxDelegatedTasks"),
    };
    return fields;
}

QString fieldTitle(const QString &field)
{
    static const QHash<QString, QString> titles{
        {QStringLiteral("name"), QStringLiteral("name")},
        {QStringLiteral("role"), QStringLiteral("role")},
        {QStringLiteral("personality"), QStringLiteral("personality")},
        {QStringLiteral("instructions"), QStringLiteral("instructions")},
        {QStringLiteral("provider"), QStringLiteral("provider")},
        {QStringLiteral("model"), QStringLiteral("model")},
        {QStringLiteral("temperature"), QStringLiteral("temperature")},
        {QStringLiteral("maxOutputTokens"), QStringLiteral("response length")},
        {QStringLiteral("topP"), QStringLiteral("top-p")},
        {QStringLiteral("permissions"), QStringLiteral("permissions")},
        {QStringLiteral("approvalRequired"), QStringLiteral("approvals")},
        {QStringLiteral("taskBudgetMicros"), QStringLiteral("spending limit")},
        {QStringLiteral("maxAttempts"), QStringLiteral("attempts")},
        {QStringLiteral("maxDelegationDepth"), QStringLiteral("delegation depth")},
        {QStringLiteral("maxDelegatedTasks"), QStringLiteral("delegated tasks")},
        {QStringLiteral("context"), QStringLiteral("context settings")},
        {QStringLiteral("skills"), QStringLiteral("skills")},
    };
    return titles.value(field, field);
}

QVariantMap extensionSettings(const QVariantMap &definition, const PersonalityExtension &extension)
{
    const QVariantMap stored = definition.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")).toMap().value(extension.id()).toMap();
    return stored.isEmpty() ? extension.neutralSettings() : stored;
}

QVariantMap withExtension(QVariantMap definition, const QString &id, const QVariantMap &settings)
{
    QVariantMap personality = definition.value(QStringLiteral("personality")).toMap();
    QVariantMap extensions = personality.value(QStringLiteral("extensions")).toMap();
    extensions.insert(id, settings);
    personality.insert(QStringLiteral("extensions"), extensions);
    definition.insert(QStringLiteral("personality"), personality);
    return definition;
}

Result finish(const QVariantMap &before, const QVariantMap &candidate, const QString &summary)
{
    Result normalized = AgentCommands::normalizeDefinition(candidate);
    if (!normalized.ok) {
        return normalized;
    }
    const QStringList touched = AgentCommands::changedPaths(before, normalized.definition);
    if (touched.isEmpty()) {
        Result same = refuse(QStringLiteral("NO_CHANGE"), QStringLiteral("That's already the value."));
        same.definition = before;
        return same;
    }
    normalized.summary = summary;
    normalized.touched = touched;
    return normalized;
}

Result setField(const QVariantMap &definition, const QString &field, const QVariant &value)
{
    QVariantMap next = definition;
    if (field == QLatin1String("name") || field == QLatin1String("role") || field == QLatin1String("instructions")) {
        if (value.isValid() && !value.isNull() && value.typeId() != QMetaType::QString) {
            return refuse(QStringLiteral("INVALID_VALUE"), QStringLiteral("The %1 must be text.").arg(fieldTitle(field)));
        }
        next.insert(field, value.toString());
    } else if (field == QLatin1String("personality")) {
        // Text alone: extensions are kept as they are.
        if (value.typeId() != QMetaType::QString && !(value.isValid() && value.isNull())) {
            return refuse(QStringLiteral("INVALID_VALUE"), QStringLiteral("The personality must be text."));
        }
        QVariantMap personality = definition.value(QStringLiteral("personality")).toMap();
        personality.insert(QStringLiteral("text"), value.toString());
        next.insert(QStringLiteral("personality"), personality);
    } else if (generationFields().contains(field)) {
        QVariantMap generation = definition.value(QStringLiteral("generation")).toMap();
        generation.insert(field, value.isValid() ? value : QVariant::fromValue(nullptr));
        next.insert(QStringLiteral("generation"), generation);
    } else if (policyFields().contains(field)) {
        QVariantMap policy = definition.value(QStringLiteral("policy")).toMap();
        policy.insert(field, value);
        next.insert(QStringLiteral("policy"), policy);
    } else if (field == QLatin1String("context")) {
        next.insert(QStringLiteral("context"), value);
    } else if (field == QLatin1String("skills")) {
        next.insert(QStringLiteral("skills"), value);
    } else {
        return refuse(QStringLiteral("INVALID_COMMAND"), QStringLiteral("\"%1\" isn't a field an Agent has.").arg(field));
    }
    return finish(definition, next, QStringLiteral("Changed %1").arg(fieldTitle(field)));
}

const PersonalityExtension *extensionFor(const QVariantMap &command, Result *refusal)
{
    const QString id = command.value(QStringLiteral("extension")).toString();
    const PersonalityExtension *extension = PersonalityExtensions::find(id);
    if (!extension) {
        *refusal = refuse(QStringLiteral("NOT_FOUND"), QStringLiteral("\"%1\" isn't an installed personality extension.").arg(id));
    }
    return extension;
}
}

namespace AgentCommands
{
QVariantMap blankDefinition(const QString &name)
{
    return {
        {QStringLiteral("name"), name.trimmed().isEmpty() ? QStringLiteral("New agent") : name.trimmed()},
        {QStringLiteral("role"), QString()},
        {QStringLiteral("personality"), QVariantMap{{QStringLiteral("text"), QString()}, {QStringLiteral("extensions"), QVariantMap{}}}},
        {QStringLiteral("instructions"), QString()},
        {QStringLiteral("generation"), AgentDefaults::generation()},
        {QStringLiteral("context"), AgentDefaults::context()},
        {QStringLiteral("policy"), AgentPolicy::defaults()},
        {QStringLiteral("skills"), AgentSchemas::defaultSkills()},
    };
}

Result normalizeDefinition(const QVariantMap &definition)
{
    QString reason;
    const auto normalized = AgentSchemas::agentInput(AgentPortable::definition(definition), &reason);
    if (!normalized) {
        return refuse(QStringLiteral("INVALID_VALUE"), reason.isEmpty() ? QStringLiteral("That isn't a valid Agent definition.") : reason);
    }
    if (!normalized->contains(QStringLiteral("name"))) {
        return refuse(QStringLiteral("INVALID_VALUE"), QStringLiteral("An Agent needs a name."));
    }
    // Every part present, so drafts always have the same shape.
    QVariantMap complete = blankDefinition(normalized->value(QStringLiteral("name")).toString());
    for (auto entry = normalized->constBegin(); entry != normalized->constEnd(); ++entry) {
        complete.insert(entry.key(), entry.value());
    }
    QString policyReason;
    const auto policy = AgentPolicy::merged(AgentPolicy::defaults(), complete.value(QStringLiteral("policy")).toMap(), &policyReason);
    if (!policy) {
        return refuse(QStringLiteral("INVALID_VALUE"), policyReason);
    }
    complete.insert(QStringLiteral("policy"), *policy);
    QVariantMap generation = AgentDefaults::generation();
    const QVariantMap given = complete.value(QStringLiteral("generation")).toMap();
    for (auto entry = given.constBegin(); entry != given.constEnd(); ++entry) {
        generation.insert(entry.key(), entry.value());
    }
    complete.insert(QStringLiteral("generation"), generation);
    // The context settings are checked here too, so an editor learns of a
    // bad value when it is made, not when the Agent is saved.
    const QVariantMap context = complete.value(QStringLiteral("context")).toMap();
    try {
        ContextCompilerCatalog::validateConfig(context.value(QStringLiteral("compiler")).toMap().value(QStringLiteral("id")).toString(),
                                               context.value(QStringLiteral("compiler")).toMap().value(QStringLiteral("version")).toInt(),
                                               context.value(QStringLiteral("config")).toMap());
    } catch (const CoreError &error) {
        return refuse(QStringLiteral("INVALID_VALUE"), error.message());
    }
    Result result;
    result.ok = true;
    result.definition = complete;
    return result;
}

bool isSensitive(const QVariantMap &command)
{
    const QString op = command.value(QStringLiteral("op")).toString();
    if (op == QLatin1String("definition.replace")) {
        return true;
    }
    // Skills too: assigning one is what lets someone else's skill text reach
    // the model, so it stays with the person, like permissions.
    const QString field = command.value(QStringLiteral("field")).toString();
    return op == QLatin1String("agent.set") && (policyFields().contains(field) || field == QLatin1String("skills"));
}

Result apply(const QVariantMap &definition, const QVariantMap &command)
{
    const QString op = command.value(QStringLiteral("op")).toString();

    if (op == QLatin1String("agent.set")) {
        return setField(definition, command.value(QStringLiteral("field")).toString(), command.value(QStringLiteral("value")));
    }

    if (op == QLatin1String("definition.replace")) {
        const QVariant replacement = command.value(QStringLiteral("definition"));
        if (replacement.typeId() != QMetaType::QVariantMap) {
            return refuse(QStringLiteral("INVALID_COMMAND"), QStringLiteral("definition.replace needs the whole definition."));
        }
        return finish(definition, AgentPortable::definition(replacement.toMap()), command.value(QStringLiteral("summary"), QStringLiteral("Replaced the definition")).toString());
    }

    // One context setting at a time: the rest of the configuration stays
    // as it is (a recall scope never resets the budgets). `compiler`
    // switches the compiler, at its newest version; `settings` sets keys,
    // and a null value removes one so the compiler's default applies.
    if (op == QLatin1String("context.set")) {
        QVariantMap context = definition.value(QStringLiteral("context")).toMap();
        if (context.isEmpty()) {
            context = AgentDefaults::context();
        }
        QVariantMap compiler = context.value(QStringLiteral("compiler")).toMap();
        const QString switchTo = command.value(QStringLiteral("compiler")).toString();
        if (!switchTo.isEmpty() && switchTo != compiler.value(QStringLiteral("id")).toString()) {
            const int version = ContextCompilerCatalog::latestVersion(switchTo);
            if (version == 0) {
                return refuse(QStringLiteral("NOT_FOUND"), QStringLiteral("\"%1\" isn't a context compiler.").arg(switchTo));
            }
            compiler = QVariantMap{{QStringLiteral("id"), switchTo}, {QStringLiteral("version"), version}};
        }
        const QVariant settings = command.value(QStringLiteral("settings"));
        if (settings.isValid() && !settings.isNull() && settings.typeId() != QMetaType::QVariantMap) {
            return refuse(QStringLiteral("INVALID_VALUE"), QStringLiteral("settings must be a block of keys."));
        }
        QVariantMap config = context.value(QStringLiteral("config")).toMap();
        const QVariantMap changes = settings.toMap();
        for (auto entry = changes.constBegin(); entry != changes.constEnd(); ++entry) {
            if (!entry.value().isValid() || entry.value().isNull()) {
                config.remove(entry.key());
            } else {
                config.insert(entry.key(), entry.value());
            }
        }
        context.insert(QStringLiteral("compiler"), compiler);
        context.insert(QStringLiteral("config"), config);
        QVariantMap next = definition;
        next.insert(QStringLiteral("context"), context);
        return finish(definition, next, QStringLiteral("Changed context settings"));
    }

    Result refusal;
    if (op == QLatin1String("extension.enable")) {
        const PersonalityExtension *extension = extensionFor(command, &refusal);
        if (!extension) {
            return refusal;
        }
        const QVariant enabled = command.value(QStringLiteral("enabled"));
        if (enabled.typeId() != QMetaType::Bool) {
            return refuse(QStringLiteral("INVALID_VALUE"), QStringLiteral("enabled must be true or false."));
        }
        QVariantMap settings = extensionSettings(definition, *extension);
        settings.insert(QStringLiteral("enabled"), enabled.toBool());
        return finish(definition, withExtension(definition, extension->id(), settings),
                      QStringLiteral("%1 %2").arg(enabled.toBool() ? QStringLiteral("Turned on") : QStringLiteral("Turned off"), extension->title()));
    }

    if (op == QLatin1String("trait.set") || op == QLatin1String("trait.reset") || op == QLatin1String("preset.apply")) {
        const PersonalityExtension *extension = extensionFor(command, &refusal);
        if (!extension) {
            return refusal;
        }
        QVariantMap settings = extensionSettings(definition, *extension);
        QVariantMap values = settings.value(QStringLiteral("traits")).toMap();
        QString summary;

        if (op == QLatin1String("trait.set")) {
            const QString trait = command.value(QStringLiteral("trait")).toString();
            const PersonalityExtension::Dimension *dimension = nullptr;
            const QList<PersonalityExtension::Dimension> dimensions = extension->dimensions();
            for (const PersonalityExtension::Dimension &candidate : dimensions) {
                if (candidate.id == trait) {
                    dimension = &candidate;
                }
            }
            if (!dimension) {
                return refuse(QStringLiteral("NOT_FOUND"), QStringLiteral("%1 has no trait \"%2\".").arg(extension->title(), trait));
            }
            const QVariant value = command.value(QStringLiteral("value"));
            values.insert(trait, value.isValid() && !value.isNull() ? value : QVariant(dimension->neutral));
            summary = value.isValid() && !value.isNull() ? QStringLiteral("Set %1").arg(dimension->title) : QStringLiteral("Reset %1").arg(dimension->title);
        } else if (op == QLatin1String("trait.reset")) {
            values = extension->neutralSettings().value(QStringLiteral("traits")).toMap();
            summary = QStringLiteral("Reset %1").arg(extension->title());
        } else {
            const QString presetId = command.value(QStringLiteral("preset")).toString();
            bool found = false;
            for (const PersonalityExtension::Preset &preset : extension->presets()) {
                if (preset.id == presetId) {
                    values = preset.values;
                    summary = QStringLiteral("Applied %1").arg(preset.title);
                    found = true;
                }
            }
            if (!found) {
                return refuse(QStringLiteral("NOT_FOUND"), QStringLiteral("%1 has no preset \"%2\".").arg(extension->title(), presetId));
            }
        }
        settings.insert(QStringLiteral("traits"), values);
        // Tuning a trait turns the module on: a slider that does nothing
        // would be a lie.
        if (op != QLatin1String("trait.reset")) {
            settings.insert(QStringLiteral("enabled"), true);
        }
        return finish(definition, withExtension(definition, extension->id(), settings), summary);
    }

    return refuse(QStringLiteral("INVALID_COMMAND"), QStringLiteral("\"%1\" isn't an Agent command.").arg(op));
}

Result applyAll(const QVariantMap &definition, const QVariantList &commands)
{
    if (commands.isEmpty()) {
        return refuse(QStringLiteral("INVALID_COMMAND"), QStringLiteral("Nothing to change."));
    }
    QVariantMap current = definition;
    QStringList summaries;
    QStringList touched;
    for (int index = 0; index < commands.size(); ++index) {
        Result step = apply(current, commands.at(index).toMap());
        if (!step.ok && step.code == QLatin1String("NO_CHANGE") && commands.size() > 1) {
            continue;
        }
        if (!step.ok) {
            if (commands.size() > 1) {
                step.message = QStringLiteral("Change %1 of %2: %3").arg(index + 1).arg(commands.size()).arg(step.message);
            }
            step.definition = definition;
            return step;
        }
        current = step.definition;
        summaries.append(step.summary);
        for (const QString &path : std::as_const(step.touched)) {
            if (!touched.contains(path)) {
                touched.append(path);
            }
        }
    }
    if (touched.isEmpty()) {
        Result same = refuse(QStringLiteral("NO_CHANGE"), QStringLiteral("Nothing changed."));
        same.definition = definition;
        return same;
    }
    Result result;
    result.ok = true;
    result.definition = current;
    result.touched = touched;
    result.summary = summaries.size() == 1 ? summaries.first() : summaries.join(QStringLiteral("; "));
    return result;
}

QStringList changedPaths(const QVariantMap &before, const QVariantMap &after)
{
    QStringList paths;
    for (const QString &key : {QStringLiteral("name"), QStringLiteral("role")}) {
        if (json(before.value(key)) != json(after.value(key))) {
            paths.append(key);
        }
    }
    const QVariantMap personalityBefore = before.value(QStringLiteral("personality")).toMap();
    const QVariantMap personalityAfter = after.value(QStringLiteral("personality")).toMap();
    if (json(personalityBefore.value(QStringLiteral("text"))) != json(personalityAfter.value(QStringLiteral("text")))) {
        paths.append(QStringLiteral("personality.text"));
    }
    const QVariantMap extensionsBefore = personalityBefore.value(QStringLiteral("extensions")).toMap();
    const QVariantMap extensionsAfter = personalityAfter.value(QStringLiteral("extensions")).toMap();
    QStringList ids = extensionsBefore.keys() + extensionsAfter.keys();
    ids.removeDuplicates();
    ids.sort();
    for (const QString &id : ids) {
        if (json(extensionsBefore.value(id)) != json(extensionsAfter.value(id))) {
            paths.append(QStringLiteral("personality.extensions.") + id);
        }
    }
    if (json(before.value(QStringLiteral("instructions"))) != json(after.value(QStringLiteral("instructions")))) {
        paths.append(QStringLiteral("instructions"));
    }
    for (const QString &group : {QStringLiteral("generation"), QStringLiteral("policy")}) {
        const QVariantMap a = before.value(group).toMap();
        const QVariantMap b = after.value(group).toMap();
        QStringList keys = a.keys() + b.keys();
        keys.removeDuplicates();
        keys.sort();
        for (const QString &key : keys) {
            if (json(a.value(key)) != json(b.value(key))) {
                paths.append(group + QLatin1Char('.') + key);
            }
        }
    }
    for (const QString &key : {QStringLiteral("context"), QStringLiteral("skills")}) {
        if (json(before.value(key)) != json(after.value(key))) {
            paths.append(key);
        }
    }
    return paths;
}

QVariantList catalog()
{
    return {
        QVariantMap{
            {QStringLiteral("op"), QStringLiteral("agent.set")},
            {QStringLiteral("summary"), QStringLiteral("Set one field. value is the whole new text or value.")},
            {QStringLiteral("fields"), QStringList{QStringLiteral("field"), QStringLiteral("value")}},
            {QStringLiteral("values"),
             QStringList{QStringLiteral("name"), QStringLiteral("role"), QStringLiteral("personality"), QStringLiteral("instructions"),
                         QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("temperature"), QStringLiteral("maxOutputTokens"),
                         QStringLiteral("topP")}},
        },
        QVariantMap{
            {QStringLiteral("op"), QStringLiteral("extension.enable")},
            {QStringLiteral("summary"), QStringLiteral("Turn a personality extension on or off; its values are kept.")},
            {QStringLiteral("fields"), QStringList{QStringLiteral("extension"), QStringLiteral("enabled")}},
        },
        QVariantMap{
            {QStringLiteral("op"), QStringLiteral("trait.set")},
            {QStringLiteral("summary"), QStringLiteral("Set one dimension of an extension (0 to 1, neutral 0.5; null resets it). Turns the extension on.")},
            {QStringLiteral("fields"), QStringList{QStringLiteral("extension"), QStringLiteral("trait"), QStringLiteral("value")}},
        },
        QVariantMap{
            {QStringLiteral("op"), QStringLiteral("trait.reset")},
            {QStringLiteral("summary"), QStringLiteral("Every dimension of an extension back to neutral.")},
            {QStringLiteral("fields"), QStringList{QStringLiteral("extension")}},
        },
        QVariantMap{
            {QStringLiteral("op"), QStringLiteral("preset.apply")},
            {QStringLiteral("summary"), QStringLiteral("Set an extension's dimensions from one of its presets.")},
            {QStringLiteral("fields"), QStringList{QStringLiteral("extension"), QStringLiteral("preset")}},
        },
    };
}
}
