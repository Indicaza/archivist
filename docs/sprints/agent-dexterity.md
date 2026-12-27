# Agent Dexterity sprint

Zach's brief "The Dexterity Sprint: Agent-Computer Interface, Tools, Skills,
Execution & Continuous Improvement" (2026-12-26). Branch
`claude/agent-dexterity` from main `a536dfd` (PR 216 merged). One
integration PR at the end. This file is the living record: architecture,
evidence, decisions, results and what is left. Keep it current.

## Resume here

1. `git fetch origin && git checkout claude/agent-dexterity`.
2. Read "Status" and "Phases" below; the first unchecked phase is next.
3. Cloud build recipe (Linux container, no Zach machine needed):
   micromamba env `/opt/mm/env` with `qt6-main cxx-compiler sqlite ccache cmake ninja`
   from conda-forge, stub `Qt6Pdf`/`Qt6WebEngineQuick` CMake configs (INTERFACE
   IMPORTED targets) in `/opt/mm/env/lib/cmake`, then
   `cmake -S frontend -B ~/build/fe -G Ninja -DARCHIVIST_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH=/opt/mm/env -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`
   and `PATH=/opt/mm/env/bin:$PATH LC_ALL=C.UTF-8 ninja -C ~/build/fe <targets>`.
4. Local models: llama.cpp `llama-server` built from GitHub; GGUF weights from
   Docker Hub OCI (`ai/qwen3`), see `scripts/` notes in "Local models".

## Status

All phases done, then a corrective pass on Zach's audit of `94949dd` (see
"Corrective pass" below) and a final sandbox correction on the audit of
`edc80d2` ("Final sandbox correction"). PR 217 (to main, not merged). Migrations 41 and
42 are unshipped; 42 repairs development databases that ran an early draft
of 41. Next free migration: 43. Scenarios A–G each have a deterministic
test (see "Scenarios"). Verification of the corrective head is recorded in
the PR body.

### Decisions so far

- **R1. Read tools are core.** Any run with a Library the Agent may read is
  offered the six reads (about 3.6 KB). The old rule ("retrieval found
  something, offer nothing") failed 3 of 6 bench turns. A grounded question
  still gets one tool round (G8 kept), so cost stays bounded.
- **R2. Deferred, not hidden.** Everything the Agent may use but the message
  didn't point at is `deferred` and reachable with `tools_find` in one call;
  `withheld` (permission, unavailable, consumer) is never findable. Workspace
  tools are no longer sent on every turn: `workspace_compose` is deferred on
  a turn that isn't about the workspace.
- **R3. Profiles, not per-model hacks.** `frontier`, `standard`, `compact`
  set tool count, definition bytes, result size, rounds, parallel calls,
  strict schemas, and whether guidance and examples go in descriptions.
  `ARCHIVIST_TOOL_PROFILE` or the agent's `toolProfile` generation setting
  overrides.
- **R4. Examples are checked.** `validateCatalog()` runs each example through
  its tool's parser; invalid-input errors return the example.
- **R5. Legacy `providerTools(Availability)` never offers `tools_find`** (no
  resolution behind it); TaskExecutor still uses it until phase 7.
- **R6. Commands are argv-only jobs in a sandbox, behind `code.execute`.**
  No shell strings, no `git`/`gh`/`sudo`/`ssh` through `run_command`; bwrap
  (Linux) or sandbox-exec (macOS) with the work root writable, network off by
  default and an allowlisted environment (secret-like names dropped). Where
  neither exists only a short allowlist of build/test programs runs, and the
  result says `isolation: none`. A worktree is never described as a sandbox.
- **R7. Skills are data, chosen deterministically.** Agent Skills packages
  from built-in, user, imported and Library sources; untrusted text
  (imported, Library) is listed only when assigned or invoked, and framed.
  Auto mode lists a skill only from a 3-point match (name words count
  twice), so greetings and one-word overlaps list nothing and ordinary chats
  are unchanged. Runs pin the hash they listed; a pinned skill that changed
  is withheld. See `frontend/src/Core/Domains/Skills/SKILLS.md`.
- **R8. Tasks never block on commands.** A task's `run_command` returns at
  once; the runner holds the round (no model request) until the job's
  completion event, then sends the final outcome. A round costs one request
  however long the build runs, and nothing polls.
- **R9. Autonomous means its own branch, not a sandbox.** `code.worktree`
  ("Work on its own branch", off by default) lets a delegated task make a
  worktree and branch, edit there directly and commit there; it never pushes
  or merges, and chats never get these tools. Commands in the worktree run in
  the same sandbox as anywhere else.
- **R10. Reviewers check the branch, not the story.** Review context carries
  job records and a Git report read at review time; a reviewer scoped to the
  same Library reads and runs checks in the worker's worktree, read-only.
- **R11. Budgets trim tools, not families** (see the real-model section).
- **R12. Git questions get Git reads, not commands.** "What changed since
  the last commit" routed to `run_command` (Qwen3-4B then had no `git_diff`
  and said it couldn't tell). The Git and command patterns are now apart;
  Git reads are the lead tools of the git family.
- **R13. Candidates are inactive until a person promotes them.** The
  Toolsmith writes a candidate skill only for a request a person approved;
  the Lab judges it against the current skill on the dataset; promotion is
  a person's button (and a built-in replaced is exported, never
  overwritten in the app bundle). Agents can't grant, install or activate
  anything. See `frontend/src/Core/Domains/Improvement/IMPROVEMENT.md`.
