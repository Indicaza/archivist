#pragma once

#include <QString>

// The studio_* AI tools: how the conversation builds and edits the open
// Studio draft. They reach the App's StudioStore through Studio::Gateway,
// so an edit made by the Designer goes through the same validated commands
// as the canvas and the YAML editor, lands in the same undo history, and is
// refused when the draft moved on since it was read.
//
// What the tools cannot do, by construction:
//   - read an agent's private conversation (no gateway action returns one;
//     studio_session talk only switches who the person is talking to);
//   - allow spending (the limit is set by the person in the Test tab; a
//     test of a paid draft without it is refused before anything is sent);
//   - make a draft run that the runtime wouldn't run (validation decides).
//
// Registered through AITools::registerToolFamily, like the tasks_* family.
namespace StudioTools
{
void registerStudioTools();

// The message reads as a request to design or change a team of agents.
[[nodiscard]] bool asksForStudio(const QString &message);

// The open draft for the model (agents, relationships, problems, and the
// text of what the person selected), or "" when none is open or the Studio
// isn't reachable. Never includes any agent's private conversation.
[[nodiscard]] QString snapshot(const QString &chatId);
}
