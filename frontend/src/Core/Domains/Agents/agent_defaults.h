#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

// What a new Agent starts with where a person gave nothing. Behaviour has
// no default: a new Agent's role, personality and instructions are empty,
// so nothing of the built-in assistant leaks into an Agent someone makes.
// The built-in assistant's own text is in agent_legacy.h.
namespace AgentDefaults
{
inline const QString defaultAgentId = QStringLiteral("00000000-0000-4000-8000-000000000001");

inline QVariant null()
{
    return QVariant::fromValue(nullptr);
}

inline QVariantList list(const QStringList &values)
{
    QVariantList result;

    for (const QString &value : values) {
        result.append(value);
    }

    return result;
}

inline QVariantMap generation()
{
    return {
        {QStringLiteral("provider"), QStringLiteral("openai")},
        {QStringLiteral("model"), QStringLiteral("gpt-6.1-terra")},
        {QStringLiteral("temperature"), null()},
        {QStringLiteral("maxOutputTokens"), 4000},
        {QStringLiteral("topP"), null()},
        {QStringLiteral("frequencyPenalty"), null()},
        {QStringLiteral("presencePenalty"), null()},
    };
}

inline QVariantMap contextConfig()
{
    return {
        {QStringLiteral("totalTokens"), 32000},
        {QStringLiteral("responseTokenReserve"), 4000},
    };
}

// New Agents start on Context Assembly v3, the compiler that reads
// memories, the Wiki and approved notes (recent-history never did; see
// migration 48).
inline QVariantMap context()
{
    return {
        {QStringLiteral("compiler"),
         QVariantMap{{QStringLiteral("id"), QStringLiteral("context-assembly")}, {QStringLiteral("version"), 3}}},
        {QStringLiteral("config"), contextConfig()},
    };
}

}
