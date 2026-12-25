#pragma once

#include <QUrl>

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
    // Where the text goes: "openai", "local" (this computer), or
    // "<provider>@<host>" for any other endpoint. Consent is recorded per
    // destination (EmbeddingIndex consents), so pointing the same provider
    // somewhere else never inherits consent.
    QString destination = QStringLiteral("openai");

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

// The configuration new vectors are made with. OpenAI by default;
// ARCHIVIST_EMBEDDING_PROVIDER=local uses a local server instead
// (ARCHIVIST_LOCAL_EMBEDDING_URL, else the local model server's URL) with
// ARCHIVIST_EMBEDDING_MODEL (default nomic-embed-text-v1.5) and
// ARCHIVIST_EMBEDDING_DIMENSIONS (default 768). Changing any of them
// re-indexes, because vectors carry model, dimensions and input version.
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

[[nodiscard]] inline EmbeddingConfig currentEmbeddingConfig()
{
    EmbeddingConfig config;
    config.destination = destinationFor(QStringLiteral("openai"), qEnvironmentVariable("OPENAI_BASE_URL"));
    if (qEnvironmentVariable("ARCHIVIST_EMBEDDING_PROVIDER").trimmed().toLower() == localEmbeddingProvider) {
        config.provider = localEmbeddingProvider;
        config.model = QStringLiteral("nomic-embed-text-v1.5");
        config.dimensions = 768;
        // Local models take a few thousand tokens at most.
        config.maxInputCharacters = 6000;
        // The local model server runs on this computer unless pointed
        // elsewhere.
        config.destination = destinationFor(localEmbeddingProvider, qEnvironmentVariable("ARCHIVIST_LOCAL_EMBEDDING_URL"));
    }
    const QString model = qEnvironmentVariable("ARCHIVIST_EMBEDDING_MODEL").trimmed();
    if (!model.isEmpty()) {
        config.model = model;
    }
    bool ok = false;
    const int dimensions = qEnvironmentVariableIntValue("ARCHIVIST_EMBEDDING_DIMENSIONS", &ok);
    if (ok && dimensions > 0 && dimensions <= 8192) {
        config.dimensions = dimensions;
    }
    return config;
}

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
