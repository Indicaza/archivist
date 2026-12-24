#pragma once

#include <QVariantMap>

#include <functional>

// How Core reaches the open Studio. Conversational tools run on the AI
// thread; the Studio's draft lives in the App's StudioStore on the UI
// thread. The App installs a handler that hops threads, so a tool edits the
// same draft, through the same commands, as the canvas and the YAML editor.
//
// request: {action, ...}; reply: {ok, code?, message?, ...}. Without a
// handler (tests, headless tools) every call is refused with UNAVAILABLE.
namespace Studio::Gateway
{
using Handler = std::function<QVariantMap(const QVariantMap &request)>;

void install(Handler handler);
[[nodiscard]] bool installed();
QVariantMap call(const QVariantMap &request);
}
