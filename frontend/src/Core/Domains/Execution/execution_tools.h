#pragma once

#include <QVariantMap>

// The execute and git AI tool families (see EXECUTION.md):
//
//   project_commands  the build, test and lint commands the project declares
//   run_command       run one program (argv, no shell) in the Library's
//                     folder as a durable job; waits a while, then returns
//                     the job so far
//   job_wait          wait for a job to end (woken by it, not polled)
//   job_output        lines of a job's log, by range or matching text
//   job_cancel        stop a running job
//   git_status        branch, upstream and changed files
//   git_diff          changed files with line counts, and the patch
//   git_log           recent commits
//   git_show          a commit, or a file as it was at a revision
//
// Running anything needs code.execute; the git_* tools are reads
// (library.read) and need the Library to be in a Git repository. Nothing
// here commits, pushes, merges or changes a branch.
//
// The family lives in Execution, which depends on AI and Worktrees; it
// registers itself through AITools::registerToolFamily.
namespace ExecutionTools
{
// Call once, before the AI runtime starts. Repeated calls are no-ops.
void registerExecutionTools();

// A job (CommandJobs::job) as run_command and job_wait return it: status,
// exit code, first problems, test counts, the log artifact.
[[nodiscard]] QVariantMap compact(const QVariantMap &job);
}
