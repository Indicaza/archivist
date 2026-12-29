# Orchestration: Agents, tasks and swarms

Archivist is growing from one assistant per Chat into an organisation of Agents that take assignments, delegate within their authority, spend within a budget and return verified results, while the person keeps talking to Archivist and can redirect, pause or stop any of it. This guide records what exists, what this domain adds, and the phased plan toward swarms, the Agent Monitor and user profiles.

The agent foundation (schema 27: tasks that use tools, delegate along harness connections, wait without polling and pass review gates; personality files and harness-as-code) is specified in [AGENT_FOUNDATION.md](AGENT_FOUNDATION.md).

The direction, in one line: **a durable, typed, observable task runtime first; builders, monitors and layouts are views over it.** Nothing here is specific to software. Git worktrees are one isolation mechanism a task can use, not the definition of a task.

## What exists today (audit, December 2026)

| Area | Where | What it gives us | Gap for agents and swarms |
| --- | --- | --- | --- |
| Agent definitions | `Agents/agent_repository`, `agent_schemas`, `qml/.../AgentEditor` | (At the start of this plan.) Identity, profession, doctrine, output contract, system instructions, generation, context compiler; archive, duplicate. Now format 2: [AGENT_MODEL.md](../Agents/AGENT_MODEL.md) | No permissions, spending limits, delegation rules or versions; editing changes every future run immediately; nothing portable |
| Runs | `AI/ai_runtime`, `ai_run_repository` (`ai_runs`, `ai_run_events`) | One model tool loop per Chat on the `ArchivistAI` thread; append-only events; crash recovery settles interrupted runs | A run *is* a Chat reply: `chat_id` is required and one run per Chat may be active. No parent/child runs, no assignment or result contract, no queue |
| Providers | `AI/ai_provider`, `Models/model_catalog_cache` | OpenAI Responses and a local OpenAI-compatible server; token counts when the provider reports them | List prices are kept by hand (`Models/model_prices`); no GPU scheduling |
| Tools and permissions | `AI/ai_tools*` (`ai_tool_executions`) | Typed tools, two permission levels (`read-only`, `safe-local-mutation`), proposal-only file edits a person approves | Permissions are per tool, not per Agent or task; nothing bounds what a delegated task may do |
| Capabilities | `Capabilities/` (`capabilities.json`, registry, live state) | One validated registry of app actions, states, permissions and reversibility; lessons and `help_capabilities` read it | Actions are UI arrangements (`panel`, `split`, `terminal`); no task or Agent capabilities yet |
| Context | `Context/` (assembler, `BudgetLedger`) | Per-request token budgeting by kind, explicit attachments outrank retrieval | Token budget only; no money; nothing selects context per assignment |
| Worktrees | `Worktrees/` (`WORKTREES.md`) | Safe `git worktree` add/remove, a worktree is a Library, runs record repository/branch/HEAD, change journal (`performed`/`observed`) | Nothing assigns a worktree to a task or tracks ownership across tasks |
| Layout and magnets | `Workspace/` (magnets, wells, intents, AI `workspace_*` tools) | Views as magnets, layouts, AI-arranged panels with undo | No Agent/task views yet |
| Context drawer | `qml/App/Workbench/ArtifactDrawer/ContextInspector` | Shows what the model saw for a reply | Bound to one Chat run, not a task tree |
| Persistence | `Database/` migrations, `CoreRuntime` writer thread | Frozen, additive migrations; one writer | n/a |

**Weaknesses that shaped this design.** Execution is coupled to the Chat (a reply is the only unit of work), so a task couldn't outlive its conversation. Agent edits apply to work in flight. Budgets are tokens, not money, and nothing inherits. Permissions belong to tools, so delegation could only be governed by prompts. There is no structured hand-off between agents.

## What this domain adds (Phase 1 foundation)

Schema 26 (`Migrations/0026.sql`):

| Table | Purpose |
| --- | --- |
| `agents.policy_config` | What an Agent may be granted and spend (`Agents/agent_policy.h`) |
| `agent_versions` | Immutable snapshots of a definition; tasks pin one |
| `agent_tasks` | One unit of work: tree position, pinned Agent version, assignment, permissions, status, result, checkpoint, attempts, money and tokens |
| `agent_task_dependencies` | "B waits for A", within one task tree |
| `agent_task_reservations` | Money held for a provider request in flight |
| `agent_task_events` | Append-only history, the source for monitors and recovery |

Code:

