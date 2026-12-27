#pragma once

#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class CoreDatabase;

// What a chat reply did, counted from its run's tool executions (the
// executor's records, never the model's account): files read, searches,
// commands with their final outcome and test counts, Git reads, edits
// proposed, skills loaded and calls that failed. The chat shows it as one
// quiet line under the reply ("Read 12 files · Ran 2 commands, 3 tests
// passed").
//
//   {toolCalls, files, searches, commands, commandsFailed, testsPassed,
//    testsFailed, gitReads, edits, failed, skills: [name]}
namespace AIRunWork
{
// Assistant message id -> work, for the replies that used tools.
[[nodiscard]] QVariantMap byMessage(CoreDatabase &database, const QStringList &assistantMessageIds);

// The messages with `work` set on the assistant replies that used tools.
[[nodiscard]] QVariantList attach(CoreDatabase &database, const QVariantList &messages);
}
