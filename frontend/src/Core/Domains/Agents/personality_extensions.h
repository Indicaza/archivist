#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Optional personality modules: structured, continuous settings that refine
// an Agent's personality text (see AGENT_MODEL.md, "Personality extensions").
//
// An Agent stores them under personality.extensions, keyed by extension id:
//
//   personality:
//     text: An eccentric, thoughtful old wizard.
//     extensions:
//       hexaco: {enabled: true, version: 1, traits: {openness: 0.98, ...}}
//
// Each extension is a small built-in class registered in registry(). It
// declares its dimensions (for editors, YAML and the conversation, which
// read catalog() and never hardcode a framework), validates and migrates its
// own settings, and contributes a few lines of behavioural guidance to the
// compiled instructions. The guidance is derived every time from the stored
// settings; it is never written back into the person's text.
//
// Extensions only describe character. Nothing they hold or produce can
// grant a permission, raise a budget or change what the runtime enforces.
//
// Settings for an extension this build doesn't know (another machine's, or
// a newer version of a known one) are kept exactly as they are, so a round
// trip never loses them, and are never interpreted: they add nothing to a
// prompt and run no code.
class PersonalityExtension
{
public:
    struct Dimension
    {
        QString id;
        QString title;
        QString summary;
        QString lowLabel;   // what 0.0 means, in a few words
        QString highLabel;  // what 1.0 means
        double neutral = 0.5;
        double minimum = 0.0;
        double maximum = 1.0;
    };

    struct Preset
    {
        QString id;
        QString title;
        QVariantMap values; // dimension id -> value
    };

    virtual ~PersonalityExtension() = default;

    [[nodiscard]] virtual QString id() const = 0;
    [[nodiscard]] virtual int version() const = 0;
    [[nodiscard]] virtual QString title() const = 0;
    [[nodiscard]] virtual QString summary() const = 0;
    [[nodiscard]] virtual QList<Dimension> dimensions() const = 0;
    [[nodiscard]] virtual QList<Preset> presets() const { return {}; }

    // The settings a newly enabled extension starts from: every dimension
    // neutral, disabled.
    [[nodiscard]] virtual QVariantMap neutralSettings() const;
    // Validates settings (any older version is migrated first) and returns
    // them normalized: {enabled, version, values...}. Out-of-range,
    // non-finite or unknown values are refused with a reason.
    [[nodiscard]] virtual std::optional<QVariantMap> normalize(const QVariantMap &settings, QString *error) const = 0;
    // Guidance lines for the compiled instructions; empty when disabled or
    // when every dimension is close enough to neutral to say nothing.
    [[nodiscard]] virtual QStringList guidance(const QVariantMap &normalizedSettings) const = 0;

    // {id, version, title, summary, dimensions [...], presets [...]}.
    [[nodiscard]] QVariantMap describe() const;
};

namespace PersonalityExtensions
{
// Built-in extensions in the order their guidance is compiled.
[[nodiscard]] const QList<const PersonalityExtension *> &registry();
[[nodiscard]] const PersonalityExtension *find(const QString &id);
// describe() of each registered extension, for editors and the AI.
[[nodiscard]] QVariantList catalog();

// Ids look like "hexaco" or "acme.temperament".
[[nodiscard]] bool isValidId(const QString &id);

// personality.extensions validated: known ones normalized, unknown ones (or
// a newer version of a known one) kept verbatim. nullopt and `error` when a
// known extension's settings are invalid or the map isn't one.
[[nodiscard]] std::optional<QVariantMap> normalize(const QVariant &extensions, QString *error = nullptr);

struct Contribution
{
    QString extensionId;
    QString title;
    QStringList lines;
};
// The guidance of every enabled, known extension, in registry order.
[[nodiscard]] QList<Contribution> contributions(const QVariantMap &normalizedExtensions);
// Ids present in the map that this build can't interpret.
[[nodiscard]] QStringList inertIds(const QVariantMap &extensions);
}
