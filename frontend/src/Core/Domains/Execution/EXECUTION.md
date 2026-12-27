# Execution

How an agent builds, tests and inspects Git: commands as durable jobs,
sandboxed where the operating system allows and refused where it doesn't
unless the person allowed that, with compact results and executor-made
evidence. The AI tools live in `execution_tools.cpp`; the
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
- **No secrets in the environment.** The environment is rebuilt from an
  allowlist (PATH, locale, toolchain variables, Windows system variables);
  anything named like a key, token, secret, password, cookie or session is
  dropped. HOME, TMPDIR and ARCHIVIST_PROFILE_DIR point into the job's
  scratch folder, so tools keep caches there and Archivist's own tests never
  touch the real profile. PYTHONDONTWRITEBYTECODE and pytest's
  `-p no:cacheprovider` keep a test run from leaving files in the folder.
  This is not filesystem confidentiality: a program can still open a file by
  its path. Only the sandbox below hides files.
- **Bounded.** A timeout (default 600 s, at most 3600 s), at most four jobs at
  once, and a 64 MB log cap (the summary says when it was cut). The limit is
  checked and the slot taken in one step, so callers starting together can't
  exceed it. Only running jobs stay in memory; a finished one is read from
  its row and log (waiting on it returns at once, cancelling it returns
  false), so memory doesn't grow with the number of jobs ever run.

## Who decides: requested and effective policy

The model's `run_command` input is a request. The application decides what
runs, from the permissions the person gave the Agent (`AgentPolicy`), in
`CommandSandbox::decide`:

| Permission | Without it | With it |
| --- | --- | --- |
| `code.execute` (Run commands) | no execute tools are offered or run | commands run in the work folder, offline and sandboxed |
| `code.network` (Network for commands) | a call with `network: true` is refused (`NETWORK_NOT_AUTHORIZED`) and nothing is recorded or started | the network opens for a call that asks; one that doesn't ask stays offline |
| `code.unsandboxed` (Run without a sandbox) | where there's no sandbox, every command is refused (`SANDBOX_UNAVAILABLE`) | where there's no sandbox, build and test programs run with the person's access; where there is one, nothing changes |

- The network flag never opens the network on its own, and authorization
  without a request doesn't either.
- No weaker backend is chosen silently: when bubblewrap is missing or blocked
  on Linux, the machine counts as having no sandbox, and commands need
  `code.unsandboxed` like on Windows.
- A delegated task runs with its own permissions, which never exceed the
  assigning Agent's (ORCHESTRATION.md), so a narrower task gets a narrower
  decision. The decision is made when each call starts; there is no queue
  of jobs approved earlier, so a permission removed applies to the next call.
- Writing the work folder is part of `code.execute`: a build writes its
  outputs there. In a chat the work folder is the Library's folder; in a
  task with `code.worktree` it is the task's own worktree.
- A delegated task changes files only in a worktree of its own. Anywhere
  else (the Library it was given before `worktree_start`, the parent's
  Library a delegate of a worktree task inherits, the worktree a reviewer
  reads) its commands see the work folder read-only and write only their
  scratch folder (`TMPDIR`). The policy records `workWritable: false`.
  Without a sandbox this can't be enforced, and the record says so.

Every job records the decision in its summary as `policy`: the mechanism,
what was requested (`network`), what was authorized (`network`,
`withoutSandbox`), what was enforced (`network`: blocked, allowed or
not-blocked; reads; writes; processes) and its limitations. The row's
`network` column is 1 when the network was open to the command, including
when no sandbox could close it. The model sees the effective `network` in
every result. No environment values are recorded.

## What each backend guarantees

Enforced means the operating system stops it. Best-effort means it usually
holds but a determined program can get around it. Project content means it
depends on what the project's own files tell its tools to do.

