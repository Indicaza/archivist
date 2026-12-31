#include "spending_pricing.h"

#include <QHash>

#include <algorithm>

namespace Spending
{
namespace
{
struct ListPrice
{
    double input;
    double output;
};

// The longest key that `model` starts with ("gpt-5-mini-2025-08-07" is
// priced like "gpt-5-mini").
template<typename Map>
const ListPrice *lookup(const Map &prices, const QString &model)
{
    const QString key = model.trimmed().toLower();
    const ListPrice *best = nullptr;
    qsizetype bestLength = 0;

    for (auto it = prices.cbegin(); it != prices.cend(); ++it) {
        if (key.startsWith(it.key()) && it.key().size() > bestLength) {
            bestLength = it.key().size();
            best = &it.value();
        }
    }

    return best;
}

bool isLocal(const QString &destination)
{
    return destination == QStringLiteral("local");
}
}

Price embeddingPrice(const QString &destination, const QString &model)
{
    Price price;

    if (isLocal(destination)) {
        price.known = true;
        price.free = true;
        price.source = QStringLiteral("on this computer");
        return price;
    }

    // OpenAI embedding list prices, USD per million input tokens.
    static const QHash<QString, ListPrice> prices{
        {QStringLiteral("text-embedding-3-small"), {0.02, 0}},
        {QStringLiteral("text-embedding-3-large"), {0.13, 0}},
        {QStringLiteral("text-embedding-ada-002"), {0.10, 0}},
    };

    if (destination == QStringLiteral("openai")) {
        if (const ListPrice *listed = lookup(prices, model)) {
            price.known = true;
            price.inputPerMillion = listed->input;
            price.source = QStringLiteral("list price");
            return price;
        }
    }

    price.source = QStringLiteral("unknown");
    return price;
}

Price generationPrice(const QString &destination, const QString &model)
{
    Price price;

    if (isLocal(destination)) {
        price.known = true;
        price.free = true;
        price.source = QStringLiteral("on this computer");
        return price;
    }

    // The OpenAI models Archivist offers, USD per million tokens (the same
    // table the librarians always estimated with).
    static const QHash<QString, ListPrice> prices{
        {QStringLiteral("gpt-6.1-terra"), {1.0, 5.0}},
        {QStringLiteral("gpt-6-luna"), {0.10, 0.50}},
        {QStringLiteral("gpt-5"), {1.25, 10.0}},
        {QStringLiteral("gpt-5-mini"), {0.25, 2.0}},
        {QStringLiteral("gpt-5-nano"), {0.05, 0.40}},
        {QStringLiteral("gpt-4.1"), {2.0, 8.0}},
        {QStringLiteral("gpt-4.1-mini"), {0.40, 1.60}},
        {QStringLiteral("gpt-4.1-nano"), {0.10, 0.40}},
        {QStringLiteral("gpt-4o"), {2.50, 10.0}},
        {QStringLiteral("gpt-4o-mini"), {0.15, 0.60}},
    };

    if (destination == QStringLiteral("openai")) {
        if (const ListPrice *listed = lookup(prices, model)) {
            price.known = true;
            price.inputPerMillion = listed->input;
            price.outputPerMillion = listed->output;
            price.source = QStringLiteral("list price");
            return price;
        }
    }

    price.source = QStringLiteral("unknown");
    return price;
}

double costUsd(const Price &price, qint64 inputTokens, qint64 outputTokens)
{
    if (!price.known || price.free) {
        return 0;
    }

    return (static_cast<double>(std::max<qint64>(0, inputTokens)) * price.inputPerMillion
            + static_cast<double>(std::max<qint64>(0, outputTokens)) * price.outputPerMillion)
         / 1000000.0;
}

namespace
{
bool asciiLetter(QChar character)
{
    const char16_t code = character.unicode();
    return (code >= u'a' && code <= u'z') || (code >= u'A' && code <= u'Z');
}

// Walks `text`, calling `step(index, tokensSoFar)` after each character;
// stops when it returns false. Returns the total.
template<typename Step>
qint64 walk(const QString &text, Step step)
{
    qint64 tokens = 0;
    int letters = 0;

    for (qsizetype index = 0; index < text.size(); ++index) {
        const QChar character = text.at(index);

        if (asciiLetter(character)) {
            if (letters % 4 == 0) {
                ++tokens;
            }

            ++letters;
        } else {
            letters = 0;

            if (!character.isSpace() && !character.isLowSurrogate()) {
                ++tokens;
            }
        }

        if (!step(index, tokens)) {
            break;
        }
    }

    return tokens;
}
}

qint64 estimateTokens(const QString &text)
{
    return walk(text, [](qsizetype, qint64) { return true; });
}

QString truncateToTokens(const QString &text, qint64 maxTokens)
{
    if (maxTokens <= 0) {
        return {};
    }

    qsizetype end = text.size();
    walk(text, [&](qsizetype index, qint64 tokens) {
        if (tokens > maxTokens) {
            end = index;
            return false;
        }

        return true;
    });

    // Never split a surrogate pair.
    if (end > 0 && end < text.size() && text.at(end).isLowSurrogate()) {
        --end;
    }

    return text.left(end);
}
}
