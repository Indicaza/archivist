#pragma once

#include <QString>
#include <optional>

// List prices of the paid models delegated tasks may use.
//
// Providers don't publish prices through their APIs, and a task never sends
// a paid request at an unknown price, so the prices are kept here with the
// date they were checked. They are used as upper bounds: the input price is
// the dearest standard rate for a prompt token (OpenAI bills writing a
// prompt to its cache above the plain input rate), and cached reads, which
// cost less, are not credited. A bill can only differ upwards for things
// Archivist doesn't ask for (priority processing) or the account opted into
// (regional processing, +10%).
//
// A model that isn't here has no known price. Its catalog entry can carry
// one ("pricing", see TaskPricing); otherwise its tasks wait for a person.
namespace ModelPrices
{
// Micro-USD per million tokens.
struct Price
{
    qint64 input = 0;
    qint64 output = 0;
    // Prompts above this many tokens are billed at the long rates.
    qint64 longContextAbove = 0;
    qint64 longInput = 0;
    qint64 longOutput = 0;
};

inline const QString checkedOn = QStringLiteral("2026-12-23");

// By model id or a dated snapshot of it ("gpt-6-luna-2026-09-01").
// Never by prefix: a new, dearer model must not inherit a cheaper price.
[[nodiscard]] std::optional<Price> find(const QString &provider, const QString &modelId);
}
