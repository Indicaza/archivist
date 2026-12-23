#pragma once

#include <QString>
#include <QVariantMap>
#include <optional>

// What a model request may cost, before it is sent.
//
// Local models are free. A paid model's price comes from its model catalog
// entry ("pricing": {inputMicrosPerMillionTokens, outputMicrosPerMillionTokens}),
// else from Archivist's dated list prices (Models/model_prices.h); otherwise
// it is unknown. The runner never sends a paid request
// at an unknown price: the task waits for a person instead.
namespace TaskPricing
{
struct Price
{
    qint64 inputMicrosPerMillion = 0;
    qint64 outputMicrosPerMillion = 0;
    // Above this many prompt tokens the long rates apply (0: never).
    qint64 longContextAbove = 0;
    qint64 longInputMicrosPerMillion = 0;
    qint64 longOutputMicrosPerMillion = 0;
};

// `modelCachePath` is ai-model-cache.json.
[[nodiscard]] std::optional<Price> priceFor(const QString &provider, const QString &model, const QString &modelCachePath);
// Micro-USD for these token counts, rounded up.
[[nodiscard]] qint64 cost(const Price &price, qint64 inputTokens, qint64 outputTokens);
// The most a request can cost: its input estimate and the full output cap.
[[nodiscard]] qint64 ceiling(const Price &price, qint64 inputTokens, qint64 maxOutputTokens);
}
