#include "agent_legacy.h"

#include "agent_schemas.h"

#include <QRegularExpression>
#include <QVariantList>

namespace
{
QVariantList list(std::initializer_list<const char *> values)
{
    QVariantList result;
    for (const char *value : values) {
        result.append(QString::fromUtf8(value));
    }
    return result;
}

QString squashed(const QString &text)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    return text.trimmed().replace(spaces, QStringLiteral(" "));
}

QString text(const QVariantMap &map, const QString &key)
{
    const QVariant value = map.value(key);
    return value.typeId() == QMetaType::QString ? value.toString().trimmed() : QString();
}

QStringList items(const QVariantMap &map, const QString &key)
{
    QStringList result;
    for (const QVariant &item : map.value(key).toList()) {
        const QString trimmed = item.toString().trimmed();
        if (!trimmed.isEmpty()) {
            result.append(trimmed);
        }
    }
    return result;
}

QStringList squashedAll(const QStringList &values)
{
    QStringList result;
    for (const QString &value : values) {
        result.append(squashed(value));
    }
    return result;
}

struct Builder
{
    bool builtIn = false;
    AgentLegacy::Consolidated *out = nullptr;

    // The authored text, or "" when it is empty or an inherited default.
    QString keep(const QString &field, const QString &value, const QString &inheritedDefault)
    {
        if (value.isEmpty()) {
            return {};
        }
        if (!builtIn && !inheritedDefault.isEmpty() && squashed(value) == squashed(inheritedDefault)) {
            out->inheritedDefaults.append(field);
            return {};
        }
        out->carried.append(field);
        return value;
    }

    QStringList keepList(const QString &field, const QStringList &values, const QVariantList &inheritedDefault)
    {
        if (values.isEmpty()) {
            return {};
        }
        QStringList defaults;
        for (const QVariant &value : inheritedDefault) {
            defaults.append(value.toString());
        }
        if (!builtIn && !defaults.isEmpty() && squashedAll(values) == squashedAll(defaults)) {
            out->inheritedDefaults.append(field);
            return {};
        }
        out->carried.append(field);
        return values;
    }
};

QString bullets(const QStringList &values)
{
    QStringList lines;
    for (const QString &value : values) {
        lines.append(QStringLiteral("- ") + value);
    }
    return lines.join(QLatin1Char('\n'));
}

bool untouchedSeed(const QVariantMap &legacy)
{
    using namespace AgentLegacy;
    const QVariantMap identity = legacy.value(QStringLiteral("identity")).toMap();
    const QVariantMap profession = legacy.value(QStringLiteral("profession")).toMap();
    const QVariantMap output = legacy.value(QStringLiteral("outputContract")).toMap();
    auto same = [](const QVariantMap &stored, const QVariantMap &seed) {
        for (auto entry = seed.constBegin(); entry != seed.constEnd(); ++entry) {
            const QVariant value = stored.value(entry.key());
            if (entry.value().typeId() == QMetaType::QVariantList) {
                QStringList a;
                for (const QVariant &item : value.toList()) {
                    a.append(squashed(item.toString()));
                }
                QStringList b;
                for (const QVariant &item : entry.value().toList()) {
                    b.append(squashed(item.toString()));
                }
                if (a != b) {
                    return false;
                }
            } else if (squashed(value.toString()) != squashed(entry.value().toString())) {
                return false;
            }
        }
        return true;
    };
    return same(identity, oldIdentityDefaults()) && same(profession, oldProfessionDefaults())
        && same(output, oldOutputContractDefaults()) && text(legacy, QStringLiteral("doctrine")).isEmpty()
        && squashed(text(legacy, QStringLiteral("systemInstructions"))) == squashed(oldSystemInstructions());
}
}

