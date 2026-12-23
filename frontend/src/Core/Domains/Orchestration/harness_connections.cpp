#include "harness_connections.h"

#include "task_pricing.h"
#include "Core/Domains/Models/model_retirements.h"
#include "Core/Support/secret_store.h"

#include <QSet>
#include <algorithm>

namespace
{
QString dollars(qint64 micros)
{
    return QStringLiteral("$%1").arg(double(micros) / 1'000'000.0, 0, 'f', 2);
}
}

namespace HarnessConnections
{
QStringList providersOf(const QVariantMap &spec)
{
    QSet<QString> providers;
    for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
        const QString provider = item.toMap().value(QStringLiteral("engine")).toMap().value(QStringLiteral("provider")).toString();
        if (!provider.isEmpty()) {
            providers.insert(provider);
        }
    }
    QStringList list = providers.values();
    std::sort(list.begin(), list.end());
    return list;
}

std::optional<QString> refusal(const QVariantMap &spec, const Authorization &authorization, const QString &modelCachePath)
{
    QStringList paid;
    for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
        const QVariantMap member = item.toMap();
        const QString id = member.value(QStringLiteral("id")).toString();
        const QVariantMap engine = member.value(QStringLiteral("engine")).toMap();
        const QString provider = engine.value(QStringLiteral("provider")).toString();
        const QString model = engine.value(QStringLiteral("model")).toString();
        if (engine.isEmpty()) {
            return QStringLiteral("%1 is an existing Agent (agentId), which a disposable profile doesn't have. Give it a personality and an engine.").arg(id);
        }
        if (const auto retired = ModelRetirements::find(provider, model)) {
            return QStringLiteral("%1: %2").arg(id, ModelRetirements::message(*retired));
        }
        if (!AIProvider::isPaid(provider)) {
            continue;
        }
        if (!TaskPricing::priceFor(provider, model, modelCachePath)) {
            return QStringLiteral("%1 uses %2/%3, and Archivist doesn't know what it costs, so it can't enforce a spending limit. "
                                  "Use a model with a known price (Core/Domains/Models/model_prices.cpp).")
                .arg(id, provider, model);
        }
        paid.append(QStringLiteral("%1 (%2/%3)").arg(id, provider, model));
    }
    if (paid.isEmpty()) {
        return std::nullopt;
    }

    const qint64 cap = spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong();
    if (!authorization.paid || !authorization.maxSpendMicros) {
        return QStringLiteral("This run sends paid requests: %1. It may cost up to %2. Nothing was sent. "
                              "To allow it, add --allow-paid --max-spend <US dollars>.")
            .arg(paid.join(QStringLiteral(", ")), dollars(cap));
    }
    // cap is never null here: the spec requires one with a paid engine.
    if (cap <= 0 || cap > *authorization.maxSpendMicros) {
        return QStringLiteral("The harness may spend up to %1 (limits.budgetMicros), more than the %2 you allowed. Nothing was sent. "
                              "Lower the harness's budget or raise --max-spend.")
            .arg(dollars(cap), dollars(*authorization.maxSpendMicros));
    }
    return std::nullopt;
}

std::optional<Connections> Connections::borrow(const QStringList &providers, const QString &databasePath, QString *error)
{
    SecretStore::setReadOnly();
    Connections connections;
    for (const QString &provider : providers) {
        Entry entry;
        entry.config = AIProvider::configFor(provider, databasePath);
        if (AIProvider::isPaid(provider)) {
            if (entry.config.apiKey.isEmpty()) {
                if (error) {
                    *error = QStringLiteral("%1 isn't connected: no API key was found. Add it in Archivist's Settings (AI connection), "
                                            "or allow this tool to read it if your system asked and it was declined.")
                                 .arg(AIProvider::displayName(provider));
                }
                return std::nullopt;
            }
            // Only the source in use: listing them all would open the
            // system's key store even when the key came from elsewhere.
            const QString source = AIProvider::openAIKeySource(databasePath);
            entry.keyFrom = source == QStringLiteral("environment") ? QStringLiteral("OPENAI_API_KEY")
                : source == QStringLiteral("env-file")              ? AIProvider::envFilePath(databasePath)
                                                                    : SecretStore::locationName();
        }
        connections.m_entries.insert(provider, entry);
    }
    return connections;
}

AIProvider::OpenAIConfig Connections::configFor(const QString &provider) const
{
    return m_entries.value(provider).config;
}

QStringList Connections::describe() const
{
    QStringList lines;
    for (auto entry = m_entries.constBegin(); entry != m_entries.constEnd(); ++entry) {
        const QUrl url = entry->config.baseUrl;
        const QString host = url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port()) : url.host();
        lines.append(entry->keyFrom.isEmpty() ? QStringLiteral("%1: %2").arg(entry.key(), host)
                                              : QStringLiteral("%1: %2, key from %3").arg(entry.key(), host, entry->keyFrom));
    }
    lines.sort();
    return lines;
}
}
