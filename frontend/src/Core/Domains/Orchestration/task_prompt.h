#pragma once

#include <QJsonObject>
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
// The Agent's own instructions followed by how to work and answer.
[[nodiscard]] QString instructions(const QVariantMap &definition);
// The assignment, rendered for the model.
[[nodiscard]] QString input(const QVariantMap &task);
// A streamed request for the Responses API, or Chat Completions when
// `chatCompletions` (local servers). Generation settings come from the
// definition.
[[nodiscard]] QJsonObject requestBody(const QVariantMap &definition, const QVariantMap &task, bool chatCompletions);
[[nodiscard]] std::optional<QVariantMap> parseResult(const QString &reply, QString *error = nullptr);
}
