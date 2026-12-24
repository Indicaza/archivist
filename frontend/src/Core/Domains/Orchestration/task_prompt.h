#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QVariantList>
#include <QString>
#include <QVariantMap>
#include <optional>

// What a task's Agent is sent, and how its reply becomes a Result.
//
// The request holds the pinned Agent definition (as instructions) and the
// assignment, its review feedback and the last failed attempt's error. It
// never holds a Chat transcript: an Agent gets the work, not the
// conversation it came from.
//
// The Agent answers with one JSON object shaped like Result v1
// (task_contracts.h). parseResult() finds it in the reply, tolerating a code
// fence or text around it, and validates it.
namespace TaskPrompt
{
// What a turn adds beyond the definition and the assignment. Kept apart so
// each layer stays separate: personality and role (the definition), runtime
// rules (here), tool contracts (the tools list), who it works with and what
// came back (the harness), the work itself (the assignment).
struct Turn
{
    // Provider-facing tools [{name, description, parameters}]; empty: none.
    QVariantList tools;
    // HarnessRuns::collaborators / delegateResults; empty outside a harness.
    QString collaborators;
    QString delegateResults;
    // TaskExecutor::progress: the task's earlier tool calls, when resuming.
    QString progress;
    // Offer several tool calls per round (a coordinator fanning out work).
    bool parallelTools = false;
    // UserContext::prepare(..., Purpose::Delegated).instructions for the
    // task's Hat: only what the person allowed delegates to see; "" when none.
    QString userContext;
};

// The Agent's own instructions followed by how to work and answer.
[[nodiscard]] QString instructions(const QVariantMap &definition, const Turn &turn = {});
// The assignment, rendered for the model.
[[nodiscard]] QString input(const QVariantMap &task, const Turn &turn = {});
// A streamed request for the Responses API, or Chat Completions when
// `chatCompletions` (local servers). Generation settings come from the
// definition; tools, when the turn has any, are offered with tool_choice
// auto.
[[nodiscard]] QJsonObject requestBody(const QVariantMap &definition, const QVariantMap &task, bool chatCompletions, const Turn &turn = {});
// The provider's tool list for `tools`, in the request's dialect.
[[nodiscard]] QJsonArray providerTools(const QVariantList &tools, bool chatCompletions);
[[nodiscard]] std::optional<QVariantMap> parseResult(const QString &reply, QString *error = nullptr);
}
