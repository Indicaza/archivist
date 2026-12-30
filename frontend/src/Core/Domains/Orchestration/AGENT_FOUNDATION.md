# RFC: Agent intelligence foundation

Status: first slice implemented (schema 27) and hardened (see [Hardening](#hardening-pr-204)). Owner: Orchestration. Read with [ORCHESTRATION.md](ORCHESTRATION.md), which records the task runtime this builds on, and [agents/README.md](../../../../../agents/README.md), the authoring guide for personalities and harnesses.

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
personality and role      AgentBehavior::compile of the definition: identity, personality, tuning,
                          instructions, integrity (AGENT_MODEL.md); a personality file sets role, personality,
                          instructions and extensions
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
| `Orchestration/harness_connections.{h,cpp}` | what a run outside the app may spend, and the saved connections it borrows |
| `Models/model_prices.{h,cpp}` | dated list prices of paid models |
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

**Evidence.** Four layers, never merged (details under [Hardening](#evidence-model)): what Archivist's executor did (`agent_task_tool_calls`), the immutable artifact a read produced (`artifact:<record id>` plus the SHA-256 of exactly the text the model saw), the model's interpretation (always labelled `model_claim`), and the reviewer's independent verdict.

**Enforced by code, not prompts:** tool grants per call; delegation only along connections and within the depth the graph declares; effective permissions are the intersection of every layer and never widen; memory scope is the task's Library and nothing else; budgets, attempts and `maxTasks` (reviews included); review gates that fail closed; the provider actually used is checked before every turn.

## Persistence and recovery

Schema 27 (`Migrations/0027.sql`) adds `agent_tasks.harness_run_id` and `member_id`, `agent_task_tool_calls`, `agent_harness_runs` and `agent_harness_members`. Tool outputs are stored as the tool's summary and a hash, never content.

| Situation | Behaviour |
| --- | --- |
| crash | `recoverInterrupted` requeues running tasks (counting the attempt), charges money in flight as an estimate and records `task.recovered` |
| app quit | `aboutToQuit` → `TaskService::stop()`: Graceful with a 1.5 s grace period, then Checkpoint |
| shutdown, Immediate | running tasks and their subtrees are cancelled |
| shutdown, Checkpoint | requests aborted, tasks `suspend`ed: queued (or parked, if they have delegated work out), money in flight charged as an estimate, the next start continues the same attempt |
| shutdown, Graceful | nothing new is claimed, requests in flight may finish within the grace period and their tool calls run and are kept, then the rest is checkpointed |
| repeated delegation | the idempotency key (parent, target, title, objective) returns the existing sub-task, so a restart never duplicates delegated work |
| duplicate completion | status moves are compare-and-set; a finished task can't submit again; a late model answer for a replaced or aborted request is dropped |
| parent wake-up | happens once, inside the transaction that finishes the last sub-task |

Side effects today are read-only Library tools and task creation (idempotent). Before a non-idempotent tool is offered to tasks, it needs a per-call idempotency key stored in the executor record and checked on replay; the table's `UNIQUE (task_id, round, call_id)` is the place for it.

## Hardening (PR 204)

A second pass over this slice, against a brief that asked for adversarial tests rather than prompt-level promises. The findings came from auditing the code, and their tests were written with or after the fixes. To show the tests catch regressions, 20 enforcements were then removed one at a time ([mutation checks](#mutation-checks)).

### Findings and root causes

| # | Finding | Root cause | Fix |
| --- | --- | --- | --- |
| 1 | An existing Agent bound as the coordinator ran with all of its own permissions | the root task had no parent, and the harness member's permissions were only checked at validation | the root's ceiling is the member's permissions; `createTask` always intersects with a ceiling (default: all) |
| 2 | A task's policy and provider came from the current Agent row, not the version it was locked to | `createTask` read `agents.policy_json` before resolving the version | the version is resolved first; policy and provider come from its definition |
| 3 | Paid authorization was checked against the definition at launch only | no execution-time check | the runner checks the provider of the version about to run, before every turn (`provider_not_authorized`) |
| 4 | Reviews could exceed `maxTasks` | review sub-tasks were created by reconcile without counting | delegation reserves `1 + review rounds`; reviews check the count; a review that can't be created rejects the result (`review_unavailable`) instead of waiting forever |
| 5 | An objective budget could exceed the run's | no comparison | refused at validation; clamped at launch |
| 6 | Tool rounds without provider usage were estimated from the first prompt | the estimate was computed once per turn | each round's request size is the estimate; `task.usage.tokenSource` says `provider` or `estimate` |
| 7 | Evidence matched by Library path suffix and across the whole database | provenance looked for any completed read with a matching path | artifacts are scoped ids of the citing task and its descendants; the source is re-read and the quoted excerpt checked |
| 8 | Reviewers always saw full evidence | `requestReview` hard-coded `result_and_evidence` | the reviews connection's `share` applies |
| 9 | The harness CLI ran in any folder, claimed every queued task and could inherit `OPENAI_API_KEY` | no profile or run scoping | `HarnessProfile` marks disposable profiles and refuses real ones; the runner is scoped to the run and to the providers its harness names; connections are borrowed in memory ([Providers](#providers-connections-and-paid-runs)) |
| 10 | Shutdown strategies existed but app quit didn't use them | `main.cpp` never called `TaskService::stop` | wired to `aboutToQuit` |
| 11 | A continued or resumed task forgot its earlier tool calls | the prompt carried only the checkpoint | "Your earlier work on this task" lists each earlier record with its artifact id and hash |
| 12 | Delegation was capped at depth 1 | `maxDelegationDepth` was hard-coded for built members | computed from the graph; graphs deeper than Archivist's limit (4) and unreachable members are refused at validation |
| 13 | `informs` was accepted but did nothing | not implemented | refused at validation until it is |
| 14 | A run could silently overwrite an edit made in the Agent editor | `materialize` updated the built Agent unconditionally | launch refuses with `PERSONALITY_DIVERGED` unless `replaceEditorChanges` is set |
| 15 | Reviewer notes, answers and titles were in event payloads an observer would read | events double as local history | `observableEvents()` is the projection that leaves: ids, hashes, counts, money, enums; free text becomes a length |

### Permission composition

```text
effective = agent version policy          (the locked version, not the current row)
          ∩ harness member permissions    (the task's ceiling)
          ∩ parent task permissions       (always; the root's parent is "everything")
          ∩ connection capabilities       (tools offered to the delegate)
          ∩ user approval                 (models.paid + a budget for any paid provider)
          ∩ runtime restrictions          (harness CLI: --allow-paid within --max-spend, only the harness's providers; scoped claims)
```

Nothing widens through delegation, a new Agent version, a review or a restart: every task is created through `createTask`, which applies the intersection, and the runner re-checks the provider before each turn.

### Budgets

The run's `limits.budgetMicros` is the ceiling for the objective, every member and every review. A delegation needs room for itself and its review rounds in `maxTasks`; nested delegation draws from the parent's remaining budget. A reservation interrupted by cancel, crash or shutdown is charged as an estimate (`budget.charged_in_flight`) and its reservation reconciled.

### Evidence model

| Layer | Source | Who sets it |
| --- | --- | --- |
| action | an executor record of this task or a descendant | Archivist |
| artifact | `artifact:<record id>`: tool, path, SHA-256 of the exact text returned | Archivist |
| interpretation | the result's summary and the excerpt it quotes | the model (`model_claim`) |
| evaluation | the reviewer's verdict, after it re-reads the source itself | another Agent, through its own executor |

`TaskExecutor::provenance` re-runs the read: the source is `unchanged`, `modified` or `unavailable`, and a quoted excerpt is `found`, `not_found` or not checked. Fabricated ids, another run's ids and records of unrelated tasks are `unsupported`. The ledger stores ids and hashes, never file text.

### Durable execution

Graceful lets requests in flight finish within the grace period, keeps their tool calls, then checkpoints. Checkpoint aborts requests and suspends tasks so the next start continues the same attempt. **An interrupted provider request loses its partial output**: nothing streamed so far is kept, the reservation is charged as an estimate, and the continuation starts that round again with the earlier tool records in its prompt.

### Identity and source of truth

A *definition* is a personality file plus a harness member; an *identity* is the Agent row built from it (stable across runs and model changes); a *session* is a task. The Agent editor owns the Agent row after it is built: a later run that would change it stops with `PERSONALITY_DIVERGED`, naming the Agent, and a person chooses to keep the edit (bind the Agent by id) or replace it (`replaceEditorChanges`).

### Extension points for adaptive setups

Pools, nested harnesses and run-time connections remain as described in [Fixed and adaptive organisations](#fixed-and-adaptive-organisations). The hardening adds what they need: depth is computed from the graph, every new task passes the same intersection and counts against `maxTasks`, and `delegationDepth()`/`taskDepths()` in `harness_spec` give a planner the limits before it proposes a shape.

### Mutation checks

Each enforcement was removed in a scratch build and the three suites run. Two (policy from the current row, report exposes raw events) were missed at first, so their tests were strengthened. All 20 are now caught: ceiling ignored; policy from the current row; runner paid check removed; review slots not reserved; evidence scope widened; excerpt never checked; reviewer share ignored; unavailable review not rejected; runner claims outside its run; usage estimate from the first prompt; depth capped at 1; editor edits overwritten; resume without earlier work; `informs` accepted; any folder accepted as a profile; app quit leaves tasks running; path-suffix matching restored; objective budget above the run; observer view passes payloads through; report exposes raw events.

### Providers, connections and paid runs

The runtime doesn't know any provider by name. A member's engine is `{provider, model}`; everything that differs between providers is answered by `AIProvider` (`isKnownProvider`, `isPaid`, `usesChatCompletions`, `isReasoningModel`, `configFor`), the same abstraction Chat uses. Members of one harness can use different providers and models with no change to the runner. A provider added there later, a local inference service included, works for tasks once it answers those questions; an unknown one is treated as paid and refused.

| Concern | Rule | Where |
| --- | --- | --- |
| price | dated list prices, by exact model id or its dated snapshot; the catalog can override; no price, no request | `Models/model_prices`, `task_pricing` |
| reservation | the most the request can cost, before it is sent | `task_runner` |
| lost requests | one that reached a paid provider and was never answered is charged its reservation and isn't resent, by Archivist or by Qt (whose HTTP layer does so by itself in 6.8); an HTTP refusal costs nothing | `task_model`, `task_runner` |
| free work under a cap | a free member without `models.paid` gets a cap of 0, so nothing below it can spend | `harness_runs` |
| reasoning | with `store: false`, OpenAI reasoning items come back encrypted and are sent again unchanged with the tool results; they are never recorded | `task_prompt`, `task_runner` |
| runs outside the app | `--allow-paid` and `--max-spend` at least the harness's budget, decided before any key is read | `harness_connections` |
| credentials | read where the app keeps them, held in memory, only for providers the harness names; `SecretStore` is read-only in that process, so an older plain copy isn't migrated either; output names the source, never the key | `harness_connections`, `secret_store` |

Prices are upper bounds at list price (input at the cache-write rate, no credit for cached reads). Regional processing adds 10% that the table doesn't know about.

Sixteen of these enforcements were removed one at a time and the suites run; every removal was caught: paid run without permission; harness budget above `--max-spend`; lost request not charged; lost request resent; refusal counted as billed; borrowed keys writable; providers not named still available; reasoning dropped; paid member without a budget; unknown provider accepted; unknown provider free; free task under a cap; long prompts at the short rate; runner paid check; the tool built with the tests' profile guard; an unapproved run reaching the server.

### Acceptance with real models

`npm run harness:acceptance -- --allow-paid --max-spend 1.50` runs the shipped harness on the person's OpenAI connection, each run on a Library with a random launch date and a decoy, and checks the report against that fixture (the real date, not the decoy; an accepted, artifact-grounded worker result; a completed review; recorded usage; cost within the cap; no key in any file the run wrote). `--scripted` runs the same procedure against a scripted Responses API server that rejects what the real one would (a wrong key, a tool call without its reasoning), plus two controls: a worker that makes up a date fails, and nothing is sent without permission. It is a native test, so CI runs it free on every platform.

**Status: passed** 3 of 3 runs on 2026-12-23 (macOS, `main` at e3f1187, `gpt-6.1-terra` for every member, at most $0.15 in all). The scripted run says nothing about how well a model does the work.

## Observatory contract

Durable events per task (`agent_task_events`) are the local history the runtime reads; they can hold text people and models wrote (review feedback, answers). What an observer receives is `AgentTasks::observableEvents()`: only allow-listed keys (ids, hashes, counts, money, enums, model names), free text replaced by `<key>Chars`, reasons cut to their leading code. LiveEvents spans (`agents/task-tool`, `agents/task-tool-round`) carry tool names, counts and timing without content.

```text
harness.started        harnessRunId, harnessId, revision, specHash, members (ids, versions, personality hashes)
task.created           agentId, agentVersionId, parentTaskId, harnessRunId, memberId, permissions, limitMicros
task.turn_started      attempt, continuation, tools, provider, model, agentVersionId, harnessRunId, memberId
tool.started / tool.completed / tool.failed / tool.refused
                       recordId, callId, toolId, round, artifactId, contentSha256, outputSha256, outputBytes,
                       durationMs, errorCode
task.delegated         childTaskId, agentId, agentVersionId, memberId, runtime          (on the parent)
task.awaiting_delegates, task.delegates_finished, task.suspended, task.recovered (attempt, willRetry)
review.requested       reviewer, round, reviewTaskId
review.verdict         reviewer, reviewTaskId, round, verdict
review.accepted / changes_requested / rejected / unavailable
budget.reserved / released / returned / charged_in_flight / exceeded
task.usage             tokens, money, provider, model, tokenSource (provider | estimate)
task.status            from, to, reason;  task.result (acceptanceMet)
```

Audit: `observersSeeTheWholeRunButNoPrivateContent` runs the shipped harness and checks that every category above appears and that no observable payload holds file text, prompts, paths, personality text or an API key planted in the environment. Not yet emitted: a dedicated `harness.finished` (the root task's terminal `task.status` marks it) and permission refusals at task creation (they surface as the tool's `tool.failed` with an error code).

`HarnessRuns::report(runId)` returns the run (spec, bindings, members with personality versions and hashes), and every task with its result, provenance, executor records and observable events: enough for a future anchor UI to show a SITREP, conversations, artifacts and history without new runtime work.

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
- `informs` connections are refused until they are implemented.
- A result whose review can't be created (budget, limits) is rejected (`review_unavailable`), failing closed.
- Acceptance with real models has been run with one model on one small task ([see above](#acceptance-with-real-models)); deterministic tests use a scripted model.
- Only read-only Library tools have artifacts; when write tools arrive they need idempotency keys and their own evidence kind.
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

`tests/core_agent_harness_test.cpp` and `tests/core_agent_security_test.cpp` (`npm run test:native -- -R core-agent`), against a scripted model through the real runner, executor, Library tools and database. The scripted agents derive every answer from what they are sent (the worker reads the file its objective names; the reviewer re-reads the cited source), and fixtures use a random date, so a hard-coded answer fails.

| Test | Proves |
| --- | --- |
| `shippedAssetsParse`, `personalitiesKeepRuntimePolicyOut` | the shipped files are valid; personalities can't carry policy |
| `harnessValidationNamesTheProblem`, `delegationLoopsAreRefused` | typos, widening, loops, unreachable or too-deep members, `informs`, budgets above the run and unbudgeted paid engines are refused, with the field named |
| `aChangedPersonalityNeedsANewVersion`, `launchingNeedsEveryScopeBound` | locks and bindings are checked before anything is recorded |
| `threeAgentsCooperateOnWhatTheFilesSay` | delegate → real `read_file` → cited artifact → independent review → aggregated answer; a second run after the fixture changes reports the new date; modified sources are flagged |
| `observersSeeTheWholeRunButNoPrivateContent` | every event category is present; no observable payload or report holds private content |
| `theReviewerCatchesAMisreadingAndTheWorkerFixesIt`, `aResultTheReviewerNeverAcceptsIsRejected` | review loops: a wrong claim is caught and corrected; bounded refinement ends in rejection |
| `aThreeLevelHierarchyRunsAsDeclared`, `workersRunInParallelAndTheCoordinatorAggregates` | multi-level delegation; parallel fan-out and aggregation |
| `identitiesSurviveAModelChangeAcrossRuns`, `anEditorChangeIsNeverSilentlyOverwritten` | identity is stable; editor edits are never lost |
| `cancellingTheRunStopsEveryoneMidRequest`, `aCrashMidWorkRecoversWithoutRepeatingTheDelegation` | cancel and crash recovery |
| `checkpointShutdownResumesWithItsEarlierWork`, `immediateShutdownCancels`, `gracefulShutdownKeepsWorkThatFinishesInTime` | the shutdown strategies; a resumed task knows its earlier tool calls |
| security: `anExistingAgentRunsWithOnlyItsMembersPermissions`, `authorizationFollowsTheVersionThatRuns`, `theRunnerChecksThePaidProviderBeforeSending`, `editsAfterLaunchNeverReachTheRun` | permission and authorization composition |
| security: `reviewsCountAgainstTheRunsTaskLimit`, `moneyFlowsDownAndNeverGrows`, `missingUsageIsEstimatedFromTheGrowingRequest` | limits and honest usage |
| security: `onlyGenuineScopedEvidenceIsSupported`, `reviewersSeeOnlyWhatTheirConnectionShares`, `aReviewThatCantHappenRejectsTheResult` | fabricated, foreign and misquoted evidence; share policy; fail-closed review |
| security: `experimentsStayOutOfRealProfiles`, `aScopedRunnerTouchesOnlyItsRun` | profile and run isolation |
| `core_task_runner_test`: `quittingTheAppCheckpointsRunningWork` | normal app quit checkpoints work and the next start continues it |

## Real-model findings (final stabilization pass, Dec 24 2026)

`npm run harness:acceptance -- --allow-paid --max-spend 1.50` on macOS (commit 0f67da3, gpt-6.1-terra): 2 of 3 runs passed, at most $0.16. In the third, the lead asked its worker to "report reviewer findings", which a worker can't see; the reviewer rejected the worker's invented confirmation, and the lead then answered from the rejected result. Two fixes followed: a rejected result is withheld from the delegator (`delegateResults`), and a delegator is told that review is Archivist's step, never a delegate's to report (`collaborators`). Both are asserted in `aResultTheReviewerNeverAcceptsIsRejected`. A one-member run of the worker found the right date for at most $0.0071.