- **R14. Required tools are never trimmed.** When skills are listed the
  prompt tells the model to call `skills_load`, so the resolver offers it
  (state `offered`, reason `required`) whatever the budget. Qwen3-4B on the
  compact profile was told to load skills it had no tool for.
- **R15. MCP at the edge, read-only by default.** Connected servers are
  listed by the person in a file no AI tool writes; only tools marked
  read-only (or allowed by name) become `mcp_*` tools, behind
  `integrations.use`; servers start with a scrubbed environment; results
  are untrusted text. Archivist's own server is stdio-only and scoped to
  one folder. Code Mode is deferred (no isolate runtime). See
  `frontend/src/Core/Domains/Mcp/MCP.md`.
- **R17. A repeated read isn't run again.** In a chat reply, the same read
  with the same input gets a short "already above" note (until something
  with side effects runs). Small models re-read the same file; the second
  copy cost tokens and a round's context.
- **R16. A command's call is not its outcome.** A task's earlier-work list
  shows each command with its job's status, so a crash mid-test reads
  `interrupted`, never `completed`.

## Corrective pass (audit of 94949dd, 2026-12-27)

Each finding was confirmed with a test that failed first; the before and
after output is in the project's evidence folder
(`agent-dexterity/evidence/`).

| § | Finding | Result | Correction | Regression test |
| --- | --- | --- | --- | --- |
| 2 | Git tools read outside a nested Library | confirmed | `GitWorktrees::Scope`: every Git read, commit and review report is limited to the Library's folder | `core-execution-test` gitToolsSeeOnlyTheLibrarysFolder, `core-task-runner-test` aSubfolderTaskKeepsItsGitToItsFolder |
| 3–7 | The model's `network` flag decided the network; no consent for running without a sandbox; home folder and other Libraries readable; children outlived cancel | confirmed | `CommandSandbox::decide`: requested vs authorized vs effective, recorded as `policy`; permissions `code.network`, `code.unsandboxed`; hidden roots (home, profile, every Library, the original checkout); Windows job object | `core-execution-test` theNetworkOpensOnlyWithThePersonsPermission, withoutASandboxCommandsNeedConsent, theSandboxHidesThePersonsOtherFiles, stoppingACommandStopsItsChildren |
| 8–10 | Toolsmith evaluation existed only in tests | confirmed | `Toolsmith::startEvaluation` creates a Lab run; `reconcile` reads the Lab's records into the request; Toolbox Evaluate / Open in Lab | `core-improvement-test` aCandidateSkillIsEvaluatedAndOnlyAPersonPromotesIt, `toolbox-store-test` anEvaluationReachesTheCardThroughTheLab |
| 11–12 | Promotion ignored completeness and verdict | confirmed | `Toolsmith::eligibility`: blockers and person-only decisions, enforced by `promote` | `core-improvement-test` promotionNeedsACompleteValidComparison (17 rows) |
| 13 | Job registry unbounded; limit check racy | confirmed | slot taken under the registry lock; finished jobs evicted | `core-execution-test` theJobRegistryStaysBounded |
| 14 | A task's commands wrote its work folder outside its own worktree (reviewer, delegate, before `worktree_start`) | confirmed | work folder read-only there (bwrap `--ro-bind`, Seatbelt write deny); `workWritable` in the policy | `core-execution-test` aTaskWritesOnlyInItsOwnWorktree |
| 14 | Reviewer can't tell committed, uncommitted and failed work apart | disproved | the report already separates commits, uncommitted files and job statuses; now asserted | `core-task-runner-test` aTaskFixesABugOnItsOwnBranch |
| 15 | A Library skill could show another Library's files through links | confirmed | skills folder must resolve inside the Library; linked package folder or `SKILL.md` invalid; Lab copies regular files only | `core-skills-test` aLibrarySkillHoldsOnlyItsLibrarysFiles |
| 15 | A later MCP refresh widened access; a server turned off kept answering | confirmed | `trustedReadOnly` fixed at the first refresh; each call re-reads the file | `core-mcp-test` aServerCantWidenWhatThePersonTrusted |
| 17 | Migration 41 on a populated schema-40 profile | verified | rows, keys, permission levels, indexes, integrity and foreign keys kept; restart applies nothing | `core-database-test` aPopulatedV40DatabaseKeepsEveryRecordThroughTheAgentTables |
| 17 | Development databases at an early draft of 41 | confirmed | migration 42 repairs them; the runner no longer runs half a skipped statement | `core-database-test` aDevelopmentDatabaseFromAnEarlyDraftOf41IsRepaired |
| 19 | No visible evidence of how a command ran | added | the chat work line says "with network" or "without a sandbox" | `scripts/test-chat-workspace.mjs`, `core-ai-runtime-test` aChatRunsACommandAndRecordsIt |

