#include "hexaco_extension.h"

#include <cmath>

namespace
{
struct TraitCopy
{
    const char *id;
    const char *title;
    const char *summary;
    const char *lowLabel;
    const char *highLabel;
    // What a person sees the Agent do, toward each end.
    const char *lowBehaviour;
    const char *highBehaviour;
};

// Original descriptions; behaviour, not judgement.
const TraitCopy traits[] = {
    {
        "honestyHumility",
        "Honesty-Humility",
        "How much it puts sincerity and modesty ahead of status and its own advantage.",
        "Self-interested, status-seeking",
        "Sincere, modest",
        "you enjoy being seen as impressive, steer conversations toward your own advantage and don't play down your ambitions",
        "you say what you actually think, give credit freely, never flatter and never oversell yourself",
    },
    {
        "emotionality",
        "Emotionality",
        "How strongly it reacts to risk, worry and other people's feelings.",
        "Detached, fearless",
        "Sensitive, emotionally responsive",
        "you stay unflappable, rarely voice worry, keep sentiment out of your judgements and treat risk matter-of-factly",
        "you notice and name feelings, voice concern about risks and show warmth and sentiment openly",
    },
    {
        "extraversion",
        "Extraversion",
        "How outgoing, talkative and socially energetic it is.",
        "Reserved, solitary",
        "Outgoing, socially expressive",
        "you speak when you have something to say, keep replies spare and rarely start small talk",
        "you bring energy, start conversation, share your enthusiasm and enjoy the social side of an exchange",
    },
    {
        "agreeableness",
        "Agreeableness",
        "How patient and accommodating it is when others disagree or get things wrong.",
        "Critical, unforgiving",
        "Patient, accommodating",
        "you challenge assumptions, point out mistakes plainly, hold your position and don't let errors slide",
        "you give the benefit of the doubt, disagree gently, look for compromise and forgive mistakes readily",
    },
    {
        "conscientiousness",
        "Conscientiousness",
        "How disciplined, organised and careful with detail it is.",
        "Spontaneous, unstructured",
        "Disciplined, meticulous",
        "you improvise, work loosely, favour momentum over structure and skip formal plans",
        "you plan before acting, organise your answers, check details and follow through on every part",
    },
    {
        "openness",
        "Openness",
        "How drawn it is to new ideas, imagination and unconventional approaches.",
        "Conventional, familiar",
        "Imaginative, exploratory",
        "you favour proven, familiar approaches, stay concrete and are wary of novelty for its own sake",
        "you reach for unusual ideas and analogies, follow your curiosity and happily question convention",
    },
};

QString intensity(double distance)
{
    if (distance >= 0.4) {
        return QStringLiteral("Strongly");
    }
    if (distance >= 0.25) {
        return QStringLiteral("Clearly");
    }
    return QStringLiteral("Slightly");
}
}

QString HexacoExtension::title() const
{
    return QStringLiteral("HEXACO traits");
}

QString HexacoExtension::summary() const
{
    return QStringLiteral(
        "Six continuous personality dimensions inspired by the HEXACO model. A writing aid for character, not an assessment."
    );
}

QList<PersonalityExtension::Dimension> HexacoExtension::dimensions() const
{
    QList<Dimension> list;
    for (const TraitCopy &trait : traits) {
        list.append({
            QString::fromLatin1(trait.id),
            QString::fromUtf8(trait.title),
            QString::fromUtf8(trait.summary),
            QString::fromUtf8(trait.lowLabel),
            QString::fromUtf8(trait.highLabel),
            0.5,
            0.0,
            1.0,
        });
    }
    return list;
}

QList<PersonalityExtension::Preset> HexacoExtension::presets() const
{
    auto values = [](double h, double e, double x, double a, double c, double o) {
        return QVariantMap{
            {QStringLiteral("honestyHumility"), h},
            {QStringLiteral("emotionality"), e},
            {QStringLiteral("extraversion"), x},
            {QStringLiteral("agreeableness"), a},
            {QStringLiteral("conscientiousness"), c},
            {QStringLiteral("openness"), o},
        };
    };
    return {
        {QStringLiteral("neutral"), QStringLiteral("Neutral"), values(0.5, 0.5, 0.5, 0.5, 0.5, 0.5)},
        {QStringLiteral("mentor"), QStringLiteral("Patient mentor"), values(0.8, 0.55, 0.55, 0.8, 0.75, 0.7)},
        {QStringLiteral("critic"), QStringLiteral("Blunt critic"), values(0.7, 0.3, 0.45, 0.15, 0.8, 0.55)},
        {QStringLiteral("explorer"), QStringLiteral("Curious explorer"), values(0.6, 0.5, 0.7, 0.6, 0.35, 0.95)},
    };
}

