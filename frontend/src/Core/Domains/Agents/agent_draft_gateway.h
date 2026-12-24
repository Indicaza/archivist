#pragma once

#include <QVariantMap>

#include <functional>

// How Core reaches an Agent draft open in the editor. The conversation's
// agents_edit tool runs on the AI thread; the draft lives in the App's
// AgentDraftStore on the UI thread. The App installs a handler that hops
// threads, so the conversation edits the same draft, through the same
// AgentCommands, as the editor's fields, sliders and YAML.
//
// request {action, chatId, ...}:
//   snapshot  -> {ok, text}  the draft open beside chatId, "" when none
//   read      -> {ok, draftId, revision, definition, compiled}
//   edit      {draftId, expectedRevision, commands} -> {ok, revision, summary}
// A draft is reached only from the conversation it was opened beside, and
// an edit names both the draft and the revision it was written against.
// Without a handler every call is refused with UNAVAILABLE.
namespace AgentDrafts::Gateway
{
using Handler = std::function<QVariantMap(const QVariantMap &request)>;

void install(Handler handler);
[[nodiscard]] bool installed();
QVariantMap call(const QVariantMap &request);
}
