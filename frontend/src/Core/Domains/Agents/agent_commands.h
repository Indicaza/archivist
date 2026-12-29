#pragma once

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Every edit to an Agent definition is one of these commands, whoever makes
// it: a field in the Workbench editor or the Studio inspector, a slider, the
// YAML view, a starter, a version being restored, or the conversation's
// agents_edit tool. A command either returns a new definition or changes
// nothing and says why. A batch is all or nothing.
//
// `definition` is format 2 (AGENT_MODEL.md): name, role, personality {text,
// extensions}, instructions, generation, context, policy.
//
//   agent.set            {field, value}
//                        field: name, role, personality, instructions,
//                        provider, model, temperature, maxOutputTokens,
//                        topP, permissions, approvalRequired,
//                        taskBudgetMicros, maxAttempts, maxDelegationDepth,
//                        maxDelegatedTasks, context
//   extension.enable     {extension, enabled}
//   trait.set            {extension, trait, value}  value null: neutral
//   trait.reset          {extension}                every trait neutral
//   preset.apply         {extension, preset}
//   definition.replace   {definition}  the whole definition (YAML, restore)
//
// Model settings are checked here only for shape; whether a model exists and
// supports a control is checked against the model catalog when the
// definition is saved or run (AgentRepository).
namespace AgentCommands
{
struct Result
{
    bool ok = false;
    QString code;     // INVALID_COMMAND, INVALID_VALUE, NOT_FOUND, NO_CHANGE
    QString message;  // why not, for a person
    QVariantMap definition;
    QString summary;  // "Changed role", for undo and the activity line
    QStringList touched; // definition paths the command changed
};

[[nodiscard]] Result apply(const QVariantMap &definition, const QVariantMap &command);
// All commands in order, or none: the first refusal is returned and the
// definition is unchanged.
[[nodiscard]] Result applyAll(const QVariantMap &definition, const QVariantList &commands);

// Commands that change what the Agent may do or spend (permissions,
// approvals, budgets, delegation). The conversation can't make them; a
// person does, in Tools and permissions.
[[nodiscard]] bool isSensitive(const QVariantMap &command);

// A definition validated as a whole and normalized, or the reason it isn't.
[[nodiscard]] Result normalizeDefinition(const QVariantMap &definition);

// A new Agent's definition: neutral behaviour, default model and policy.
[[nodiscard]] QVariantMap blankDefinition(const QString &name);

// {op, summary, fields} for every command, for documentation and the tools.
[[nodiscard]] QVariantList catalog();
// Definition paths that differ, in a fixed order ("role",
// "personality.text", "personality.extensions.hexaco", "generation.model").
[[nodiscard]] QStringList changedPaths(const QVariantMap &before, const QVariantMap &after);
}