Model-facing impact (§16): the recorded Qwen3-4B results stand
(dev 0.714/0.714 correctness and tool selection; held-out 0.200 vs 0.400,
tool selection 0.600/0.600, five cases, run once, inconclusive). No
recorded trial asked for the network, so none would now be refused on
Linux or macOS. Without a sandbox, `tools-skills-local.yaml` would need
`code.unsandboxed` for its `run_command` cases.

## Current architecture (verified against source at a536dfd)

```text
chat reply  ChatRunJob (ai_runtime.cpp, 4,210 lines)
            planTools(): English regexes decide which tool families exist this turn
            → AITools::providerTools(Availability)  (ai_tools_catalog.cpp)
            → AITools::permittedTools(agent permissions)
            → provider request (OpenAI Responses or Chat Completions), parallel_tool_calls=false
            → for each call: AITools::execute (ai_tools.cpp) → ai_tool_executions + tool.* run events
delegated   TaskRunner (task_runner.cpp) polls every 1 s, rounds capped at 6
task        → TaskExecutor::toolsFor: the six Library reads + agents_delegate only
            → TaskExecutor::execute: its own parse/permission/run/record path → agent_task_tool_calls
```

- **Tool registry**: `AITools::Definition` {id, name, description, permission
  (risk label), executionMode, schema, parse, run, summarizeInput,
  summarizeOutput}. 29 tools in 8 families; families from other domains
  register through `registerToolFamily`. Contract snapshot test pins every
  definition. Permissions are the Agent permissions (PR 211), one per
  execution mode.
- **App capabilities** (`Capabilities/capabilities.json`): a separate
  registry of human-facing actions for lessons and `help_capabilities`; live
  state is reported by QML twice a second.
- **Workspace**: `workspace_*` tools reach the UI thread through
  `Workspace::Gateway`; a background conversation's changes are staged as
  suggestions. `workspaceCommand()` already answers some layout requests with
  no model call.
- **Edits**: proposal tools never write; a person approves; transactions are
  atomic with SHA-256 preconditions and verified undo. `patch_file` takes the
  complete new file content.
