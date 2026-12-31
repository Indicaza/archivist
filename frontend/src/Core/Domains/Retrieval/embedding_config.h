#pragma once

#include "Core/Domains/Spending/spending_pricing.h"

#include <QUrl>

#include <algorithm>

#include <QString>
#include <QtGlobal>

// Which embedding a vector is. Two vectors are comparable only when every
// field matches, so changing any of them (another model, other dimensions, a
// different way of preparing the input text) makes the index recompute.
namespace Retrieval
{
struct EmbeddingConfig
{
    // Where vectors are made: "openai" (the person's OpenAI connection) or
    // "local" (an OpenAI-compatible /v1/embeddings server on this machine,
    // e.g. llama.cpp or Ollama serving nomic-embed-text). Not part of the
    // identity: the model name and dimensions are.
    QString provider = QStringLiteral("openai");
    QString model = QStringLiteral("text-embedding-3-small");
    int dimensions = 1536;
    // Bump when the text sent for a given content hash changes (truncation,
    // prefixes, normalization). Stored with every vector.
    int inputVersion = 1;
    // Inputs are cut to this many characters (about 6000 tokens), under the
    // model's 8191-token input limit. Chunks are far smaller in practice.
    int maxInputCharacters = 24000;
    // And to this many tokens by a conservative estimate
    // (Spending::estimateTokens), which matters for text with long lines
    // of code, data or non-Latin script, where 24,000 characters can be
    // far more than 8,191 tokens. An input the model still refuses is sent
    // shorter (EmbeddingIndexer), halving this each time.
    int maxInputTokens = 8000;
    // Where the text goes: "openai", "local" (this computer), or
    // "<provider>@<host>" for any other endpoint. Consent is recorded per
    // destination (EmbeddingIndex consents), so pointing the same provider
    // somewhere else never inherits consent.
    QString destination = QStringLiteral("openai");
    // What some models need in front of the text (preprocessingFor): nomic
    // and e5 tell documents from queries by a prefix. Part of the input
    // version, so adding one re-indexes.
    QString documentPrefix;
    QString queryPrefix;

    // Text sent here stays on this computer.
    [[nodiscard]] bool staysOnDevice() const
    {
        return destination == QStringLiteral("local");
    }

    [[nodiscard]] QString key() const
    {
        return QStringLiteral("%1/%2/v%3").arg(model).arg(dimensions).arg(inputVersion);
    }

    bool operator==(const EmbeddingConfig &other) const
    {
        return model == other.model && dimensions == other.dimensions && inputVersion == other.inputVersion;
    }
};

inline const QString localEmbeddingProvider = QStringLiteral("local");

// Documents are indexed, queries are searched with; some models want each
// marked (EmbeddingConfig prefixes).
enum class EmbeddingRole
{
    Document,
    Query,
};

// The preprocessing a model family documents for retrieval, applied to
// `config` (prefixes and the input version they imply). Unknown models get
// none. nomic-embed-text: "search_document: " / "search_query: ";
// e5: "passage: " / "query: "; bge and mxbai: an instruction before queries.
inline void applyPreprocessing(EmbeddingConfig &config)
{
    const QString model = config.model.toLower();
    config.documentPrefix.clear();
    config.queryPrefix.clear();
    if (model.contains(QStringLiteral("nomic-embed"))) {
        config.documentPrefix = QStringLiteral("search_document: ");
        config.queryPrefix = QStringLiteral("search_query: ");
    } else if (model.contains(QStringLiteral("e5-"))) {
        config.documentPrefix = QStringLiteral("passage: ");
        config.queryPrefix = QStringLiteral("query: ");
    } else if (model.contains(QStringLiteral("bge-")) || model.contains(QStringLiteral("mxbai-embed"))) {
        config.queryPrefix = QStringLiteral("Represent this sentence for searching relevant passages: ");
    }
    // Vectors made without the prefix (input version 1) don't match ones
    // made with it: a prefixed model starts at version 2.
    if (!config.documentPrefix.isEmpty() || !config.queryPrefix.isEmpty()) {
        config.inputVersion = std::max(config.inputVersion, 2);
    }
}

// The text a model is sent for `text` in `role`. `shrink` halves the token
// allowance that many times, for an input the model refused as too long.
[[nodiscard]] inline QString embeddingInput(const EmbeddingConfig &config, const QString &text, EmbeddingRole role, int shrink = 0)
{
    const QString prefix = role == EmbeddingRole::Query ? config.queryPrefix : config.documentPrefix;
    const qint64 maxTokens = std::max<qint64>(16, static_cast<qint64>(config.maxInputTokens) >> std::clamp(shrink, 0, 16));
    return Spending::truncateToTokens((prefix + text).left(config.maxInputCharacters), maxTokens);
}

// "local" when `url` is this computer (loopback), else "<provider>@<host>";
// the default OpenAI endpoint is plain "openai".
[[nodiscard]] inline QString destinationFor(const QString &provider, const QString &url)
{
    const QString host = QUrl(url).host().toLower();
    if (host.isEmpty()) {
        return provider == localEmbeddingProvider ? QStringLiteral("local") : provider;
    }
    if (host == QStringLiteral("localhost") || host == QStringLiteral("::1") || host.startsWith(QStringLiteral("127."))) {
        return QStringLiteral("local");
    }
    if (provider == QStringLiteral("openai") && host == QStringLiteral("api.openai.com")) {
        return QStringLiteral("openai");
    }
    return provider + QLatin1Char('@') + host;
}

// The configuration new vectors are made with. OpenAI by default;
// ARCHIVIST_EMBEDDING_PROVIDER=local uses a local server instead
// (ARCHIVIST_LOCAL_EMBEDDING_URL, else the local model server's URL) with
// ARCHIVIST_EMBEDDING_MODEL (default nomic-embed-text-v1.5) and
// ARCHIVIST_EMBEDDING_DIMENSIONS (default 768). Changing any of them
// re-indexes, because vectors carry model, dimensions and input version.
// The person's choice in Settings > Embeddings is used when none of these is
// set (embedding_settings.h).
[[nodiscard]] EmbeddingConfig currentEmbeddingConfig();

// The local embedding server's URL: ARCHIVIST_LOCAL_EMBEDDING_URL, else the
// one chosen in Settings; empty means the local model server.
[[nodiscard]] QString localEmbeddingUrl();

// Source types and scopes. A source is anything with text that can be
// embedded; the scope decides who may retrieve it.
namespace SourceType
{
inline const QString libraryChunk = QStringLiteral("library-chunk");
// Knowledge Store records (Core/Domains/Knowledge): a Wiki page's title
// and body, and one claim's statement.
inline const QString wikiPage = QStringLiteral("wiki-page");
inline const QString wikiClaim = QStringLiteral("wiki-claim");
// Persistent memories (Core/Domains/Memory) formed in a Library's
// conversations; they ride along with the Library's index.
inline const QString memory = QStringLiteral("memory");
}

namespace ScopeType
{
inline const QString library = QStringLiteral("library");
}
}
