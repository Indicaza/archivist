#pragma once

#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Starting points for a new Agent. Each is an ordinary format 2 definition
// (AgentCommands::blankDefinition plus a role, personality and
// instructions): nothing about a starter is remembered once the Agent is
// created, and nothing in one can grant a permission the defaults don't.
namespace AgentStarters
{
// [{id, title, summary}] in the order a picker shows them; "blank" first.
[[nodiscard]] QVariantList catalog();
// The definition for `id`; the blank one for an unknown id.
[[nodiscard]] QVariantMap definition(const QString &id);
}