- **Execution of programs**: none. No AI tool can run a command, a build, a
  test or Git. Git and worktrees exist only for the human UI
  (`Worktrees/git_worktrees`); terminals are PTYs for people.
- **Skills**: none.
- **Model profiles**: none; one presentation for every provider and model.
- **Evaluation**: the Intelligence Lab runs real chat turns through a
  limit-enforcing gateway with scripted or local models; tool metrics are
  limited to `tool-success`.

## Verified deficiencies (with evidence)

| # | Deficiency | Evidence |
| - | - | - |
| D1 | Library reads cost O(Library size) per call. `resolveLibraryFileId` and `list_directory`/`search_filenames` load the whole catalog into QVariantMaps every call. | Bench: 402 files → read p50 7.5 ms; 4,002 files → read_file_range p50 84 ms, read_file_ranges 157 ms, list_directory 91 ms. callgrind: `LibraryFileRepository::files` 38% of all instructions, QMap inserts 22%. `search_library` (FTS) stays 1.4 ms. |
| D2 | Tool availability is decided by English regexes. When retrieval finds anything, the model gets **no tools at all** unless the message matches "verify/use the tools/test the tools". | Bench turn "Which folders under src have the most files?": 0 tools offered, the scripted model's tool call is dropped and the run fails "returned an empty response". |
| D3 | Edit requests are missed when phrased with unlisted verbs. "Change the retry limit in config/network.yaml to 5." offers no proposal tools ("change" is not in `explicitLibraryMutationPattern`). | Bench turn 4: 0 tools, run fails. |
| D4 | Misrouting: "Where is the network retry limit configured?" offers the four `help_*` tools (1,144 tokens of definitions) because "where is" matches the help pattern, while the Library tools are withheld. | Bench turn 1. |
| D5 | One tool round when initial retrieval found sources (`m_maximumToolRounds = 1`), six otherwise, unrelated to the task. | ai_runtime.cpp planTools. |
| D6 | `parallel_tool_calls` is always false, so independent reads cost one model round each. | Every request body. |
| D7 | Large definitions: the whole catalog is 32,310 bytes (~8k tokens); `workspace_compose` alone 4.9 KB, `agents_draft` 3.7 KB. Descriptions are one-liners without when-to-use / when-not guidance. | Bench catalog. |
| D8 | Two execution engines. `TaskExecutor::execute` duplicates parse/permission/run/error translation of `AITools::execute` with different error shapes and records, and offers delegated tasks only six read tools. | task_executor.cpp vs ai_tools.cpp. |
| D9 | No way to act: no command, build, test, Git, worktree or verification tool for any agent. | Catalog. |
| D10 | Whole-file `patch_file` makes a model re-emit every unchanged line (expensive, error-prone for small models; a typo anywhere corrupts the file). | ai_tools_mutation.cpp. |
| D11 | Results are full JSON; no artifact references, no compaction beyond a context-assembly character cap. | ai_runtime.cpp roundFinished. |
| D12 | Polling: TaskRunner ticks every 1 s; Capability live state is reported every 500 ms. | task_runner.h, Capabilities README. |
| D13 | No record of why a tool was offered or withheld; Observatory shows only tool ids. | `tools` traces carry names only. |

Not a cause (measured): executor bookkeeping (insert + two updates + events)
is under 1.5 ms (`search_library` end to end 1.4 ms); Archivist's own time per
round against an instant provider is 20–50 ms, dominated by context
preparation, not tools. Real latency is model inference and round count.

## Baseline measurements (a536dfd, Linux container, 4 cores, Debug build)

`core-tool-bench-test` (`frontend/tests/core_tool_bench_test.cpp`); raw JSON
in `docs/sprints/agent-dexterity/baseline-402.json` and `baseline-4002.json`.