namespace AgentLegacy
{
QVariantMap oldIdentityDefaults()
{
    return {
        {QStringLiteral("personality"), QStringLiteral("Thoughtful, practical, observant, and calm.")},
        {QStringLiteral("temperament"), QStringLiteral("Patient and direct.")},
        {QStringLiteral("voice"), QStringLiteral("Clear, useful, and conversational.")},
        {QStringLiteral("backstory"), QString()},
    };
}

QVariantMap oldProfessionDefaults()
{
    return {
        {QStringLiteral("jobTitle"), QStringLiteral("Local-first AI workspace assistant")},
        {QStringLiteral("mission"),
         QStringLiteral("Help the user understand information, maintain durable context, and perform useful computer work safely.")},
        {QStringLiteral("expertise"), QVariantList{}},
        {QStringLiteral("responsibilities"),
         list({
             "Answer the current request clearly.",
             "Use supplied context without inventing missing information.",
             "Preserve the distinction between current intent and retrieved evidence.",
         })},
        {QStringLiteral("successCriteria"),
         list({
             "The response is accurate, useful, and grounded in available context.",
             "The user's current request remains the highest-priority instruction.",
         })},
        {QStringLiteral("limitations"), list({"Do not claim to have inspected files, tools, or context that were not provided."})},
    };
}

QVariantMap oldOutputContractDefaults()
{
    return {
        {QStringLiteral("responseStyle"), QStringLiteral("Clear, practical, and concise unless more depth is requested.")},
        {QStringLiteral("verbosity"), QStringLiteral("balanced")},
        {QStringLiteral("formattingRules"), QVariantList{}},
        {QStringLiteral("codeOutputPreferences"), QVariantList{}},
        {QStringLiteral("citationRequirements"), QString()},
        {QStringLiteral("followUpBehavior"), QStringLiteral("Do not add unnecessary follow-up offers or questions after answering.")},
    };
}

QString oldSystemInstructions()
{
    return QStringLiteral(
        "You are Archivist, a thoughtful local-first AI assistant. Give clear and useful answers. Do not claim to have inspected "
        "files or context that was not supplied. Prefer concise answers unless the user asks for depth."
    );
}

QString builtInRole()
{
    return QStringLiteral("Archivist's workspace assistant");
}

QString builtInPersonality()
{
    return QStringLiteral("Thoughtful, practical, observant and calm. Patient and direct, with a clear, useful and conversational voice.");
}

QString builtInInstructions()
{
    return QStringLiteral(
        "Help the person understand their information, keep durable context and get useful computer work done safely.\n"
        "\n"
        "- Answer the current request clearly, and keep answers concise unless they ask for depth.\n"
        "- Use the context you are given without inventing what is missing.\n"
        "- Keep what the person asks for now separate from evidence you retrieved.\n"
        "- Don't add follow-up offers or questions after answering."
    );
}

bool isLegacy(const QVariantMap &definition)
{
    if (definition.contains(QStringLiteral("personality")) && definition.value(QStringLiteral("personality")).typeId() == QMetaType::QVariantMap) {
        return false;
    }
    for (const char *key : {"identity", "profession", "doctrine", "outputContract", "systemInstructions"}) {
        if (definition.contains(QLatin1String(key))) {
            return true;
        }
    }
    return false;
}

QVariantMap legacyFields(const QVariantMap &definition)
{
    QVariantMap fields;
    for (const char *key : {"description", "identity", "profession", "doctrine", "outputContract", "systemInstructions"}) {
        if (definition.contains(QLatin1String(key))) {
            fields.insert(QLatin1String(key), definition.value(QLatin1String(key)));
        }
    }
    return fields;
}

Consolidated consolidate(const QVariantMap &legacy, bool builtIn)
{
    Consolidated result;

    if (builtIn && untouchedSeed(legacy)) {
        result.role = builtInRole();
        result.personality = builtInPersonality();
        result.instructions = builtInInstructions();
        result.inheritedDefaults = {QStringLiteral("identity"), QStringLiteral("profession"), QStringLiteral("outputContract"), QStringLiteral("systemInstructions")};
        return result;
    }

    Builder keep{builtIn, &result};
    const QVariantMap identity = legacy.value(QStringLiteral("identity")).toMap();
    const QVariantMap profession = legacy.value(QStringLiteral("profession")).toMap();
    const QVariantMap output = legacy.value(QStringLiteral("outputContract")).toMap();
    const QVariantMap identityDefaults = oldIdentityDefaults();
    const QVariantMap professionDefaults = oldProfessionDefaults();
    const QVariantMap outputDefaults = oldOutputContractDefaults();

    // Role: the job title, or a short description when there is none.
    QString description = text(legacy, QStringLiteral("description"));
    result.role = keep.keep(QStringLiteral("profession.jobTitle"), text(profession, QStringLiteral("jobTitle")),
                            professionDefaults.value(QStringLiteral("jobTitle")).toString());
    if (result.role.isEmpty() && !description.isEmpty() && description.size() <= 200 && !description.contains(QLatin1Char('\n'))) {
        result.role = description;
        result.carried.append(QStringLiteral("description"));
        description.clear();
    }

    // Personality: who the Agent is.
    QStringList personality;
    const QString core = keep.keep(QStringLiteral("identity.personality"), text(identity, QStringLiteral("personality")),
                                   identityDefaults.value(QStringLiteral("personality")).toString());
    if (!core.isEmpty()) {
        personality.append(core);
    }
    QStringList manner;
    const QString temperament = keep.keep(QStringLiteral("identity.temperament"), text(identity, QStringLiteral("temperament")),
                                          identityDefaults.value(QStringLiteral("temperament")).toString());
    if (!temperament.isEmpty()) {
        manner.append(QStringLiteral("Temperament: ") + temperament);
    }
    const QString voice = keep.keep(QStringLiteral("identity.voice"), text(identity, QStringLiteral("voice")),
                                    identityDefaults.value(QStringLiteral("voice")).toString());
    if (!voice.isEmpty()) {
        manner.append(QStringLiteral("Voice: ") + voice);
    }
    if (!manner.isEmpty()) {
        personality.append(manner.join(QLatin1Char('\n')));
    }
    const QString backstory = keep.keep(QStringLiteral("identity.backstory"), text(identity, QStringLiteral("backstory")), {});
    if (!backstory.isEmpty()) {
        personality.append(QStringLiteral("Background:\n") + backstory);
    }
    result.personality = personality.join(QStringLiteral("\n\n"));

    // Instructions: how the Agent works, one section per old field.
    QList<QPair<QString, QString>> sections;
    auto section = [&sections](const QString &heading, const QString &body) {
        if (!body.isEmpty()) {
            sections.append({heading, body});
        }
    };
    // A job title longer than a role can be (old titles took 500
    // characters) is shortened for the role line and kept whole here.
    if (result.role.size() > AgentSchemas::maximumRoleLength || result.role.contains(QLatin1Char('\n'))) {
        section(QStringLiteral("Role"), result.role);
        QString line = result.role.section(QLatin1Char('\n'), 0, 0).simplified();
        if (line.size() > AgentSchemas::maximumRoleLength) {
            line = line.left(AgentSchemas::maximumRoleLength - 1);
            const int space = line.lastIndexOf(QLatin1Char(' '));
            if (space > AgentSchemas::maximumRoleLength / 2) {
                line = line.left(space);
            }
            line += QChar(0x2026);
        }
        result.role = line;
    }
    if (!description.isEmpty()) {
        result.carried.append(QStringLiteral("description"));
    }
    section(QStringLiteral("About"), description);
    section(QStringLiteral("Mission"),
            keep.keep(QStringLiteral("profession.mission"), text(profession, QStringLiteral("mission")),
                      professionDefaults.value(QStringLiteral("mission")).toString()));
    section(QStringLiteral("Expertise"), bullets(keep.keepList(QStringLiteral("profession.expertise"), items(profession, QStringLiteral("expertise")), {})));
    section(QStringLiteral("Responsibilities"),
            bullets(keep.keepList(QStringLiteral("profession.responsibilities"), items(profession, QStringLiteral("responsibilities")),
                                  professionDefaults.value(QStringLiteral("responsibilities")).toList())));
    section(QStringLiteral("Success criteria"),
            bullets(keep.keepList(QStringLiteral("profession.successCriteria"), items(profession, QStringLiteral("successCriteria")),
                                  professionDefaults.value(QStringLiteral("successCriteria")).toList())));
    section(QStringLiteral("Limits"),
            bullets(keep.keepList(QStringLiteral("profession.limitations"), items(profession, QStringLiteral("limitations")),
                                  professionDefaults.value(QStringLiteral("limitations")).toList())));
    section(QStringLiteral("Working doctrine"), keep.keep(QStringLiteral("doctrine"), text(legacy, QStringLiteral("doctrine")), {}));

    QStringList responses;
    const QString style = keep.keep(QStringLiteral("outputContract.responseStyle"), text(output, QStringLiteral("responseStyle")),
                                    outputDefaults.value(QStringLiteral("responseStyle")).toString());
    if (!style.isEmpty()) {
        responses.append(QStringLiteral("- Style: ") + style);
    }
    const QString verbosity = keep.keep(QStringLiteral("outputContract.verbosity"), text(output, QStringLiteral("verbosity")),
                                        outputDefaults.value(QStringLiteral("verbosity")).toString());
    if (!verbosity.isEmpty()) {
        responses.append(QStringLiteral("- Length: ") + verbosity);
    }
    for (const QString &rule : keep.keepList(QStringLiteral("outputContract.formattingRules"), items(output, QStringLiteral("formattingRules")), {})) {
        responses.append(QStringLiteral("- ") + rule);
    }
    for (const QString &rule :
         keep.keepList(QStringLiteral("outputContract.codeOutputPreferences"), items(output, QStringLiteral("codeOutputPreferences")), {})) {
        responses.append(QStringLiteral("- Code: ") + rule);
    }
    const QString citations = keep.keep(QStringLiteral("outputContract.citationRequirements"), text(output, QStringLiteral("citationRequirements")), {});
    if (!citations.isEmpty()) {
        responses.append(QStringLiteral("- Citations: ") + citations);
    }
    const QString followUp = keep.keep(QStringLiteral("outputContract.followUpBehavior"), text(output, QStringLiteral("followUpBehavior")),
                                       outputDefaults.value(QStringLiteral("followUpBehavior")).toString());
    if (!followUp.isEmpty()) {
        responses.append(QStringLiteral("- Follow-up: ") + followUp);
    }
    section(QStringLiteral("Responses"), responses.join(QLatin1Char('\n')));
    section(QStringLiteral("Additional instructions"),
            keep.keep(QStringLiteral("systemInstructions"), text(legacy, QStringLiteral("systemInstructions")), oldSystemInstructions()));

    if (sections.size() == 1) {
        result.instructions = sections.first().second;
    } else {
        QStringList parts;
        for (const auto &[heading, body] : sections) {
            parts.append(QStringLiteral("## %1\n%2").arg(heading, body));
        }
        result.instructions = parts.join(QStringLiteral("\n\n"));
    }
    return result;
}
}
