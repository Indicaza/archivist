# RFC: Agent intelligence foundation

Status: first slice implemented (schema 27). Owner: Orchestration. Read with [ORCHESTRATION.md](ORCHESTRATION.md), which records the task runtime this builds on, and [agents/README.md](../../../../../agents/README.md), the authoring guide for personalities and harnesses.

## Why

Archivist is moving from a chat app with tools to an environment of persistent Agents that delegate, use real tools, review each other and keep working when no window is open. The long-term goal is that Archivist can work on Archivist: inspect the code, delegate, build candidates, run Observatory experiments and judge the results by evidence.

This RFC does not build that. It fixes the atoms underneath it, **Agents and the connections between them**, and proves they cooperate through the real runtime: a coordinator delegates, a worker runs an approved tool, a reviewer checks the evidence, and the coordinator resumes from it.

## What exists (audit of main at bd92397, December 2026)

| Area | Where | Reused as |
| --- | --- | --- |
| Agent definitions and policies | `Agents/agent_repository`, `agent_policy`, `agent_schemas` | the Agent identity row and its permission catalogue |
| Immutable versions | `Agents/agent_versions` | the locked definition a member runs |
| Durable tasks | `Orchestration/agent_tasks` (schema 26) | the session: one unit of work, with tree, budget, attempts, events |
| Assignment v1, Result v1 | `Orchestration/task_contracts` | the structured messages agents exchange (extended with `tool_call` artifacts) |
| Task runner | `Orchestration/task_runner`, `task_model`, `task_service` | the execution loop, now with tools and continuations |
| Chat tool loop and tools | `AI/ai_runtime`, `AI/ai_tools*` | the Library read tools, run through the same `Definition`s |
| Chat task tools | `Orchestration/task_tools` (`tasks_*`) | unchanged: how a Chat assigns root tasks |
| Libraries | `Libraries/` | memory scopes |
| Observatory | `Observatory/live_events` | spans for task tool rounds; task events for durable history |
| Worktrees | `Worktrees/` | not used yet (Phase 3 in ORCHESTRATION.md) |

**Verified gap.** `task_runner.h` on main said "One round per task for now: no tools". That was still true: a delegated task got one model request with no tools, so it could only assert, never act, and there was no way for a task to delegate or to wait for delegated work. The primary Chat had the full tool loop; tasks had none. This slice closes that gap.

**Open pull requests.** #197 (conversational Agent drafting) and #198 (playground) are open against main. This change doesn't depend on them. They touch `agent_tasks.{h,cpp}`, `ORCHESTRATION.md` and `frontend/CMakeLists.txt` too, so whichever lands second needs a small rebase; nothing conflicts in design (a playground trial is an ordinary task and gains tools under the same grants).

## Concepts and contracts

| Concept | What it is | Stored as |
| --- | --- | --- |
| Agent definition | a reusable, versioned template: engine, personality, policy, context compiler | `agent_versions` (immutable snapshot of an `agents` row) |
| Agent identity | a persistent individual with its own history and relationships; its model can change | `agents.id`; a harness reuses the same Agent for the same member across runs |
| Agent session | one execution of work | `agent_tasks` row, its events, tool calls and money |
| Connection | who may ask whom for what, what flows back, and under which review | a harness `connections[]` entry, snapshotted per run in `agent_harness_runs.spec_json` |
| Harness | a fixed organisation: members, connections, objective, limits | a JSON file (`archivist.harness` v1), validated by `harness_spec` |

An Agent is **engine + identity + tools + memory**, and nothing about engineers, reviewers or companions is a subclass. Behaviour comes from configuration:

| Axis | Today | Later |
| --- | --- | --- |
| Engine | `generation` (provider, model, controls) | per-turn model routing |
| Identity | personality asset (`agents/personalities/*.md`) + `profession` | personality revisions proposed from conversations |
| Tools | `policy.permissions` → executor grants | per-capability grants, MCP tools |
| Memory | Library scopes bound per harness | private and shared memory Libraries, need-to-know retrieval |
| Autonomy, connection flexibility | fixed by the harness's connections | adaptive pools (below) |
| Lifecycle | task ends when its result is accepted | long-lived identities with standing sessions |