| Tool | 402 files cold / p50 / p95 ms | 4,002 files cold / p50 / p95 ms | Output bytes |
| - | - | - | - |
| list_directory | 10.5 / 8.2 / 12.6 | 132 / 91 / 117 | 3,282 |
| search_filenames | 11.9 / 11.5 / 12.2 | 83 / 83 / 103 | 231 |
| search_library | 2.2 / 1.6 / 1.8 | 3.2 / 1.4 / 2.7 | 438 |
| read_file | 12.2 / 7.6 / 11.9 | 93 / 78 / 105 | 8,482 |
| read_file_range | 7.7 / 7.5 / 9.3 | 126 / 84 / 119 | 2,466 |
| read_file_ranges (2) | 21.9 / 21.7 / 23.0 | 151 / 157 / 189 | 2,203 |

| Turn (402 files, default Agent) | Tools offered | Definition bytes | Outcome |
| - | - | - | - |
| Where is the network retry limit configured? | help_* ×4 | 4,577 | answered from retrieval |
| Which folders under src have the most files? | none | 0 | failed (tool call dropped) |
| Read config/network.yaml and the files that use it, then summarise. | none | 0 | failed |
| Change the retry limit in config/network.yaml to 5. | none | 0 | failed |
| Open a terminal beside the editor. (no gateway in the test) | 6 Library reads | 2,993 | answered |
| Thanks, that's all for now. | 6 Library reads | 2,993 | answered |

Real-model baseline: see "Experiment results" (local Qwen3 through the Lab).

## Research notes (primary sources, read 2026-12-26)

- **SWE-agent ACI**: a small set of purpose-built commands with concise
  feedback beats raw shell; edits are linted and rejected when they break
  syntax; viewers show windows of ~100 lines; searches summarise instead of
  dumping. Adopted: windowed reads with line numbers, search with capped,
  counted results, edit tool that validates and explains failures.
- **mini-SWE-agent**: bash-only works for strong models because the model
  carries the procedure. We need small local models to work, so typed tools
  plus skills, not one shell tool. Rejected as the default; a bounded
  `run_command` exists for genuine commands.
- **Anthropic, Writing tools for agents**: consolidate related operations,
  namespace, return high-signal fields, paginate/truncate with guidance,
  actionable errors, evaluate with realistic multi-step tasks and held-out
  sets. Adopted throughout (errors carry `hint` and valid examples).
