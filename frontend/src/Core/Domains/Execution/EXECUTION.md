# Execution

How an agent builds, tests and inspects Git: commands as durable jobs,
sandboxed where the operating system allows, with compact results and
executor-made evidence. The AI tools live in `execution_tools.cpp`; the
rules below hold for every caller (a chat today, delegated tasks next).

## Files

| File | Owns |
| --- | --- |
| `command_sandbox.{h,cpp}` | the allowlisted environment, isolation probing (bwrap, sandbox-exec, none) and wrapping argv |
| `command_jobs.{h,cpp}` | `tool_jobs` rows (migration 41), the job thread, timeouts, cancellation, waiting, log reads, restart recovery |
| `command_diagnostics.{h,cpp}` | a streaming parser: first errors with file and line, test counts, failing tests, the tail |
| `project_commands.{h,cpp}` | the commands a project declares (package.json, CMake, Make, Cargo, Go, pytest) |
| `execution_tools.{h,cpp}` | the `execute` and `git` tool families, registered with `AITools::registerToolFamily` |

Execution depends on AI and Worktrees; AI never includes it.

## What a command may do

- **No shell.** `run_command` takes argv. Pipes, `&&` and globs don't exist,
  so a model can't smuggle a second command into the first.
- **Never git, gh, sudo, su, ssh.** Git goes through the `git_*` tools, which
  are read-only. Nothing here commits, pushes, merges or switches branches.
- **Inside the Library.** The working directory and any program given by a
  relative path must be inside the Library's folder. An installed program
  can be named by its absolute path.
- **No secrets.** The environment is rebuilt from an allowlist (PATH,
  locale, toolchain variables, Windows system variables); anything named
  like a key, token, secret, password, cookie or session is dropped. HOME,
  TMPDIR and ARCHIVIST_PROFILE_DIR point into the job's scratch folder, so a
  command can't read the person's dotfiles and Archivist's own tests never
  touch the real profile. PYTHONDONTWRITEBYTECODE and pytest's
  `-p no:cacheprovider` keep a test run from leaving files in the folder.
- **Isolation where available.** Linux: bubblewrap, filesystem read-only
  except the Library and the scratch folder, no network unless the call
  sets `network`, its own PID namespace. macOS: Seatbelt (`sandbox-exec`),
  writes only to the Library and scratch, no network unless asked (awaiting
  OS verification). Elsewhere (Windows, or bwrap blocked by a container):
  no sandbox, and only build and test programs run (npm, node, cmake, ctest,
  ninja, make, cargo, go, python, pytest, dotnet, ...). Every result names
  its isolation. A Git worktree is never counted as isolation.
- **Bounded.** A timeout (default 600 s, at most 3600 s), at most four jobs at
  once, and a 64 MB log cap (the summary says when it was cut). Cancelling
  stops the whole process group on macOS and Linux; on Windows only the top
  process is stopped (awaiting OS verification).

## Jobs and evidence

`run_command` writes the `tool_jobs` row, starts the process on its own
thread and waits up to `waitSeconds`. A finished job comes back compact:
status, exit code, duration, isolation, the first problems (file, line,
message), test counts and failing tests, the last lines, and the log's
artifact id (`job:<id>`), size and SHA-256. A 5,000-line build log costs the
model a few hundred bytes. `job_output` reads more on demand, by line range
or by matching text with context. A job still running comes back with its id;
`job_wait` blocks until it ends, woken by the job itself.

A delegated task never blocks its runner: for consumer `task` the wait is
always 0, and the runner holds the round until the job's completion event
(`CommandJobs::addFinishedListener`), then sends the model the job's final
outcome. A task stopped meanwhile has its commands cancelled.

The row is the evidence. A model saying "tests pass" proves nothing; the
job's status, counts and log hash are what the executor saw, and reviewers
read the same record. Statuses: queued, running, completed (exit 0), failed,
cancelled, timed_out, interrupted.

A job an earlier process left queued or running becomes `interrupted` the
next time jobs are read, with a note that its outcome is unknown. It is
never started again on its own. Quitting Archivist cancels running jobs.

## Showing a job without the model

`job_show` answers "open the last build log" (status, exit code, the last
20 lines and the log's artifact id) and "go to the first compilation error"
(the first problem with a file and line, opened in the editor through the
workspace's `location` request, a path relative to the job's folder made
absolute). The chat runtime recognises those phrasings (`jobCommand` in
`ai_runtime.cpp`) and runs the tool natively: no model request, no Library
search. "Nothing has run yet" is answered the same way.

## Permissions

| Tools | Agent permission |
| --- | --- |
| `run_command`, `job_cancel`, `project_commands`, `job_wait`, `job_output`, `job_show` | `code.execute` (Run commands), off by default |
| `git_status`, `git_diff`, `git_log`, `git_show` | `library.read`, and only when the Library is in a Git repository |

## Git reads see only the Library's folder

A Library can be a subfolder of a larger repository, and Git run from a
subfolder still reports the whole repository. Reading that Library doesn't
authorise reading the rest, so every Git read goes through
`GitWorktrees::Scope` (`Worktrees/git_worktrees.h`): the repository's top
level plus the Library's folder within it.

- Commands run from the top level with a top-anchored literal pathspec for
  the folder (`:(top,literal)<prefix>/...`), so Git doesn't produce output
  for other folders at all. Diffs and stats add `--relative=<prefix>/`, so
  paths come back relative to the Library; anything that still names a path
  outside it is dropped (defence in depth).
- Renames aren't detected (`--no-renames`): a file moved across the edge
  shows as added or deleted inside, never with its outside path.
- `git_log` lists only commits that change the folder, with their subject
  lines. `git_show` of a commit that changes nothing in the folder is refused
  (its message included); of one that does, the stat lists only the folder.
- Repository-wide identifiers stay visible: branch, head commit, upstream,
  ahead/behind counts and an operation in progress. They carry no paths or
  contents.
- A Library that is the whole repository behaves as before.
- The same scope applies to a task's worktree (opened at the same subfolder),
  its `git_commit` (stages and commits only the folder, whatever else is
  staged) and the reviewer's work report.
- Paths are compared without case on macOS and Windows.

## Adding a recognised log format

Add a pattern to `command_diagnostics.cpp` and a case to
`diagnosticsFindTheErrorsInALog` in `tests/core_execution_test.cpp`.
