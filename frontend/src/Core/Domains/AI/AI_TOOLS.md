# AI tools

The tools an agent can call during a run: Library reads, Library edit
proposals and `workspace_*` arrangement tools. The rest of the app uses only
`ai_tools.h`; everything else here is internal to the AI domain.

## Modules

| File | Layer | Owns |
| --- | --- | --- |
| `ai_tools.h` | Contract (public) | `ToolError`, `Context`, `Availability`, `providerTools`, `execute`, `executionsByRun` |
| `ai_tools_definition.h` | Contract (internal) | `Definition`, permission and execution-mode names, family entry points |
| `ai_tools_input.{h,cpp}` | Validation | strict-object parsing, field checks, `InvalidInput`, JSON schema builders |
| `ai_tools_catalog.cpp` | Catalog | combines the families, sorts by id, provider discovery rules |
| `ai_tools_read.{h,cpp}` | Library adapter (read) | six read-only tools: definitions and handlers |
| `ai_tools_mutation.cpp` | Library adapter (proposals) | five proposal tools: definitions and handlers; never writes files |
| `ai_tools_workspace.cpp` | Workspace adapter | eight `workspace_*` tools (`workspace_template` lists, applies, saves, defines and deletes workspace templates); the only tools file that includes Workspace headers |
| `ai_tools_help.cpp` | Lessons and capabilities adapter | `help_lessons`: Archivist's own lessons for "how do I ..." questions (see the [Tutorials README](../Tutorials/README.md)); `help_capabilities`: what the app can do and whether it can now (see the [Capabilities README](../Capabilities/README.md)) |
| `../Orchestration/task_tools.{h,cpp}` | Tasks adapter (registered) | `tasks_assign`, `tasks_list`, `tasks_get`, `tasks_steer`: assigning and steering delegated Agent tasks, offered only to an Agent with `tasks.delegate` (see [ORCHESTRATION.md](../Orchestration/ORCHESTRATION.md#assigning-from-a-chat-1c)) |
| `../Orchestration/agent_draft_tool.{h,cpp}` | Agent drafts (registered) | `agents_draft`: proposes a format 2 Agent definition, saves nothing; its link opens the editor. `agents_edit`: changes the draft open in the editor beside this chat, by draft id and revision (see [AGENTS.md](../Agents/AGENTS.md#editing-one-draft-one-set-of-commands)) |
| `../Studio/studio_tools.{h,cpp}` | Studio (registered) | `studio_read`, `studio_session`, `studio_edit`, `studio_test`: the conversation's way into the open Studio draft, offered when a draft is open or a team is asked for; they call the store through `Studio::Gateway` and can't allow spending or read an agent's private conversation (see [STUDIO.md](../Studio/STUDIO.md)) |
| `../Orchestration/task_executor.{h,cpp}` | Task execution | the same read-only Library `Definition`s, run for delegated tasks under the task's grants (`library.read`, its Library as the only scope), recorded in `agent_task_tool_calls`; plus `agents_delegate` inside a harness (see [AGENT_FOUNDATION.md](../Orchestration/AGENT_FOUNDATION.md)) |
| `ai_tools.cpp` | Execution | parse → the Agent's permission (see [Permissions](#permissions)) → run → cancellation → `ai_tool_executions` row and `tool.*` events |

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
a warning while syncing after the write does not mark the transaction failed
there is no delete-file or arbitrary-shell operation, on purpose
```

After an applied edit or an undo, `ChatStore` reports it and the Library's catalog, text index, directories and Git status refresh.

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
4. If the tool should only be offered in some runs, extend
   `providerTools` in `ai_tools_catalog.cpp` and `Availability`.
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