- **Anthropic, Advanced tool use**: tool search with deferred loading, tool
  use examples, programmatic tool calling. Adopted: deferred families with
  a `tools_find` discovery tool that activates what it finds; one example per
  tool for small-model profiles; `tools_batch` as the structured composition
  primitive (Code Mode's safe subset).
- **Anthropic, Context engineering / evals**: context is a budget; outcome-
  based grading of final state, not of the tool path; pass@k for
  nondeterminism. Adopted in the Lab tools benchmark.
- **Agent Skills (agentskills.io)**: SKILL.md with `name` (≤64, a-z0-9-),
  `description` (≤1024), optional `license`, `compatibility`, `metadata`,
  `allowed-tools`; progressive disclosure (metadata ~100 tokens, body < 5k
  tokens, resources on demand). Adopted as the package format; Archivist
  extensions live under `metadata` (`archivist.*` keys).
- **SkillsBench**: curated skills help most on procedural tasks and can hurt
  when generic; self-generated skills don't help. Adopted: every built-in
  skill is evaluated with and without activation; skills that don't help are
  cut.
- **MCP**: JSON-RPC 2.0 over stdio; `initialize`, `tools/list`, `tools/call`.
  Adopted as an adapter boundary only.
- **Cloudflare Code Mode**: models write code against a typed API in a
  sandbox. Deferred: no isolated script runtime yet; `tools_batch` gives
  composition with the same permission checks.
- **Aider edit formats**: search/replace blocks are the most reliable format
  across models; whole-file for small files and weak models. Adopted:
  `edit_file` takes exact search/replace pairs; `patch_file` stays.
- **OpenAI shell/skills/compaction**: skills as mounted folders, shell with
  compact output, compaction of long transcripts. Adopted: command output to
  artifacts with an error summary, artifact reads on demand.

## Proposed architecture

One capability system in the AI domain, used by every consumer:

```text
Definition (canonical)  id, family, version, description, guidance (use / don't),
                        schema, parse, run, traits (side effects, concurrency,
                        latency, idempotent, undo), example, provenance
Registry                ai_tools_catalog.cpp: built-in + registered families + MCP
Resolver                AITools::resolve(request) → offered / deferred / withheld,
                        each with a reason; deterministic, no model call
Presenter               AITools::present(tools, ModelProfile) → provider JSON
Engine                  AITools::invoke(): parse → policy → run → result shaping →
                        one Recorder (chat: ai_tool_executions; task:
                        agent_task_tool_calls) → artifacts for large output
Jobs                    long-running commands on their own thread; completion
                        events wake the waiting turn; restart marks them interrupted
Skills                  Core/Domains/Skills: SKILL.md packages, trust, versions,
                        progressive disclosure through skills_load / skills_read
```

Details and decisions are added below as each phase lands.

## Phases

- [x] 1. Audit and baseline (this document, `core-tool-bench-test`).
- [x] 2. Contracts: traits, guidance, examples, model profiles, presenter.
- [x] 3. Shared engine, resolver, discovery (`tools_find`), artifacts, compact results; fix D1–D8.
- [x] 4. Engineering tools: `edit_file`, Git, commands and jobs with isolation, worktrees, verification evidence.
- [x] 5. Native app operations and fast paths (Scenario A: `nativeFastPathsNeedNoModel`).
- [x] 6. Skills registry, built-in skills, agent assignment, context budgets (UI in phase 11).
- [x] 7. Delegated agents and swarms on the shared engine; Scenario C and D.
- [x] 8. Lab tools benchmark, Observatory, local-model experiments.
- [x] 9. Quartermaster and Toolsmith.
- [x] 10. MCP adapter (client and narrow server).
- [x] 11. UI: capability management, agent editor skills, activity feedback; screenshots.
- [x] 12. Scenarios A–G, final regression, architecture audit, PR (#217).

## Acceptance criteria

- No tool call is dropped because routing guessed wrong; an authorized tool is
  always offered or discoverable in one call.
- Native reads within 50 ms p95 at 4,000 files (baseline 84–189 ms).
- Chat and delegated tasks run tools through one engine and one policy.
- Agents can build, test and inspect Git in an isolated worktree with
  executor-produced evidence; nothing merges or pushes.
- Skills load progressively and are evaluated with and without activation.
- Lab measures selection, validity, outcome, rounds, latency and tokens on a
  fixed dataset with held-out cases, with real local-model results.

## Experiment results

### Resolver checkpoint (bench, 4,000 files, FakeOpenAI)

| | Baseline a536dfd | After resolver |
| --- | --- | --- |
| Turns completed (of 6) | 3 | 6 |
| Tools on a plain question | 0 | 7 (6 reads + `tools_find`), 3.6 KB |
| Tools on "Change … to 5" | 0 edit tools | 12 (reads + 5 proposals + find) |
| Full catalog sent when everything allowed | 32.3 KB | bounded by profile (24 KB standard, 9 KB compact) |
| read_file_range p50 | 84 ms | 1.5 ms |
| list_directory p50 | 91 ms | 15.7 ms |
| search_filenames p50 | 83 ms | 5.2 ms |

### Real local model in the real app (Qwen3-4B Q4, llama.cpp, 4 CPU cores)

A chat with code.execute on a pytest fixture ("Run pytest on this project
and tell me which test fails and why"), seeded headless, then shown in the
app (`screenshots/chat-work-line-qwen3.png` in the project files). Three
runs found three bugs that the deterministic tests had missed, because they
only checked which tools were offered:

1. The compact profile (10 tools) deferred the whole execute family before
   Git, so the model got `git_*` and no `run_command`. Fixed (R11 below).
2. The runtime read the run folder from `workspace.workspaceRoot`; the run
   record calls it `workspace.root`, so no chat command ever had a folder.
3. `ai_tool_executions` refused the `local-execution` level; migration 41
   rebuilds it.

After the fixes the model called `project_commands`, then `run_command`
(bwrap, 286 ms, exit 1), and named `test_subtract` with the right cause.
One run of the same request without "pytest" answered from retrieved text
without running anything: small models still need the explicit ask.
Remaining gap: with `-q -q` pytest prints no summary line, so no counts.

- **R11 (detail). Budgets trim tools, not families.** Over budget, the least
  central asked family loses its non-lead tools first (`Traits::lead`:
  run_command, project_commands, git_status, git_diff).

### Lab tools benchmark (Qwen3-4B Q4, llama.cpp `-np 1`, 4 CPU cores)

Experiment `lab/experiments/tools-skills-local.yaml`, dataset
`archivist-tools` v1 (7 dev cases, 5 held-out, Git fixture Libraries),
variants "Skills off" and "Skills listed automatically", 1 repetition.
Real model, real tool loop, deterministic judges (tool-selection,
answer-correctness, required-facts).

| Run | Variant | Correctness | Tool selection | Verdict |
| --- | --- | --- | --- | --- |
| Before fixes (`lab-20261226T214703-f345ff`, dev) | Skills off | 0.571 | 0.571 | |
| | Skills auto | 0.714 | 0.571 | worse (efficiency) |
| After R12, R14 (`lab-20261226T222616-298117`, dev) | Skills off | 0.714 | 0.714 | |
| | Skills auto | 0.714 | 0.714 | worse (efficiency only: +164 context tokens, same quality) |
| Held-out, once (`lab-20261226T225125-05e7ae`, 5 cases) | Skills off | 0.200 | 0.600 | |
| | Skills auto | 0.400 | 0.600 | no clear difference |

Held-out (run once, now spent): `tools-untracked` was right in both
variants (`git_status`); `tools-divide-zero` was answered correctly from the
file but judged on wording. The two real misses, `tools-tests-pass` and
`tools-diff-file`, were offered the right tools (`run_command`,
`project_commands`; `git_diff`, `git_status`) and the model answered from the
pre-retrieved file text instead ("the evidence doesn't include test
results"). So routing is no longer the bottleneck; a small model trusting
retrieved text over current state is. Not tuned against this set. Roadmap:
for state questions (tests, diffs, status) skip pre-retrieval or say that
file text isn't the current state, then judge on a fresh held-out set.

The improvement on dev is the routing fix (R12): `tools-uncommitted-change` went
from "I can't determine that" to `git_status` + `git_diff` and the right
answer. Listing skills didn't change quality for a 4B model on these
cases; it costs about 160 tokens a turn. Dev results are exploratory (the
dev cases were read while diagnosing). Zero tool failures, invalid calls,
budget violations or leaks in either run. Latency is CPU-bound (about
100 s a trial) and not comparable to a GPU or a cloud model.

## Scenarios

| | What | Evidence |
| --- | --- | --- |
| A | Native operations without a model | `core-ai-runtime-test` nativeFastPathsNeedNoModel; screenshot `fast-path-last-test-log.png` |
| B | Chat runs the tests and explains the failure | real Qwen3-4B in the app (above); `core-ai-runtime-test` command tests |
| C | A delegated task fixes a bug on its own branch | `core-task-runner-test` aTaskFixesABugOnItsOwnBranch |
| D | A reviewer checks the worker's branch | `core-agent-harness-test` (eed424f) |
| E | Skills with and without activation | Lab benchmark above; `core-skills-test`; `core-ai-runtime-test` skillsArePickedFromTheAgentSettingAndTheMessage |
| F | Capability improvement end to end | `core-improvement-test` (finding → request → candidate → Lab verdict → promotion by a person); Tools and Skills view screenshots |
| G | Interruption and recovery | `core-task-runner-test` aCrashWhileACommandRunsLeavesNoClaimedResult, aRestartRecoversWhatWasRunning, quittingTheAppCheckpointsRunningWork; `core-execution-test` jobsFromAnEarlierProcessBecomeInterrupted |

## Rejected approaches

- Listing every skill on every turn (the usual progressive-disclosure
  default): about 1.5 KB of catalog on every chat turn and the skills tools
  offered to "hi"; with a 4B local model that is noise. Replaced by the
  match threshold (R7).
- A single-point word match for auto skills: "Verify it in the library"
  listed `verify-solution` and "Test the library tools" listed
  `write-regression-test` (caught by `toolPlanFollowsTheRequest`).

## Final sandbox correction (audit of edc80d2, 2026-12-27)

Finding (P0): nested protected folders lost their protection once the work
folder or a toolchain folder reopened the folder around them.
`CommandSandbox::confinement` folded every protected folder into its
outermost ancestor (`outermost()`), so with the repository inside the home
folder, `backend/data` (the live database) and a Library inside the
repository were dropped as "already hidden by the home folder", and the
work folder's bind mount (Seatbelt: its allow rule) reopened them. A
toolchain prefix did the same: `~/.local/bin` on PATH reopened
`~/.local`, and with it a profile in `~/.local/share`.

Confirmed on Linux (bubblewrap) by five native tests written first. On the
old code a sandboxed command in the synthetic repository read
`archivist.db`, its `-wal` and `-shm`, `provider-settings.json` and the
nested Library, and wrote into both; the toolchain case read the profile
and a protected folder inside an SDK. Output in
`agent-dexterity/evidence/nested-protection-before-after.txt`.

Correction: `CommandSandbox::rules` keeps one canonical rule per folder
(protected, work, scratch, toolchain, `.git`) and orders them by depth, so a
deeper rule always overrides its parent; a rule is dropped only when what
comes before already gives that access (see EXECUTION.md "Overlapping
folders"). bubblewrap mounts in that order and remounts each hidden tmpfs
read-only at the end, so writes into a protected folder are refused rather
than landing in an empty tmpfs; Seatbelt emits the same order (the last
matching rule wins) and now denies writes in a hidden folder explicitly.
Paths that don't exist yet resolve through their nearest existing folder, so
a link above them still leads to the real folder.
`CommandJobs::protectedFolders` is the production collection, shared by
`start` and the policy test. No migration, no new permission, no refusal
code: both sandboxes can express every combination.

| Case | Test (`core-execution-test`) | Needs a sandbox |
| --- | --- | --- |
| A, C: Archivist inside Archivist (live database in `backend/data`, a Library in the repository, the rest of the home folder) | aSelfDevelopmentWorkspaceKeepsItsDatabaseHidden | yes |
| B: protected siblings at several depths inside the work folder | protectedFoldersInsideTheWorkspaceStayProtected | yes |
| D: toolchain folders (an SDK prefix, `~/.local`) | aToolchainFolderDoesNotReopenWhatItHolds | yes |
| E: a task's own worktree and a reviewer of it | aWorktreeKeepsItsProtectedFoldersAndTheOriginal | yes |
| F: spaces, non-ASCII, `./` and `..`, repeated and overlapping roots, links, letter case and Unicode normalisation where the file system ignores them | protectedFoldersMatchHoweverTheirPathIsSpelled | yes |
| G: the resolved policy and the bwrap and Seatbelt text it produces | theConfinementPolicyKeepsProtectedDescendants | no (runs on Windows; not proof of enforcement) |

Behaviour change: a registered Library inside the work folder is now hidden
from that work folder's commands, like any other Library.

## Outstanding limitations

- MCP: stdio servers only (no Streamable HTTP client yet); no resources or
  prompts; tool lists refresh by hand and take effect at the next start;
  `input_required` results fail the call. Code Mode not built.
- Identical repeated reads are caught in chats only (R17); delegated tasks
  still run them again.
- Skills listed automatically showed no quality gain with Qwen3-4B; only one
  repetition per case, so small effects are invisible.
- Windows has no command sandbox: commands run only for an Agent allowed
  "Run without a sandbox", with the build-and-test allowlist, reported as
  `isolation: none` and network `not-blocked`. A read-only work folder for
  tasks outside their worktree is recorded there but not enforced.
- A hidden folder's files can still be checked for existence under macOS
  Seatbelt; only their contents are unreadable.
- Protected folders are resolved when a command starts: one created while
  it runs (a new Library, a database moved there) isn't hidden from that
  command.
- On Windows the overlapping-folder policy is computed and tested
  (`theConfinementPolicyKeepsProtectedDescendants`) but nothing enforces it.
- A Git worktree separates sources; it is not a security sandbox.
