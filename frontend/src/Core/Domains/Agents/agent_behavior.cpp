#include "agent_behavior.h"

#include "personality_extensions.h"

#include <cmath>

namespace
{
QString trimmedText(const QVariant &value)
{
    return value.typeId() == QMetaType::QString ? value.toString().trimmed() : QString();
}
}

namespace AgentBehavior
{
int estimateTokens(const QString &text)
{
    if (text.isEmpty()) {
        return 0;
    }
    return std::max(1, static_cast<int>(std::ceil(text.size() / 4.0)));
}

Compiled compile(const QVariantMap &definition)
{
    Compiled compiled;
    const QString name = trimmedText(definition.value(QStringLiteral("name"))).isEmpty()
        ? QStringLiteral("an assistant")
        : trimmedText(definition.value(QStringLiteral("name")));
    const QString role = trimmedText(definition.value(QStringLiteral("role")));
    const QVariant personalityValue = definition.value(QStringLiteral("personality"));
    const QVariantMap personality = personalityValue.typeId() == QMetaType::QVariantMap
        ? personalityValue.toMap()
        : QVariantMap{{QStringLiteral("text"), personalityValue.toString()}};
    const QString personalityText = trimmedText(personality.value(QStringLiteral("text")));
    const QString instructions = trimmedText(definition.value(QStringLiteral("instructions")));
    const auto extensions = PersonalityExtensions::normalize(personality.value(QStringLiteral("extensions")));
    const QVariantMap extensionSettings = extensions.value_or(QVariantMap{});
    compiled.inertExtensions = PersonalityExtensions::inertIds(extensionSettings);

    QString identity = QStringLiteral("You are %1.").arg(name);
    if (!role.isEmpty()) {
        identity += QStringLiteral("\nYour role: %1").arg(role);
    }
    compiled.sections.append({QStringLiteral("identity"), QStringLiteral("Identity and role"), QStringLiteral("authored"), identity, {}});

    if (!personalityText.isEmpty()) {
        compiled.sections.append({QStringLiteral("personality"), QStringLiteral("Personality"), QStringLiteral("authored"), personalityText, {}});
    }

    QStringList tuning;
    QStringList sources;
    for (const PersonalityExtensions::Contribution &contribution : PersonalityExtensions::contributions(extensionSettings)) {
        for (const QString &line : contribution.lines) {
            tuning.append(QStringLiteral("- ") + line);
        }
        sources.append(contribution.extensionId);
    }
    if (!tuning.isEmpty()) {
        if (!personalityText.isEmpty()) {
            tuning.prepend(QStringLiteral("These tendencies refine the personality above. Where it says otherwise, follow the personality."));
        }
        compiled.sections.append({QStringLiteral("tuning"), QStringLiteral("Personality tuning"), QStringLiteral("generated"), tuning.join(QLatin1Char('\n')), sources});
    }

    if (!instructions.isEmpty()) {
        compiled.sections.append({QStringLiteral("instructions"), QStringLiteral("Instructions"), QStringLiteral("authored"), instructions, {}});
    }

    // Character is free; facts about what Archivist did are not. Only said
    // when there is character to keep apart from them.
    if (!personalityText.isEmpty() || !tuning.isEmpty()) {
        compiled.sections.append({
            QStringLiteral("integrity"),
            QStringLiteral("Character and integrity"),
            QStringLiteral("runtime"),
            QStringLiteral("Stay in character in how you speak and what you choose. Your character never changes how you report tools, actions, "
                           "spending, errors, permissions or evidence: report those truthfully, even when the character would not."),
            {},
        });
    }

    QStringList parts;
    for (const Section &section : std::as_const(compiled.sections)) {
        if (section.id == QLatin1String("identity")) {
            parts.append(section.text);
        } else {
            parts.append(QStringLiteral("## %1\n%2").arg(section.title, section.text));
        }
    }
    compiled.text = parts.join(QStringLiteral("\n\n"));
    compiled.estimatedTokens = estimateTokens(compiled.text);
    return compiled;
}

QVariantMap preview(const QVariantMap &definition)
{
    const Compiled compiled = compile(definition);
    QVariantList sections;
    for (const Section &section : compiled.sections) {
        sections.append(QVariantMap{
            {QStringLiteral("id"), section.id},
            {QStringLiteral("title"), section.title},
            {QStringLiteral("origin"), section.origin},
            {QStringLiteral("text"), section.text},
            {QStringLiteral("sources"), section.sources},
            {QStringLiteral("estimatedTokens"), estimateTokens(section.text)},
        });
    }
    return {
        {QStringLiteral("sections"), sections},
        {QStringLiteral("text"), compiled.text},
        {QStringLiteral("estimatedTokens"), compiled.estimatedTokens},
        {QStringLiteral("inertExtensions"), compiled.inertExtensions},
    };
}
}
