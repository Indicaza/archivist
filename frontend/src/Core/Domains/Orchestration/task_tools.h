#pragma once

// The tasks_* AI tools: Archivist assigning and steering delegated Agent
// tasks from a Chat. See "Assigning from a Chat (1c)" in ORCHESTRATION.md.
//
//   tasks_assign   assign a task to an Agent (safe-local-mutation)
//   tasks_list     the tasks assigned from this Chat (read-only)
//   tasks_get      one task: assignment, result, question, recent events
//   tasks_steer    pause, resume, cancel, answer a question, accept or
//                  request changes to a result (safe-local-mutation)
//
// The family lives here, not in AI, because Orchestration already depends on
// AI; it registers itself through AITools::registerToolFamily. The runtime
// offers it only when the Chat's Agent holds tasks.delegate, and each tool
// checks that again: the run's Agent is read from ai_runs, never from input.
//
// What stays with a person: approving a held task, raising a budget and
// pricing a model. A task held for any of those can't be answered here.
namespace TaskTools
{
// Call once, before the AI runtime starts. Repeated calls are no-ops.
void registerTaskTools();
}
