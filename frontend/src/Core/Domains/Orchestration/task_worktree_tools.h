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
#include <QString>
#include <QVariantMap>

class CoreDatabase;

namespace TaskWorktreeTools
{
// What a task did on its own branch, read from Git: branch, base, commits,
// diff stat and anything uncommitted. Empty when it has no worktree.
// Reviewers and coordinators get this beside the delegate's own claims.
[[nodiscard]] QString workReport(CoreDatabase &database, const QVariantMap &task);

// Call once, before tasks run. Repeated calls are no-ops.
void registerTaskWorktreeTools();
}
