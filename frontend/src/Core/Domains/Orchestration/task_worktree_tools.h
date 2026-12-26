#pragma once

// The worktree tools of a delegated task (code.worktree), for autonomous
// work on its own branch. See "Autonomous work" in ORCHESTRATION.md.
//
//   worktree_start  make a Git worktree and branch for this task from its
//                   Library's checkout; later calls work there, and edits
//                   there are written without a proposal
//   git_commit      commit the task's changes in that worktree (never
//                   anywhere else); never pushes, merges or rewrites
//
// A worktree separates source, not authority: commands in it run in the
// same sandbox as anywhere else, with the same permissions. Only tasks are
// offered these tools (consumer task); a chat never is.
namespace TaskWorktreeTools
{
// Call once, before tasks run. Repeated calls are no-ops.
void registerTaskWorktreeTools();
}