| | Linux, bubblewrap | macOS, Seatbelt | No sandbox (Windows; Linux without bwrap) |
| --- | --- | --- | --- |
| Writes outside the work folder and scratch | enforced: read-only | enforced: denied | **not restricted** |
| The work folder's `.git` | enforced: read-only | enforced: denied | not restricted |
| Reading the home folder, Archivist's profile, caches and database folder, other Libraries, including ones inside the work folder or a toolchain folder | enforced: hidden (empty, read-only tmpfs) | enforced for contents (file-read-data and writes denied); a file's existence can still be checked | **not restricted** |
| The original checkout during a worktree task | enforced: hidden (it is a Library) | enforced for contents | not restricted |
| The work folder of a task that isn't in its own worktree (a reviewer, a delegate, a task before `worktree_start`) | enforced: read-only | enforced: denied | **not restricted** (recorded as a limitation) |
| Toolchain inside the home folder (PATH entries, the prefix above a `bin`, CMAKE_PREFIX_PATH, CARGO_HOME, NVM_DIR, ...) | readable, read-only | readable | readable |
| Credential files in those toolchain folders (`credentials.toml`, `.npmrc`, `.netrc`, ...) | best-effort: masked by name | best-effort: masked by name | not restricted |
| The rest of the system (/usr, /opt, /Applications) | read-only | readable | readable |
| Network | enforced: none unless authorized and asked | enforced: none (local Unix sockets only) unless authorized and asked | **not restricted**; recorded as not-blocked |
| Secrets in the environment | enforced: allowlist | enforced: allowlist | enforced: allowlist |
| Processes and children | enforced: own PID namespace, the tree dies with the job or with Archivist | best-effort: process group; a child that leaves the group can outlive it | Windows: job object (kill on close), best-effort for a child started in the instant before the command joins it; Linux: process group |
| git, gh, sudo, ssh as the program | refused | refused | refused |
| git run by a project script | can read; can't write `.git` | can read; can't write `.git` | **project content**: not stopped |
| Persistence: files a command leaves in the work folder | project content: they run next time a build does | project content | project content |
| Prompt-only | nothing: no rule above relies on the model following instructions | nothing | the build-and-test allowlist is a guard against casual tools, not a sandbox: npm, python and node run whatever the project holds |

### Overlapping folders

The folders a command may use overlap: the work folder (often a repository
inside the home folder), scratch (inside Archivist's profile), toolchain
folders (inside the home folder), and protected folders that can sit inside
any of them: the live database's folder in `backend/data` when Archivist is
developed inside Archivist, a Library inside the repository, Archivist's
profile under `~/.local/share` with `~/.local/bin` on PATH.

`CommandSandbox::rules` resolves them. Every protected folder keeps its own
canonical entry; none is folded into an ancestor, because the ancestor can
be reopened. One rule per folder is applied by depth, so a folder's rule
overrides its parent's whichever grants more: the home folder is hidden, the
repository inside it is reopened, `backend/data` inside that is hidden
again. At one folder the work folder or scratch wins over a protection (a
Library that is the work folder is the work folder), and a protection wins
over a toolchain folder. A toolchain folder only reopens reading where it
was hidden, so one inside the work folder stays writable. A rule is dropped
only when the rules before it already give its folder that access. Both
sandboxes apply the same list: bubblewrap mounts in that order (a hidden
folder is an empty tmpfs, remounted read-only once the mounts inside it
exist), and Seatbelt applies the last matching rule. No combination needs a
refusal: either sandbox can express any depth of alternation.

Before the final audit of PR 217, nested protected folders were dropped as
covered by the home folder, so the work folder or a toolchain folder
reopened them. The before-and-after record is in
`docs/sprints/agent-dexterity.md` ("Final sandbox correction").

What isn't covered anywhere: the work folder itself (a command can read and
change everything in it, and its build scripts run as written); a command
with the network open can send anything it can read; resources (CPU, memory,
disk) are bounded only by the timeout and the log cap. A Git worktree is
never counted as isolation: it separates source, not privileges.

Tests: `core_execution_test.cpp` (`theNetworkOpensOnlyWithThePersonsPermission`,
`withoutASandboxCommandsNeedConsent`, `theSandboxHidesThePersonsOtherFiles`,
`stoppingACommandStopsItsChildren`, `theSandboxConfinesWritesAndNetwork`;
for overlapping folders `aSelfDevelopmentWorkspaceKeepsItsDatabaseHidden`,
`protectedFoldersInsideTheWorkspaceStayProtected`,
`aToolchainFolderDoesNotReopenWhatItHolds`,
`aWorktreeKeepsItsProtectedFoldersAndTheOriginal` and
`protectedFoldersMatchHoweverTheirPathIsSpelled`, which need a sandbox, and
`theConfinementPolicyKeepsProtectedDescendants`, which checks the resolved
policy on every platform but proves nothing about enforcement).
Network checks use a listener on this machine; no external service is
contacted.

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
| `run_command` with `network: true` | also `code.network` (Network for commands), off by default |
| `run_command` where there is no sandbox | also `code.unsandboxed` (Run without a sandbox), off by default |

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
