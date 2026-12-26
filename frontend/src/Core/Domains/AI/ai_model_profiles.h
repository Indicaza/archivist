#pragma once

#include <QString>
#include <QVariantMap>

// How a model is given tools (docs/sprints/agent-dexterity.md, "Model
// profiles"). Canonical operations never change per model; only their
// presentation, how many are offered at once and how results come back.
//
//   frontier   large hosted models: broad catalogs, parallel calls, terse
//              descriptions, strict schemas
//   standard   everything else on a hosted API
//   compact    small local models (a few billion parameters): few tools at
//              once, guidance and an example in every description, short
//              results, more rounds of smaller steps
//
// The profile is chosen from the provider and model name, or set on the
// Agent (generation.toolProfile) or by ARCHIVIST_TOOL_PROFILE for an
// experiment. The choice is recorded on every run.
namespace AIModelProfiles
{
struct Profile
{
    QString id;
    // Native function calling. Every provider Archivist speaks to today has
    // it; a model without it is refused tools rather than guessed at.
    bool nativeTools = true;
    // Several calls in one response (fewer model rounds for independent reads).
    bool parallelToolCalls = false;
    // Strict JSON schemas (OpenAI Responses `strict: true`).
    bool strictSchemas = true;
    // Descriptions carry "Use when / Not for" guidance and one example.
    bool guidance = false;
    bool examples = false;
    // Most tools offered at once before families are deferred to tools_find.
    int maxTools = 24;
    // Bytes of tool definitions offered at once.
    int toolBudgetBytes = 24000;
    // Characters of one tool result sent to the model before it is shaped
    // into a summary with an artifact reference.
    int resultBudgetChars = 16000;
    // Rounds with tools in one chat reply.
    int maxToolRounds = 8;
    // How the model should change files: search_replace (edit_file) or
    // whole_file (patch_file).
    QString editFormat = QStringLiteral("search_replace");

    [[nodiscard]] QVariantMap toMap() const;
};

[[nodiscard]] Profile byId(const QString &id);
// The profile for a provider and model; `requested` (an Agent's
// generation.toolProfile, or the environment's) wins when it names one.
[[nodiscard]] Profile forModel(const QString &provider, const QString &model, const QString &requested = {});
[[nodiscard]] QStringList ids();
}
