#pragma once

#include <QVariant>
#include <QVariantMap>
#include <optional>

// Native copy of backend/src/api/agents/schemas/AgentSchemas.ts.
// Each function validates a value and returns it normalized the way zod did
// (strings trimmed, unknown keys dropped), or nullopt when it is invalid.
// `partial` accepts any subset of keys, like zod's .partial().
namespace AgentSchemas
{
[[nodiscard]] std::optional<QVariantMap> identity(const QVariant &value, bool partial);
[[nodiscard]] std::optional<QVariantMap> profession(const QVariant &value, bool partial);
[[nodiscard]] std::optional<QVariantMap> outputContract(const QVariant &value, bool partial);
[[nodiscard]] std::optional<QVariantMap> generation(const QVariant &value, bool partial);
[[nodiscard]] std::optional<QVariantMap> context(const QVariant &value);
// The Agent's skills (agents.skills_config, see Skills/SKILLS.md):
// {mode: auto|assigned|off, assigned: [names], pinned: {name: sha256}}.
// Missing parts take their defaults; bad names or modes are refused.
[[nodiscard]] std::optional<QVariantMap> skills(const QVariant &value);
[[nodiscard]] QVariantMap defaultSkills();

inline constexpr int maximumNameLength = 120;
inline constexpr int maximumRoleLength = 200;
inline constexpr int maximumPersonalityLength = 20000;
inline constexpr int maximumInstructionsLength = 50000;

// personality: {text, extensions} (or a bare string, the text), checked and
// normalized; extensions through PersonalityExtensions::normalize.
[[nodiscard]] std::optional<QVariantMap> personality(const QVariant &value, QString *error = nullptr);

// The create/update body of a format 2 definition: name, role, personality,
// instructions, generation, context, policy (partial, see agent_policy.h).
// Missing keys stay missing; blank role and instructions become "". Keys of
// the old format are not read here: AgentLegacy converts them.
[[nodiscard]] std::optional<QVariantMap> agentInput(const QVariantMap &input, QString *error = nullptr);

// Duplicate body: optional trimmed name.
[[nodiscard]] std::optional<QVariantMap> duplicateInput(const QVariantMap &input);

[[nodiscard]] bool isNumber(const QVariant &value);
[[nodiscard]] bool isString(const QVariant &value);
[[nodiscard]] bool isNull(const QVariant &value);
}