### Layers of what an Agent is told

Kept separate on purpose (`TaskPrompt::Turn`):

```text
personality and role      the definition's systemInstructions (from a personality file)
runtime rules             task_prompt.cpp: how to use tools, cite evidence and answer
tool contracts            the provider tool list, from the executor's grants
collaborators             harness_runs: who it may delegate to and what they can do
delegated results         harness_runs: what came back, executor evidence apart from claims
the work                  Assignment v1
```

A personality file can't carry permissions or tools: unknown header keys are refused.

### Structured messages and A2A

Agents exchange Assignment v1 and Result v1, never transcripts. The contracts map onto [A2A](https://a2a-protocol.org/) so an adapter can expose a member later without changing the runtime:

| A2A | Archivist |
| --- | --- |
| AgentCard (name, skills, capabilities) | harness member + the `capabilities` its connections advertise |
| Task (id, contextId, status, artifacts) | `agent_tasks` (id, `rootTaskId`/`harnessRunId`, status, Result artifacts) |
| TaskState submitted / working / input-required / completed / canceled / failed / rejected | queued / running / waiting_input / completed / cancelled / failed / failed (rejected) |
| Message with Parts | Assignment v1 (sent), Result v1 (returned) |
| Artifact | Result `artifacts[]`, each with executor provenance |
| push notification instead of polling | park and continue (below) |

No local Agent runs a server. A2A is a boundary format for later interoperability; MCP stays the route for external tools and context.

## Module responsibilities

| File | Owns |
| --- | --- |
| `Agents/personality_assets.{h,cpp}` | parsing and hashing personality files; what part of a definition they set |
| `Orchestration/harness_spec.{h,cpp}` | `archivist.harness` v1: validation with field-named errors, defaults, spec hash, connection queries |
| `Orchestration/harness_runs.{h,cpp}` | launching a run (bindings, identities, locked versions), `agents_delegate`, review gates (`reconcile`), prompt sections, the run report |
| `Orchestration/task_executor.{h,cpp}` | which tools a task may call, running them, the executor record, provenance of results |
| `Orchestration/task_runner.{h,cpp}` | turns and rounds, the tool loop, parking, continuations, shutdown strategies |
| `Orchestration/agent_tasks.{h,cpp}` | task state: `awaitDelegates`, `suspend`, runtime-attached sub-tasks, locked versions, events |
| `Orchestration/task_prompt.{h,cpp}` | the request, in layers |
| `tools/archivist-harness/main.cpp` | developer CLI: validate or run a harness file |
| `agents/` (repository root) | personality and harness files people edit |

Dependencies stay within Core: Orchestration includes Agents, AI (tool definitions), Libraries and Observatory; nothing includes Orchestration back.

## Execution and communication lifecycle

```text
launch      harness file → HarnessSpec::parse → bindings checked → each member's Agent built or reused,
            version locked → run + members recorded → coordinator's root task queued
turn        runner starts the task (attempt, or continuation of the same attempt)
round       price → reserve → model request with the task's tools → settle
tools       executor checks the grant on every call, runs it, records summary + SHA-256, returns output
delegate    agents_delegate: connection checked, sub-task created with the target's locked version,
            intersected permissions, the target's memory scope, review required if a reviewer exists
park        a turn that created delegated work ends at once: running → waiting_dependencies
            (awaiting_delegates). No requests, no tokens while it waits
review      a reviewed member's result waits in reviewing; reconcile attaches a review sub-task for the
            reviewer; its verdict accepts, requests changes (≤ maxRounds) or rejects
wake        the last sub-task finishing queues the parent (delegates_finished), in the same transaction
continue    the parent's next turn gets "Results from work you delegated": Archivist's status lines,
            review verdicts and executor records, kept apart from the delegates' own claims
answer      Result v1 submitted; the root completing completes the run
```

**Evidence.** The executor records every call (`agent_task_tool_calls`). `TaskExecutor::provenance` marks each artifact `executor` (it matches a completed call of that task, by call id or by the Library path a read returned) or `asserted`. The reviewer and the coordinator see both labels; the model never decides which is which.

**Enforced by code, not prompts:** tool grants per call; delegation only along connections; permissions never widen (spec validation and `createTask`); memory scope is the task's Library and nothing else; budgets and attempt limits (unchanged from schema 26); review gates; `maxTasks` per run.

## Persistence and recovery

Schema 27 (`Migrations/0027.sql`) adds `agent_tasks.harness_run_id` and `member_id`, `agent_task_tool_calls`, `agent_harness_runs` and `agent_harness_members`. Tool outputs are stored as the tool's summary and a hash, never content.

| Situation | Behaviour |
| --- | --- |
| crash | unchanged: `recoverInterrupted` requeues running tasks (counting the attempt) and charges money in flight as an estimate |
| shutdown, Immediate | running tasks and their subtrees are cancelled |
| shutdown, Checkpoint | requests aborted, tasks `suspend`ed: queued (or parked, if they have delegated work out), money in flight charged as an estimate, the next start continues the same attempt |
| shutdown, Graceful | nothing new is claimed, requests in flight may finish within the grace period and their tool calls run and are kept, then the rest is checkpointed |
| repeated delegation | the idempotency key (parent, target, title, objective) returns the existing sub-task, so a restart never duplicates delegated work |
| duplicate completion | status moves are compare-and-set; a finished task can't submit again; a late model answer for a replaced or aborted request is dropped |
| parent wake-up | happens once, inside the transaction that finishes the last sub-task |

Side effects today are read-only Library tools and task creation (idempotent). Before a non-idempotent tool is offered to tasks, it needs a per-call idempotency key stored in the executor record and checked on replay; the table's `UNIQUE (task_id, round, call_id)` is the place for it.

## Observatory contract

Durable events per task (`agent_task_events`) carry the identifiers an observer needs; LiveEvents spans (`agents/task-tool`, `agents/task-tool-round`) carry timing without content.

```text
task.created           agentId, agentVersionId, parentTaskId, harnessRunId, memberId, permissions, limitMicros
task.turn_started      attempt, continuation, tools, provider, model, agentVersionId, harnessRunId, memberId
tool.started / tool.completed / tool.failed / tool.refused
                       recordId, callId, toolId, round, outputSha256, outputBytes, durationMs, errorCode
task.delegated         childTaskId, agentId, title                      (on the parent)
task.awaiting_delegates, task.delegates_finished, task.suspended
review.requested, review.verdict, review.unavailable
task.usage             tokens and money per round (schema 26)
task.status, task.result, harness.started (harnessId, revision, specHash)
```

`HarnessRuns::report(runId)` returns the run (spec, bindings, members with personality versions and hashes), and every task with its result, provenance, executor records and events: enough for a future anchor UI to show a SITREP, conversations, artifacts and history without new runtime work.

## Fixed and adaptive organisations

This slice implements the fixed end: explicit members, connections, locked versions and limits. The same contracts carry the adaptive end:

- an adaptive member is a member with a pool: a later `pool` field lists candidate members it may connect to at run time; `delegate` already checks a connection, so adding one becomes an authorised, recorded event rather than a new code path;
- an adaptive department inside a fixed harness is a member whose task runs a nested harness (a sub-task whose Agent coordinates its own run);
- creating Agents and connections at run time stays within inherited permissions and the run's `maxTasks` and budget, which are already enforced at task creation.

## Human ownership

Personalities are Markdown files with a small header (`agents/personalities/`). A harness can lock `{version, sha256}`; a changed file without a new version is refused at launch, and every run records the version and hash it used. The app and these files share the definition model: a built member is an ordinary Agent, visible and editable in the Agent editor, and editing it there records a version like any other edit.

An Agent proposing changes to itself is the next step on this path: a proposal produces a candidate file (`<id>.md` with a raised version, written beside the current one as a draft) and a candidate Agent version, and a person promotes it. Nothing changes an active, locked definition silently. Not implemented yet.

## Limitations and deferred work

- Tasks get read-only Library tools and `agents_delegate`. Edit proposals, the workspace and shell/build tools are not offered: proposals belong to a Chat a person watches, and builds need worktree isolation (Phase 3).
- The Responses API path replays tool calls with `store: false`; reasoning models that need encrypted reasoning items across rounds aren't handled yet. Local servers (Chat Completions) are the tested path.
- `informs` connections are validated and recorded but not acted on.
- A result in reviewing whose review can't be created (budget, limits) waits for a person and records `review.unavailable`.
- Identities are one per harness member; spawning several identities from one definition, persistent memory and conversation-driven personality revisions are later work.
- The Agent Monitor, anchors and the visual builder are out of scope; `report()` is their data source.

## Implementation sequence

1. **This change**: schema 27, personality assets, harness spec and runs, task tool loop with grants and evidence, park and continue, review gates, shutdown strategies, `archivist-harness`, tests.
2. Observatory integration: ingest task events into recordings, experiment profiles that run a harness N times and compare reports, prompt/personality version comparison.
3. Proposal tools for tasks inside disposable worktrees, with a person approving merges (ORCHESTRATION.md Phase 3).
4. Memory: private and shared memory Libraries per identity, need-to-know retrieval through the context compiler, conversation-informed memory and personality candidates.
5. Adaptive pools and nested harnesses; an A2A adapter at the boundary.
6. App surfaces: run a harness from the app, the Agent Monitor over `report()`, addressing any member directly.

## Acceptance tests

`tests/core_agent_harness_test.cpp` (`npm run test:native -- -R core-agent-harness`), all against a scripted model through the real runner, executor, Library tools and database:

| Test | Proves |
| --- | --- |
| `shippedAssetsParse`, `personalitiesKeepRuntimePolicyOut` | the shipped files are valid; personalities can't carry policy; hashes ignore line endings |
| `harnessValidationNamesTheProblem`, `delegationLoopsAreRefused` | typos, widening, loops, undeclared scopes, delegating to the coordinator and unbudgeted paid engines are refused with the field named |
| `aChangedPersonalityNeedsANewVersion`, `launchingNeedsEveryScopeBound` | locks and bindings are checked before anything is recorded |
| `threeAgentsCooperateThroughTheRealRuntime` | delegate → real `read_file` → structured result with one verified and one asserted artifact → review → coordinator resumes once from the evidence; five model requests in total; tools follow grants; the report carries identities and versions |
| `identitiesSurviveAModelChangeAcrossRuns` | same member, same Agent, new version; idempotent launch |
| `connectionsAndScopesAreEnforcedByTheRuntime` | delegating off-connection, reading without a scope and calling an unoffered tool are refused and recorded |
| `theReviewerCanSendWorkBack`, `aResultTheReviewerNeverAcceptsIsRejected` | changes requested with feedback, then accepted; rejected after `maxRounds` |
| `cancellingTheRunStopsEveryoneMidRequest` | cancel reaches the subtree, aborts the request, ignores the late answer |
| `aCrashMidWorkRecoversWithoutRepeatingTheDelegation`, `twoDelegatesWakeTheLeadOnce` | recovery, idempotent delegation, one wake-up, no double completion |
| `checkpointShutdownResumesTheSameAttempt`, `immediateShutdownCancels`, `gracefulShutdownKeepsWorkThatFinishesInTime` | the three shutdown strategies |