| File | Owns |
| --- | --- |
| `Agents/agent_policy.{h,cpp}` | The permission catalogue (`library.read`, `library.propose_edits`, `workspace.arrange`, `studio.edit`, `tasks.delegate`, `models.paid`), policy validation and defaults |
| `Agents/agent_versions.{h,cpp}` | Recording and pinning versions; an edit that changes nothing records nothing |
| `Agents/agent_portable.{h,cpp}` | Export/import (`archivist.agent`, format 1): only designed fields travel; import goes through normal validation and always creates a new Agent |
| `Orchestration/task_contracts.{h,cpp}` | Assignment v1 and Result v1: typed, versioned, errors name the field |
| `Orchestration/task_lifecycle.{h,cpp}` | The nine statuses and allowed moves |
| `Orchestration/agent_tasks.{h,cpp}` | Creating, delegating, running, reviewing, pausing, cancelling, recovering and paying for tasks |
| `Orchestration/task_prompt.{h,cpp}` | The request a task's Agent gets (pinned definition as instructions, the assignment, review feedback, the last failed attempt's reason; never a Chat transcript) and parsing Result v1 out of the reply |
| `Orchestration/task_pricing.{h,cpp}` | What a request may cost: local is free, a paid model uses the `pricing` entry in its model catalog record or the dated list price (`Models/model_prices`), else the price is unknown |
| `Orchestration/task_model.{h,cpp}` | One model request; `ProviderTaskModel` streams it through `AIProvider` |
| `Orchestration/task_runner.{h,cpp}` | Claims queued tasks up to a concurrency limit, reserves each request's ceiling, settles from reported usage, submits or retries, and aborts a request the moment its task stops running |
| `Orchestration/task_service.{h,cpp}` | The runner on its own `ArchivistTasks` thread; `main.cpp` starts it after the AI runtime, and starting recovers interrupted tasks |
| `Orchestration/agent_draft_tool.{h,cpp}` | `agents_draft`: Archivist proposes an Agent from a description; the link opens it in the editor, and nothing is saved until the person creates it |
| `Orchestration/task_tools.{h,cpp}` | The `tasks_*` AI tools a Chat uses to assign and steer tasks; registered with the AI tool catalog from `main.cpp` |
| `tests/core_orchestration_test.cpp`, `tests/core_task_runner_test.cpp`, `tests/core_task_tools_test.cpp` | Every guard below, and the runner against a scripted model and a fake OpenAI server |

### Rules the runtime enforces

```text
a task belongs to no Chat, panel or window; closing one never stops work
a task pins the Agent version it was assigned; editing the Agent never reaches it
only a running task holding tasks.delegate can delegate
every ancestor Agent's maxDelegationDepth bounds how far below it work can go; hard cap 4 levels
children per task: the Agent's maxDelegatedTasks, hard cap 16; tasks per tree: 64
a sub-task's permissions are a subset of its parent's and of its own Agent's; asking for more is refused
a task that may use paid models must have a spending cap
an Agent on a paid provider needs models.paid, so nothing escalates to a paid model silently
a sub-task's cap is carved from the parent's available budget at creation; unused money returns when it finishes
available = cap - charged - reserved - allocated to sub-tasks
reservations hold an upper estimate before a request; settling records estimate and confirmed cost separately
the charged amount is the confirmed cost when the provider gave one, else the estimate
crossing the cap moves a running task to waiting_input (budget_exhausted); start refuses a task with nothing left
start is a compare-and-set on status, so a task never runs twice at once
an idempotency key returns the existing task instead of creating a second
attempts are bounded (maxAttempts, at most 5); a failed attempt requeues until they run out
a task can't submit a result while sub-tasks are unfinished; cancel and pause reach the whole subtree
a result must state, per acceptance criterion, whether it was met
after a crash, running tasks requeue (or fail when out of attempts) and money in flight is charged as an unconfirmed estimate
a task that ends (cancelled, failed) with a request in flight is charged that reservation as an unconfirmed estimate
a capped task with nothing left to spend waits for a person instead of starting
dependencies live in one tree and are fixed at creation, so the graph is acyclic by construction
when a dependency fails or is cancelled, tasks waiting on it fail with dependency_failed
every change is an event with a per-task sequence
```

### How a round runs (1b)