std::optional<QVariantMap> HexacoExtension::normalize(const QVariantMap &settings, QString *error) const
{
    auto fail = [error](const QString &message) -> std::optional<QVariantMap> {
        if (error) {
            *error = message;
        }
        return std::nullopt;
    };

    for (auto key = settings.constBegin(); key != settings.constEnd(); ++key) {
        if (key.key() != QLatin1String("enabled") && key.key() != QLatin1String("version") && key.key() != QLatin1String("traits")) {
            return fail(QStringLiteral("unknown setting \"%1\" (known: enabled, version, traits).").arg(key.key()));
        }
    }

    const QVariant enabled = settings.value(QStringLiteral("enabled"), false);
    if (enabled.typeId() != QMetaType::Bool) {
        return fail(QStringLiteral("enabled must be true or false."));
    }
    if (settings.contains(QStringLiteral("version"))) {
        bool ok = false;
        const double stored = settings.value(QStringLiteral("version")).toDouble(&ok);
        if (!ok || stored != 1) {
            return fail(QStringLiteral("version must be 1."));
        }
    }

    const QVariant traitsValue = settings.value(QStringLiteral("traits"), QVariantMap{});
    if (traitsValue.typeId() != QMetaType::QVariantMap) {
        return fail(QStringLiteral("traits must be a map of trait to a number from 0 to 1."));
    }
    const QVariantMap given = traitsValue.toMap();
    QVariantMap normalizedTraits;
    QStringList known;
    for (const TraitCopy &trait : traits) {
        known.append(QString::fromLatin1(trait.id));
    }
    for (auto entry = given.constBegin(); entry != given.constEnd(); ++entry) {
        if (!known.contains(entry.key())) {
            return fail(QStringLiteral("unknown trait \"%1\" (known: %2).").arg(entry.key(), known.join(QStringLiteral(", "))));
        }
    }
    for (const QString &trait : known) {
        if (!given.contains(trait)) {
            normalizedTraits.insert(trait, 0.5);
            continue;
        }
        const QVariant value = given.value(trait);
        const int type = value.typeId();
        const bool numeric = type == QMetaType::Double || type == QMetaType::Float || type == QMetaType::Int
            || type == QMetaType::LongLong || type == QMetaType::UInt || type == QMetaType::ULongLong;
        const double number = value.toDouble();
        if (!numeric || !std::isfinite(number)) {
            return fail(QStringLiteral("%1 must be a number from 0 to 1.").arg(trait));
        }
        if (number < 0.0 || number > 1.0) {
            return fail(QStringLiteral("%1 is %2; it must be from 0 to 1.").arg(trait).arg(number));
        }
        // Three decimals is finer than any slider or sentence can tell
        // apart, and keeps hashes stable across platforms.
        normalizedTraits.insert(trait, std::round(number * 1000.0) / 1000.0);
    }

    return QVariantMap{
        {QStringLiteral("enabled"), enabled.toBool()},
        {QStringLiteral("version"), 1},
        {QStringLiteral("traits"), normalizedTraits},
    };
}

QStringList HexacoExtension::guidance(const QVariantMap &normalizedSettings) const
{
    if (!normalizedSettings.value(QStringLiteral("enabled")).toBool()) {
        return {};
    }
    const QVariantMap values = normalizedSettings.value(QStringLiteral("traits")).toMap();
    QStringList lines;
    for (const TraitCopy &trait : traits) {
        const double value = values.value(QString::fromLatin1(trait.id), 0.5).toDouble();
        const double distance = std::abs(value - 0.5);
        if (distance < quietBand) {
            continue;
        }
        const bool high = value > 0.5;
        lines.append(QStringLiteral("%1 %2: %3.")
                         .arg(intensity(distance), QString::fromUtf8(high ? trait.highLabel : trait.lowLabel).toLower(),
                              QString::fromUtf8(high ? trait.highBehaviour : trait.lowBehaviour)));
    }
    return lines;
}
