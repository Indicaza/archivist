#pragma once

#include <QString>

// What background requests cost, from published list prices. An estimate,
// never a bill: providers change prices and round usage their own way.
//
// A destination that stays on this computer ("local") is free. A model or
// destination Archivist has no price for is "unknown": paid unattended work
// with it needs a token limit the person chose (BackgroundSettings).
namespace Spending
{
struct Price
{
    bool known = false;
    bool free = false;          // stays on this computer
    double inputPerMillion = 0; // USD per million input tokens
    double outputPerMillion = 0;
    QString source;             // "list price", "on this computer", "unknown"
};

// The price of an embedding model at `destination` ("openai", "local",
// "<provider>@<host>").
[[nodiscard]] Price embeddingPrice(const QString &destination, const QString &model);
// The price of a generative model (librarians) at `destination`.
[[nodiscard]] Price generationPrice(const QString &destination, const QString &model);

[[nodiscard]] double costUsd(const Price &price, qint64 inputTokens, qint64 outputTokens);

// A conservative token count for text sent to a model: runs of ASCII
// letters count one token per four letters, every other non-space
// character (digits, punctuation, symbols, CJK, emoji) one token each.
// Real tokenizers do better on prose; this errs high on code, data and
// non-Latin text, which is where a chars/4 rule falls badly short.
[[nodiscard]] qint64 estimateTokens(const QString &text);
// The longest prefix of `text` whose estimate stays within `maxTokens`.
[[nodiscard]] QString truncateToTokens(const QString &text, qint64 maxTokens);
}