```text
claim      the oldest queued task, if fewer than `concurrency` (2) are running; start() is the compare-and-set
price      local: free; paid: the catalog or list price, or the task waits for a person (price_unknown)
cap        the Agent's maxOutputTokens, else the runner's 4096, so every request has a ceiling
reserve    prompt estimate + full output cap at the price; refused -> waiting_input (budget_exhausted)
send       instructions + assignment; since schema 27 a turn has rounds with the tools the task is granted
           (Library reads, agents_delegate in a harness, and since schema 41 commands, Git reads and its own
           worktree; see "Engineering in a task" below and AGENT_FOUNDATION.md)
hold       a round that started commands sends nothing until they end; the job's completion event resumes it
           and the round's results carry each job's final outcome (no polling, no extra model round)
settle     tokens as reported (else estimated) at the price; a refused request is released; one that may have been billed is charged its reservation
result     Result v1 parsed and submitted; invalid or unanswered -> failAttempt with the reason saved to the
           checkpoint, which the next attempt's prompt quotes
supervise  every tick (1 s, and on wake): a task of ours that is no longer running has its request aborted and
           its reservation charged as an estimate
quit       running tasks stay running in the database; the next start recovers them
```

After a crash, a command the task started is `interrupted` (outcome unknown, never run again on its own), and the retried attempt's "earlier work" lists each command call with its job's own status, so a call that only started a job never reads as done (`core-task-runner-test` aCrashWhileACommandRunsLeavesNoClaimedResult).

Spending precision: provider costs are estimates until a provider reports them, and an in-flight request can overshoot its reservation. The ledger keeps both numbers and never claims more precision than it has. A parent holds a child's whole cap while the child runs, so an overshoot is bounded by one request beyond the child's cap.

### Engineering in a task (schema 41)

A task's tool calls run through the shared engine (`AITools::invoke`, consumer `task`): the same parsing, permission and error rules as a chat, recorded in `agent_task_tool_calls`. What a task may use at all is narrower than a chat (`taskModes` in `task_executor.cpp`): Library reads, `run_command` and the job tools (`code.execute`), Git reads (`library.read`, in a Git repository) and its own worktree. Never the person's workspace or the Studio.

Autonomous work needs "Work on its own branch" (`code.worktree`), off by default, plus "Propose Library edits" for the edits themselves:

```text
worktree_start   git worktree add on a new branch (agent/<title>-<id>) beside the checkout, opened as a
                 Library linked to the anchor; recorded as agent_tasks.worktree_library_id
afterwards       reads, commands and Git work in the worktree; edit_file, create_file and patch_file are
                 written there directly (same path, link and stale checks as an applied proposal); the
                 next round's tool list includes them
git_commit       commits there with an Archivist-Task trailer; never pushes, merges or touches another checkout
```

Reviewing branch work: a reviewer or coordinator that is shown evidence (`share: result_and_evidence`, the default) gets, beside the delegate's claims, the task's command jobs as recorded (what ran, status, exit code, test counts, log hash) and `TaskWorktreeTools::workReport`, read from Git at review time (branch, base, commits, diff stat, anything uncommitted). A reviewer scoped to the Library the work branched from reads, and with `code.execute` runs checks in, the worker's worktree; it gets no edit or commit tools there. Delegation still can't widen access: a coordinator must hold `code.worktree` to hand it on. Covered by `theReviewerRunsTheTestsOnTheWorkersBranch` (Scenario D).

A worktree separates source, not authority: commands in it run in the same sandbox, with the same environment and permissions, as anywhere else (see `../Execution/EXECUTION.md`). The person reviews the branch; nothing reaches `main` without them.

### Assigning from a Chat (1c)

A Chat's Agent that holds `tasks.delegate` is offered four tools. Without it they are never offered, and each tool checks again: the assigning Agent is read from the run (`ai_runs.agent_id`), never from the model's input.

```text
tasks_assign   a root task for another Agent, from a self-contained assignment (the assignee never sees the
               conversation). Its permissions are capped by the assigning Agent's, as if that Agent were its
               parent. A budget in cents becomes the cap; a paid assignee still needs one. The same call twice in
               one run is one task (idempotency key from the run and the input)
tasks_list     this Chat's tasks and their sub-tasks, plus the Agents that can take one
tasks_get      one task: assignment, result, sub-tasks, its question, recent events
tasks_steer    pause, resume, cancel, answer, accept, request_changes
```

Rules:

