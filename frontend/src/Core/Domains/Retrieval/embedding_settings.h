#pragma once

#include "Core/Database/core_database.h"
#include "embedding_config.h"

#include <QString>
#include <QVariantMap>

// The embedding model a person chose in Settings (RETRIEVAL.md, "Choosing
// the embedding model"). Stored in the profile (user_profile settings
// "embedding") and applied when Archivist starts, before anything embeds:
// the indexing thread and every vector carry the model they were made
// with, so a change takes effect on the next start and re-indexes then.
//
// The ARCHIVIST_EMBEDDING_* environment variables still win when set (the
// Lab and tests use them); the settings page says so.
namespace Retrieval::EmbeddingSettings
{
struct Settings
{
    QString provider = QStringLiteral("openai"); // "openai" | "local"
    QString localUrl;                            // .../v1; empty = the local model server
    QString model;                               // empty = the provider's default
    int dimensions = 0;                          // 0 = the model's default

    [[nodiscard]] QVariantMap toVariant() const;
    bool operator==(const Settings &other) const = default;
};

// The stored settings (defaults when none were saved).
[[nodiscard]] Settings load(CoreDatabase &database);
// Validates and stores `input` ({provider, localUrl, model, dimensions}).
// -> {ok, error, settings, restartNeeded}. Nothing is stored on an error.
QVariantMap save(CoreDatabase &database, const QVariantMap &input);

// The settings currentEmbeddingConfig() uses in this process. Set once at
// startup (CoreRuntime::start); later saves wait for the next start.
void apply(const Settings &settings);
[[nodiscard]] Settings applied();

// Whether the environment chooses the model instead of the settings.
[[nodiscard]] bool environmentOverrides();

// The config `settings` gives, ignoring the environment.
[[nodiscard]] EmbeddingConfig configFor(const Settings &settings);
}
