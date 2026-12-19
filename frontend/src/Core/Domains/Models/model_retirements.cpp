#include "model_retirements.h"

#include <QDate>
#include <QList>
#include <QLocale>
#include <QRegularExpression>

namespace ModelRetirements
{
namespace
{
const QList<Retirement> &table()
{
    static const QList<Retirement> retirements{
        {QStringLiteral("openai"), QStringLiteral("gpt-5"), QStringLiteral("gpt-6.2-sol"), QStringLiteral("2026-12-11")},
        {QStringLiteral("openai"), QStringLiteral("gpt-5-mini"), QStringLiteral("gpt-6.1-terra"), QStringLiteral("2026-12-11")},
        {QStringLiteral("openai"), QStringLiteral("gpt-5-nano"), QStringLiteral("gpt-6-luna"), QStringLiteral("2026-12-11")},
    };
    return retirements;
}
} // namespace

std::optional<Retirement> find(const QString &provider, const QString &modelId)
{
    static const QRegularExpression snapshot(QStringLiteral("^(.+)-\\d{4}-\\d{2}-\\d{2}$"));
    const QString id = modelId.trimmed().toLower();
    const QRegularExpressionMatch dated = snapshot.match(id);
    const QString alias = dated.hasMatch() ? dated.captured(1) : id;

    for (const Retirement &retirement : table()) {
        if (retirement.provider == provider && retirement.modelId == alias) {
            return retirement;
        }
    }
    return std::nullopt;
}

namespace
{
// "OpenAI retired gpt-5-mini on 11 December 2026"
QString retiredClause(const Retirement &retirement)
{
    const QString provider = retirement.provider == QLatin1String("openai") ? QStringLiteral("OpenAI") : retirement.provider;
    const QDate date = QDate::fromString(retirement.retiredOn, Qt::ISODate);
    // English month names whatever the system locale, like the rest of the text.
    const QString when = date.isValid() ? QStringLiteral(" on %1").arg(QLocale::c().toString(date, QStringLiteral("d MMMM yyyy"))) : QString();
    return QStringLiteral("%1 retired %2%3").arg(provider, retirement.modelId, when);
}
} // namespace

QString message(const Retirement &retirement)
{
    return QStringLiteral("%1, so nothing was sent. Choose another model for this agent, such as %2 (its replacement).")
        .arg(retiredClause(retirement), retirement.replacement);
}

QVariantMap toVariant(const QString &provider, const QString &modelId)
{
    const std::optional<Retirement> retirement = find(provider, modelId);
    if (!retirement) {
        return {};
    }
    return {
        {QStringLiteral("retired"), true},
        {QStringLiteral("replacement"), retirement->replacement},
        {QStringLiteral("retiredOn"), retirement->retiredOn},
        {QStringLiteral("message"), message(*retirement)},
        {QStringLiteral("notice"), retiredClause(*retirement) + QStringLiteral(". This agent can't run until you pick another model.")},
    };
}
} // namespace ModelRetirements
