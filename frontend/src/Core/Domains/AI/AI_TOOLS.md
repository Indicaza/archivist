# AI tools

The tools an agent can call during a run: Library reads, Library edit
proposals, `workspace_*` arrangement tools and `chats_*` organizing
proposals. The rest of the app uses only
`ai_tools.h`; everything else here is internal to the AI domain.

## Modules

| File | Layer | Owns |
| --- | --- | --- |
| `ai_tools.h` | Contract (public) | `ToolError`, `Context`, `Recorder`, `invoke`, `authorize`, `execute`, `executionsByRun`; capability resolution (`ResolveRequest`, `Resolution`, `resolve`, `present`, `discover`, `catalogEntries`, `validateCatalog`); the older `Availability`/`providerTools` |
| `ai_tools_definition.h` | Contract (internal) | `Definition` and its `Traits` (family, version, when to use and not, example, side effects, concurrency, latency, idempotency, core, undo, provenance), permission and execution-mode names, family entry points |
| `ai_tools_resolve.cpp` | Capability resolution | which tools a run is offered, deferred (findable) or withheld, and why; `tools_find`; presenting definitions for a model profile |
| `ai_model_profiles.{h,cpp}` | Model profiles | frontier, standard and compact: tool count and byte budgets, result budget, rounds, parallel calls, strict schemas, guidance and examples |
| `ai_tools_input.{h,cpp}` | Validation | strict-object parsing, field checks, `InvalidInput`, JSON schema builders |
| `ai_tools_catalog.cpp` | Catalog | combines the families, sorts by id, provider discovery rules |
| `ai_tools_read.{h,cpp}` | Library adapter (read) | six read-only tools: definitions and handlers |
| `ai_tools_mutation.cpp` | Library adapter (proposals) | six proposal tools (`edit_file` makes targeted replacements into one `patch_file` operation); never writes files |
| `../Execution/execution_tools.{h,cpp}` | Commands and Git (registered) | `run_command`, `job_wait`, `job_output`, `job_cancel`, `project_commands`, `git_status`, `git_diff`, `git_log`, `git_show` (see [EXECUTION.md](../Execution/EXECUTION.md)) |
| `ai_tools_workspace.cpp` | Workspace adapter | eight `workspace_*` tools (`workspace_template` lists, applies, saves, defines and deletes workspace templates); the only tools file that includes Workspace headers |
| `ai_tools_chats.cpp` | Chat organizing adapter | `chats_overview`: this chat's project and Library, the projects, Libraries and matching chats (names and ids, never paths); `chats_organize`: proposes one change (create a project, move this chat, link or unlink a Library, start a related chat) through `Chats/chat_actions.h`; a person applies it from the reply (see [ADR 0005](../../../../../docs/decisions/0005-chat-scope.md#organizing-from-a-conversation)) |
| `ai_tools_help.cpp` | Lessons and capabilities adapter | `help_lessons`: Archivist's own lessons for "how do I ..." questions (see the [Tutorials README](../Tutorials/README.md)); `help_capabilities`: what the app can do and whether it can now (see the [Capabilities README](../Capabilities/README.md)) |
| `../Orchestration/task_tools.{h,cpp}` | Tasks adapter (registered) | `tasks_assign`, `tasks_list`, `tasks_get`, `tasks_steer`: assigning and steering delegated Agent tasks, offered only to an Agent with `tasks.delegate` (see [ORCHESTRATION.md](../Orchestration/ORCHESTRATION.md#assigning-from-a-chat-1c)) |
| `../Orchestration/agent_draft_tool.{h,cpp}` | Agent drafts (registered) | `agents_draft`: proposes a format 2 Agent definition, saves nothing; its link opens the editor. `agents_edit`: changes the draft open in the editor beside this chat, by draft id and revision (see [AGENT_MODEL.md](../Agents/AGENT_MODEL.md#editing-one-draft-one-set-of-commands)) |
| `../Studio/studio_tools.{h,cpp}` | Studio (registered) | `studio_read`, `studio_session`, `studio_edit`, `studio_test`: the conversation's way into the open Studio draft, offered when a draft is open or a team is asked for; they call the store through `Studio::Gateway` and can't allow spending or read an agent's private conversation (see [STUDIO.md](../Studio/STUDIO.md)) |
| `../Orchestration/task_executor.{h,cpp}` | Task execution | the same read-only Library `Definition`s, run for delegated tasks under the task's grants (`library.read`, its Library as the only scope), recorded in `agent_task_tool_calls`; plus `agents_delegate` inside a harness (see [AGENT_FOUNDATION.md](../Orchestration/AGENT_FOUNDATION.md)) |
| `ai_tools.cpp` | Execution | `invoke`: parse → `authorize` (the Agent's permission, see [Permissions](#permissions), the consumer's allowed modes) → run → cancellation, reported to a `Recorder`; `execute` is `invoke` with the chat recorder (`ai_tool_executions` row and `tool.*` events) |

Dependency direction (no cycles):

```
ai_runtime.cpp ──► ai_tools.h
                      ▲
ai_tools.cpp (executor) ──► ai_tools_definition.h ◄── ai_tools_catalog.cpp
                                   ▲
            ai_tools_read.cpp, ai_tools_mutation.cpp, ai_tools_workspace.cpp
                 │                    │                     │
                 ▼                    ▼                     ▼
          Libraries, retrieval   Libraries, edit_proposals  Workspace gateway/catalog
```

Each family depends on `ai_tools_input.h` for parsing and schemas. The
executor and the catalog depend on no family's domain.

A family whose domain already depends on AI (Orchestration) can't be listed
in the catalog without an include loop. It registers itself instead, through
`registerToolFamily` in `ai_tools_definition.h`, before the AI runtime
starts (`main.cpp` calls `TaskTools::registerTaskTools()` and `AgentDraftTool::registerAgentDraftTool()`). The contract
snapshot doesn't register it, so its fixture covers the built-in families;
`tests/core_task_tools_test.cpp` covers the registered families.

## Edit proposals and transactions

The mutation tools (`create_file`, `patch_file`, `create_directory`, `rename_file`, `move_file`) only propose. `edit_proposals` and `edit_transactions` apply what a person approves. The rules:

```text
mutation tools run with executionMode=proposal and never write during the model turn
a person approves before any file changes
every path is Library-relative and stays inside the Library root
symlink sources are rejected, not followed
patch, rename and move proposals record exact SHA-256 preconditions
partial approval permanently rejects the unselected operations in that proposal
a stale batch fails before its first write
a failure or stale state mid-run rolls back the operations already done
a failed rollback is kept as a failed transaction, never hidden
only the latest completed transaction in a Library can be undone
undo checks Archivist's recorded post-state before reversing anything
directories Archivist created are removed by undo only while still empty
a step may go into a folder an earlier step of the same proposal creates; approving it without that step fails before any write
undo counts a folder as empty when all it holds is what the same transaction put there
a warning while syncing after the write does not mark the transaction failed
there is no delete-file or arbitrary-shell operation, on purpose
```

After an applied edit or an undo, `ChatStore` reports it and the Library's catalog, text index, directories and Git status refresh.

## Capability resolution

A chat run doesn't pick tools with one regex per family any more. It builds
an `AITools::ResolveRequest` (the consumer, the Agent's grants, whether the
chat has a Library or a Git repository, families the message points at, tools
`tools_find` activated, and the model profile's tool count and byte budget)
and `AITools::resolve` sorts every registered tool into one of three states,
each with a reason:

| State | Reasons | Meaning |
| --- | --- | --- |
| `offered` | `core`, `asked`, `activated`, `required` | sent with the request; `required` is a tool the prompt itself tells the model to call (`skills_load` when skills are listed), never trimmed for budget |
| `deferred` | `not_asked`, `budget` | not sent, but `tools_find` can activate it |
| `withheld` | `permission`, `unavailable`, `consumer` | out of reach this run; `tools_find` never returns it |

Core tools (the six Library reads) are offered whenever the chat has a
Library and the Agent may read it: retrieval can find the wrong excerpt, and
the old rule of offering no tools once retrieval found something left the
model unable to look further. A question retrieval already answered still
gets one round of tool calls before it must answer. `tools_find` is offered
whenever anything is deferred; it searches names, descriptions and guidance,
activates up to five matches for the next round, and is recorded like any
other call. The run emits `tools.resolved` (profile, the three lists, the
definition bytes) and `tools.activated`, so every omission is observable.
Skills ([SKILLS.md](../Skills/SKILLS.md)) are chosen the same way, without a
model call; the `skills` family is offered only when a skill is listed, and
a listed skill lifts the one-round cap on grounded questions.

`AITools::present` turns the offered ids into provider definitions for the
profile: compact models get each tool's "Use when / Not for" guidance and an
example in the description. An invalid input's error carries the tool's
example in `details.example`, so a model can correct itself in one round.

In a chat reply, a read (families read, search, git) repeated with the
exact same input is not run again: the model gets `{"repeated": true}` and a
note that the result is above, and the run records `tool.repeated`. Any call
with side effects (a command, an edit proposal) clears the list, so a read
after a change runs.

`AITools::validateCatalog` checks every registered tool (family set, schema is
an object, the example passes the tool's own parser, guidance names only real
tools). The contract test calls it for the built-in families, and the task,
Lab and Studio tests call it after registering theirs.

## Adding a tool

1. Pick the family it belongs to (or add one: declare `QList<Definition>
   yourFamilyTools()` in `ai_tools_definition.h`, define it in a new
   `ai_tools_<family>.cpp`, append it in `ai_tools_catalog.cpp` and list the
   file in `frontend/CMakeLists.txt`).
2. Write the handler beside the family's other handlers:
   `QVariantMap handler(const QVariantMap &parsedInput, Context &context)`.
   Call `ReadTools::throwIfCancelled(context)` around slow steps; throw
   `ToolError` for expected failures.
3. Append a `Definition`: id, name, description, permission, execution mode,
   JSON schema (`objectSchema`, `stringSchema`, ...), a parser built from
   `strictObject`/`stringField`/`intField`/... that matches the schema, and
   input and output summaries for the `tool.started`/`tool.completed` events.
   Parsers, handlers and summaries are plain functions or captureless lambdas.
4. Give it `Traits` with `applyTraits` at the end of the family function:
   its family, when to use it and when not, an example input, side effects
   and concurrency. Mark it `core` only if nearly every run with that family
   needs it. Which runs it is offered in follows from its family (see
   [Capability resolution](#capability-resolution)); a family that only some
   runs need gets an availability rule in `ai_tools_resolve.cpp`.
5. Record the contract: run `core-ai-tool-contracts-test` with
   `ARCHIVIST_UPDATE_TOOL_CONTRACTS=1`, review the
   `tests/fixtures/ai_tool_contracts.json` diff, and add behavior tests to
   `tests/core_ai_test.cpp`.

The executor, permission rules and persistence need no change for a new tool
that uses an existing permission level and execution mode. A new execution
mode needs a line in `requiredPermission` (`ai_tools_catalog.cpp`), or every
tool in it is refused.

## Permissions

There is one set of permissions: the Agent permissions in
[`Agents/agent_policy.h`](../Agents/agent_policy.h), which the agent editor and
the Studio list from `AgentPolicy::permissionCatalog()`. A tool's
`permission` field (`read-only` or `safe-local-mutation`) only records how
risky it is in `ai_tool_executions`; it grants nothing.

| Tools | Agent permission (editor title) |
| --- | --- |
| Library reads (`directMode`) | `library.read` (Read the Library) |
| Edit proposals (`proposalMode`) | `library.propose_edits` (Propose edits) |
| `workspace_*` | `workspace.arrange` (Arrange the workspace) |
| `tasks_*` | `tasks.delegate` (Assign tasks) |
| `studio_*` | `studio.edit` (Edit drafts), and only from the Studio's own conversation (`Context::studio`) |
| `agents_edit` | `studio.edit` (Edit drafts), the same permission: it changes the unsaved draft open in the agent editor beside the chat (in the Workbench, or a saved Agent selected in the Studio), never permissions or budgets; the person saves |
| `lab_*` | `lab.experiment` (Run experiments), off by default: Intelligence Lab experiments with scripted models within the default limits; paid runs and higher limits stay with a person (see the Lab's [LAB.md](../Lab/LAB.md#for-agents-inside-archivist)) |
| `run_command`, `job_*`, `project_commands` | `code.execute` (Run commands), off by default; the network also needs `code.network`, and a computer without a sandbox `code.unsandboxed`; see [EXECUTION.md](../Execution/EXECUTION.md) |
| `git_*` (reads) | `library.read`, only when the Library is in a Git repository |
| `worktree_start`, `git_commit` | `code.worktree` (Work on its own branch), off by default; delegated tasks only. Inside that worktree a task's `edit_file`, `create_file` and `patch_file` are written directly (`Context::isolatedWorktree`); see ORCHESTRATION.md "Engineering in a task" |
| `chats_overview`, `chats_organize` (`organizeMode`) | none: they read names and record proposals; nothing changes until a person applies the proposal, which re-validates it. Linking a Library this way is the person's choice on the card, never the model's |
| `tools_find` | none: it reads the registry and this run's resolution |
| `skills_load`, `skills_read` | none: only skills this run listed (a Library's skills are listed only with `library.read`); see [SKILLS.md](../Skills/SKILLS.md) |
| `capability_request` | none: it files a request for a person to review and changes nothing else; see [IMPROVEMENT.md](../Improvement/IMPROVEMENT.md) |
| `quartermaster_review`, `toolsmith_skill_candidate` | `capabilities.develop` (Improve skills), off by default: review capability health, and write a candidate skill for an approved request, which stays inactive until a person promotes it |
| `mcp_<server>_<tool>` | `integrations.use` (Use connected tools), off by default: tools of MCP servers the person listed and refreshed; only read-only ones unless the person allowed one by name; see [MCP.md](../Mcp/MCP.md) |
| `help_*`, `agents_draft` | none: they read Archivist itself or save nothing (`agents_draft` proposes a new Agent the person creates) |
| a chat reply on a paid provider | `models.paid` (Use paid models) |

`AITools::requiredAgentPermission` holds this mapping. `execute()` refuses a
tool when `Context::grantedPermissions` lacks its permission, and refuses any
tool whose mode has no mapping, naming the permission to turn on. A chat
reply offers only the tools its Agent's permissions allow and tells the model
which ones it lacks, so it can say what to turn on. An Agent that never set
a policy has `AgentPolicy::defaults()`, which allows what a chat reply always
could. To gate something new, add a permission to `agent_policy.cpp` (it then
shows in both editors) and map the mode to it; never add a check only the
code knows about. `core-ai-test` fails when a tool needs a permission the
editor doesn't list.

## Contract snapshot

`tests/core_ai_tool_contracts_test.cpp` pins every tool's id, name,
description, schema, discovery for all 32 `Availability` combinations,
ordering, permission, execution mode, invalid-input errors, lifecycle event
payloads with summaries, outputs, stored execution records, and the request
each workspace tool sends to the gateway. A refactor must leave the fixture
unchanged; a deliberate contract change re-records it and shows up in review.