```text
a Chat sees and steers only the tasks assigned from it (by the root task's originChatId)
approvalRequired with tasks.delegate (or models.paid, for an assignee that may spend) holds a new task in
  waiting_input (approval_required) until a person approves it; answering never releases it, in the tool or in Core
budget, price and approval holds are a person's: the tool refuses to answer them
cancel and accept need a turn the person sent; an automated run can only pause, resume, answer or ask for changes
an answer is kept in the checkpoint with its question, and the next attempt's prompt quotes both
dependencies between Chat-assigned tasks wait for Phase 2: a dependency must be in the same tree, and each
  assignment from a Chat is its own root
```

A person grants `tasks.delegate` with **Assign tasks** in the Agent editor's Tools and permissions. Approval rules (`approvalRequired`) are kept as loaded but have no control yet: until the Agent Monitor (Phase 4) gives a person somewhere to approve a held task, the editor doesn't offer a hold nobody could release.

### Drafting an Agent in a conversation (1d.2)

```text
offered     when the message asks to create, design, draft or set up an Agent (any Agent may offer it: it saves nothing)
checks      the proposal goes through AgentRepository::draftAgent, the same validation as creating one
result      the normalized draft and archivist://agent-draft/<executionId>; the draft lives only in that execution's output
the link    opens the Agent editor filled in (AgentDraftStore.openProposal), from any view; only a completed agents_draft opens
creating    the person reviews, edits and clicks Create agent; closing the editor discards it
permissions the model may propose them; the person sees each one ticked or not before anything exists
refining    while the editor is open beside the chat, agents_edit changes that draft by draft id and revision;
            permission, approval and budget commands are refused (AGENT_MODEL.md)
```

The proposal is format 2: name, role, personality, instructions, optional `tuning` for the registered personality extensions, and permissions.

### Trying an Agent (1e, replaced)

The 1e playground (a saved Agent on a sample task, read-only, from the old editor) is gone. **Try agent** in the Agent editor now talks to the draft as it is, saved or not, in the Studio lab's disposable profile, under a spending limit the person allows. See [AGENT_MODEL.md](../Agents/AGENT_MODEL.md#trying-an-agent).

## Phased plan

Each phase ends with a thin vertical slice a person can try in the app, and each item is its own PR that builds and passes on its own.

### Phase 1: execution primitives and the Agent builder

| Step | Content | Done when |
| --- | --- | --- |
| 1a (this change) | Schema 26, policies, versions, portability, contracts, lifecycle and guards | `core-orchestration-test` covers every rule above; `core-agents-test` and `core-database-test` still pass |
| 1b (done) | Task runner: an `AgentTaskRuntime` on the AI thread that claims queued tasks, runs the pinned Agent through the existing tool loop with assignment-scoped context (not the Chat transcript), reserves and settles money per round, checkpoints, and maps results through Result v1. Chat runs stay as they are | A task created from code runs on a local model, survives closing its Chat, can be cancelled mid-round, and a killed app recovers it |
| 1c (done) | AI surface: `tasks_*` tools (assign, list, inspect, pause, resume, cancel, answer, accept, request changes) through the tool executor with `tasks.delegate` and approval rules. The `agents.*` and `tasks.*` registry capabilities move to 1d, because a capability must point at a real control | Archivist can assign work from a conversation; nothing bypasses `agent_tasks` |
| 1d (done) | Agent builder in the editor: permissions (including Assign tasks), spending cap, attempts and delegation limits; version history with what changed; export and import as `.archivist-agent.json`; `agents.builder` capabilities registered against those controls | An Agent's policy is edited, saved as a new version, exported and re-imported without touching JSON |
| 1d.2 (done) | Conversational drafting: "create a pragmatic senior engineer..." produces a proposed definition the person reviews in the editor before anything is saved | Three specialised Agents created conversationally, edited by hand, exported and re-imported |
| 1f (agent foundation) | Tools for tasks under their grants, executor evidence, harness files, personality files, park and continue, review gates, shutdown strategies ([AGENT_FOUNDATION.md](AGENT_FOUNDATION.md)) | `core-agent-harness-test`: three Agents cooperate through the runner with a real tool |
| 1e (done) | Playground: run the saved Agent on a sample assignment, read-only, one attempt, under a small cap, from the Agent editor. A disposable worktree or scratch Library moves to Phase 3 and the transcript view to Phase 4 | A test run can't change real files or spend past its cap, and its result, spend and error are inspectable |

### Phase 2: swarms with enforced relationships

