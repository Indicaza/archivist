#pragma once

#include "personality_extensions.h"

// The HEXACO-inspired personality module (extension id "hexaco", version 1).
//
// Six continuous dimensions from 0.0 to 1.0, neutral at 0.5. It is an
// authoring aid inspired by dimensional personality psychology, not a
// clinical instrument or a measurement of a model: its copy is original, it
// has no questionnaire and no facets, and the endpoints describe behaviour,
// not moral worth.
//
// Settings: {enabled, version: 1, traits: {honestyHumility, emotionality,
// extraversion, agreeableness, conscientiousness, openness}}. A missing
// trait is neutral.
//
// Guidance: a trait within 0.1 of neutral says nothing. Further out it adds
// one line in graded words (slightly, clearly, strongly) describing the
// choices and reactions that show the trait, so a neutral or disabled module
// costs no prompt at all.
class HexacoExtension final : public PersonalityExtension
{
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("hexaco"); }
    [[nodiscard]] int version() const override { return 1; }
    [[nodiscard]] QString title() const override;
    [[nodiscard]] QString summary() const override;
    [[nodiscard]] QList<Dimension> dimensions() const override;
    [[nodiscard]] QList<Preset> presets() const override;
    [[nodiscard]] std::optional<QVariantMap> normalize(const QVariantMap &settings, QString *error) const override;
    [[nodiscard]] QStringList guidance(const QVariantMap &normalizedSettings) const override;

    // Below this distance from neutral a trait adds no guidance.
    static constexpr double quietBand = 0.1;
};
