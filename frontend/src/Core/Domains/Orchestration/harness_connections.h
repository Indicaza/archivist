#pragma once

#include "Core/Domains/AI/ai_provider.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <optional>

// The provider connections a harness run outside the app may use, and what a
// person allowed it to spend.
//
// A disposable profile (harness_profile.h) has no connections of its own.
// It borrows the ones the person already configured in Archivist, by
// reference: the key is read from where it lives (the profile's encrypted
// vault, or OPENAI_API_KEY in a disposable profile), stays in this process's memory, and is
// handed only to the request that needs it. It is never written to the
// disposable profile, a report, an event or a message; describe() says where
// it came from, not what it is.
namespace HarnessConnections
{
// What the person said on the command line.
struct Authorization
{
    bool paid = false;
    // The most the whole run may cost, in micro-USD.
    std::optional<qint64> maxSpendMicros;
};

// Every provider the spec's members use, sorted.
[[nodiscard]] QStringList providersOf(const QVariantMap &spec);

// Whether this run may happen at all, decided before any key is read.
// Free providers need nothing. A paid one needs the explicit permission, a
// spending limit at least as large as the harness's own cap (which the
// runtime enforces on every request), and a known price for every model.
// Returns the reason it may not, or nullopt.
[[nodiscard]] std::optional<QString> refusal(const QVariantMap &spec, const Authorization &authorization, const QString &modelCachePath);

class Connections
{
public:
    // Reads the connections of `providers` as the app would for the profile
    // at `databasePath` (its vault's saved key). Nothing there is changed:
    // SecretStore is made read-only first. Fails when a provider that needs
    // a key has none.
    [[nodiscard]] static std::optional<Connections> borrow(const QStringList &providers, const QString &databasePath, QString *error = nullptr);

    // Only what was borrowed: any other provider gets an empty connection.
    [[nodiscard]] AIProvider::OpenAIConfig configFor(const QString &provider) const;
    // "openai: api.openai.com, key from encrypted key vault". Never the key.
    [[nodiscard]] QStringList describe() const;

private:
    struct Entry
    {
        AIProvider::OpenAIConfig config;
        QString keyFrom;
    };
    QHash<QString, Entry> m_entries;
};
}