- `swarm_blueprints` (versioned, portable like Agents): members (Agent versions with roles), relationships (`delegates_to`, `reviews`, `informs`, `depends_on`, `escalates_to`, `peer`), standing orders, budget and permission ceilings.
- Validation: authority (`delegates_to`, `escalates_to`) must be acyclic; `peer` may be bidirectional; `depends_on` acyclic; every reviewer must have a path to the work it reviews. A dry run expands a sample assignment into the task tree it would create, with budgets and reviewers, without calling a model.
- Running a blueprint creates a swarm instance whose root task is the coordinator's; `agent_tasks.createTask` gains a relationship check: a member may only delegate along a `delegates_to` edge, and `reviewRequired` follows `reviews` edges.
- Node editor (QML) over the blueprint; clicking a node opens the Agent editor, clicking an edge edits the relationship.
- **Done when** a lead with four developers and a QA reviewer is built visually and conversationally, validated, dry-run, and runs with delegation and review enforced by the runtime (a developer can't delegate to the lead; a result without the lead's approval doesn't reach Archivist).

### Phase 3: resources, isolation, integration

- Organisation budget above root tasks; concurrency limits per provider and per swarm; a local GPU slot that can be suspended.
- Worktree assignment: a task with `library.propose_edits` on a Git Library gets a dedicated worktree per coherent assignment (reviewers stay read-only and get none), recorded on the task; ownership (`assignment.ownership`) and planned files published to a coordination board so overlapping work is flagged before merge.
- Integration coordinator: merge-order planning from dependencies, drift detection against the base branch, combined test runs in an integration worktree, conflicts surfaced as `waiting_input`, never force-push or silent merge (the Worktrees safety rules apply unchanged).
- **Done when** two concurrent writing tasks provably can't touch each other's uncommitted work, an induced conflict is surfaced rather than hidden, and the combined branch passes its tests before the person is asked to approve.

### Phase 4: Agent Monitor, magnets and steering

- One `AgentMonitor` component over task events: tree, status, logs and tool activity, hand-offs, artifacts, budget, blockers, context inspection, and controls (redirect, pause, resume, cancel, accept). Presented in the right-hand drawer (replacing the Chat-bound context inspector), as a per-swarm magnet, and as a multi-department command centre.
- Attention inbox: every `waiting_input`, approval, failure and budget warning across tasks.
- Layout behaviour setting: Manual, Suggest, Automatic, through the existing `workspace_*` intents so changes stay undoable and respect locked panels.
- **Done when** the same running swarm is monitored from the drawer and from its own magnet, closing the magnet doesn't affect execution, and redirecting it never blocks the main conversation.

### Phase 5: user profiles and modes

- `user_profiles` (core identity) and `user_modes` ("hats"); explicit vs inferred facts, each inferred fact visible, approvable and removable; archive and restore; export/import; per-Agent access rules.
- A task pins the profile and mode it started with, exactly as it pins its Agent version, so switching modes never changes running work.
- **Done when** a person can create, switch, edit, archive, restore and scope multiple profiles while a swarm runs, and the running swarm's context is unchanged.

## Risks and dependencies

| Risk | Mitigation |
| --- | --- |
| The AI thread runs one Chat loop today; adding task loops could starve Chat replies | 1b schedules tasks with a concurrency limit and gives Chat replies priority; measured with the Observatory |
| Providers don't publish prices through their APIs | List prices are kept with the date they were checked; costs are recorded as estimates with their source; a cap is enforced on the estimate, confirmed amounts replace it when reported |
| Two run tables (`ai_runs` for Chat, `agent_tasks` for work) | Deliberate for now: a Chat reply is a conversation turn, a task is assigned work. 1b records each task round as an `ai_runs`-style event stream on the task; unifying the tables is revisited after 1b with real data rather than designed up front |
| Permissions catalogue vs tool permission levels | The task executor (`task_executor.cpp`, schema 27) maps each tool a task may use to the permission it needs and checks it on every call |
| Worktrees are not sandboxes | Phase 3 treats credentials, network and shared resources separately from change isolation |
| Schema churn while designs settle | Every change is an additive migration; blueprint and profile tables wait until their phase |

## Testing

`core-orchestration-test` covers policies, versions, portability, contracts, lifecycle, delegation, permissions, money, retries, recovery, dependencies, pause/resume/cancel and events. Run it with `npm run test:native -- -R core-orchestration`. `core-task-runner-test` covers the runner and `core-task-tools-test` the Chat tools. `core-agent-harness-test` covers harnesses, the task executor, review gates, continuation, recovery and shutdown (`npm run test:native -- -R core-agent-harness`).
