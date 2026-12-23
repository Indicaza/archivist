#include "task_pricing.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Models/model_prices.h"

namespace
{
qint64 part(qint64 tokens, qint64 perMillion)
{
    if (tokens <= 0 || perMillion <= 0) {
        return 0;
    }
    // Rounded up: an estimate must not undercount.
    return (tokens * perMillion + 999'999) / 1'000'000;
}
}

namespace TaskPricing
{
std::optional<Price> priceFor(const QString &provider, const QString &model, const QString &modelCachePath)
{
    if (!AIProvider::isPaid(provider)) {
        return Price{};
    }

    const auto definition = ModelCatalogCache::definition(modelCachePath, provider, model);
    const QVariantMap pricing = definition ? definition->value(QStringLiteral("pricing")).toMap() : QVariantMap();
    if (pricing.isEmpty()) {
        const auto listed = ModelPrices::find(provider, model);
        return listed ? std::optional<Price>(Price{listed->input, listed->output, listed->longContextAbove, listed->longInput, listed->longOutput})
                      : std::nullopt;
    }

    bool inputOk = false;
    bool outputOk = false;
    const qint64 input = pricing.value(QStringLiteral("inputMicrosPerMillionTokens")).toLongLong(&inputOk);
    const qint64 output = pricing.value(QStringLiteral("outputMicrosPerMillionTokens")).toLongLong(&outputOk);

    if (!inputOk || !outputOk || input < 0 || output < 0) {
        return std::nullopt;
    }

    return Price{input, output};
}

qint64 cost(const Price &price, qint64 inputTokens, qint64 outputTokens)
{
    const bool longContext = price.longContextAbove > 0 && inputTokens > price.longContextAbove;
    return part(inputTokens, longContext ? price.longInputMicrosPerMillion : price.inputMicrosPerMillion)
        + part(outputTokens, longContext ? price.longOutputMicrosPerMillion : price.outputMicrosPerMillion);
}

qint64 ceiling(const Price &price, qint64 inputTokens, qint64 maxOutputTokens)
{
    return cost(price, inputTokens, maxOutputTokens);
}
}
