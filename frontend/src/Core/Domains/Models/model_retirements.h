#pragma once

#include <QString>
#include <QVariantMap>

#include <optional>

// Models a provider has shut down, and what the provider recommends instead.
// A run never sends a retired model: it fails at once with a message that
// names the replacement, and the Agent Editor offers the switch. Nothing is
// switched without the person, since a replacement can cost more.
//
// Source: OpenAI's deprecations page,
// https://developers.openai.com/api/docs/deprecations (checked 2026-12-19).
namespace ModelRetirements
{
struct Retirement
{
    QString provider;
    QString modelId;      // the alias; its dated snapshots match too
    QString replacement;  // the provider's recommended model id
    QString retiredOn;    // ISO date the provider shut it down
};

// The retirement for `modelId` (an alias such as "gpt-5-mini" or one of its
// dated snapshots, "gpt-5-mini-2025-08-07"), if the provider retired it.
[[nodiscard]] std::optional<Retirement> find(const QString &provider, const QString &modelId);

// "OpenAI retired gpt-5-mini on 11 December 2026. Choose another model for
// this agent, such as gpt-6.1-terra (its replacement)."
[[nodiscard]] QString message(const Retirement &retirement);

// {retired, replacement, retiredOn, message, notice} for QML; empty when not
// retired. `notice` is the Agent editor's line under the model picker.
[[nodiscard]] QVariantMap toVariant(const QString &provider, const QString &modelId);
}
