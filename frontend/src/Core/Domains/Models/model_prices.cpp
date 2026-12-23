#include "model_prices.h"

#include <QHash>
#include <QRegularExpression>

namespace ModelPrices
{
std::optional<Price> find(const QString &provider, const QString &modelId)
{
    // https://developers.openai.com/api/docs/pricing (standard tier; input
    // is the 30-minute cache-write rate). Update checkedOn with the numbers.
    static const QHash<QString, Price> openai{
        {QStringLiteral("gpt-6.2-sol"), {2'500'000, 10'000'000, 272'000, 5'000'000, 15'000'000}},
        {QStringLiteral("gpt-6.1-terra"), {1'250'000, 5'000'000, 272'000, 2'500'000, 7'500'000}},
        {QStringLiteral("gpt-6-luna"), {125'000, 500'000, 272'000, 250'000, 750'000}},
    };

    if (provider != QStringLiteral("openai")) {
        return std::nullopt;
    }
    static const QRegularExpression snapshot(QStringLiteral("^(.+)-\\d{4}-\\d{2}-\\d{2}$"));
    const QString id = modelId.trimmed().toLower();
    const QRegularExpressionMatch dated = snapshot.match(id);
    const auto price = openai.constFind(dated.hasMatch() ? dated.captured(1) : id);
    return price == openai.constEnd() ? std::nullopt : std::optional<Price>(*price);
}
}
