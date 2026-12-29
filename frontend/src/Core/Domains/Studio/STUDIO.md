# Agent and Swarm Studio

Where a person designs one agent or a team of agents: on a canvas, as YAML,
in an inspector, or by asking in the conversation. All four edit the same
draft through the same validated commands, so they can't disagree.

Open it from **Studio** in the top bar (Ctrl+Alt+A), or ask the
conversation for a team ("set up a research department").

## The pieces

| Piece | Where | Role |
| --- | --- | --- |
| Document and commands | `studio_document.{h,cpp}` | The `archivist.studio` document (a harness plus presentation and variants), `validate()`, `graph()`, and `StudioCommands::apply`: the only way a draft changes |
| YAML | `studio_yaml.{h,cpp}` | A small, strict YAML reader and writer with line and column errors |
| Storage | `studio_repository.{h,cpp}`, migration `0028.sql` | Drafts, saved versions, private agent conversations, runs |
| Lab | `studio_lab.{h,cpp}` | Runs a draft or one of its agents in a disposable profile on its own thread |
| Gateway | `studio_gateway.{h,cpp}` | How code off the UI thread (the AI tools) asks the store for something |
| AI tools | `studio_tools.{h,cpp}` | `studio_read`, `studio_session`, `studio_edit`, `studio_test` |
| Store | `App/Domains/Studio/studio_store*.{h,cpp}` (QML `Studio`) | The open draft in memory: revision, undo history, selection, conversations, runs, spending |
| Canvas primitives | `qml/App/Graph/` | Grid, viewport, node, edge, port, tool palette, design tokens. Nothing about agents |
| Studio surfaces | `qml/App/Workbench/Studio/` | The graph view, agent card, inspector (the Selection tab), YAML view, Test view, private conversation, context chips |
| Workspace templates | `Core/Domains/Workspace/workspace_compose.cpp`, `App/Domains/Workspace/workspace_store_templates.cpp` | The Workbench and Immersive arrangements, and a person's own |

```text
canvas    inspector    YAML    conversation (studio_edit)
   \          |          |          /
    +------ StudioStore::applyAll(commands, origin, expectedRevision)
                         |
              StudioCommands::apply   validates, refuses or returns a new document
                         |
        one document  →  undo history  →  queued database write
```

## The document

```yaml
contract: archivist.studio
version: 1
harness:            # exactly the archivist.harness contract (agents/README.md)
  id: research-desk
  coordinator: lead
  members: [...]
  connections: [...]
personalities:      # each built agent's role, summary, personality, instructions and extensions
  reviewer: {role: "...", text: "...", instructions: "...", extensions: {hexaco: {...}}}
identities:         # each member's immutable id; conversations belong to it, not to the handle
  reviewer: 6f1c...
fixtures:           # files each Library scope starts with in a test (20 files, 200 KB each)
  workspace: [{name: plan.md, text: "..."}]
sketch:             # relationships the runtime can't execute yet; never run
  connections: [...]
variants:           # named alternatives of a personality, role or summary
  reviewer.personality:
    - {name: thorough, value: "..."}
    - {name: concise, value: "..."}
presentation:       # where cards sit, the camera, snapping; never part of what runs
  nodes: {lead: {x: 0, y: -20}}
  camera: {x: 0, y: 0, zoom: 1}
```

- `harness` and `personalities` are what runs. `definitionHash` covers the
  definition (harness, personalities, sketch, variants) and never
  `presentation`, `identities` or `fixtures`, so moving a card or panning
  doesn't make a draft "changed" or a version stale.
- A member is either **built** (its role, personality, instructions and
  engine live in this document) or **bound** to a saved Agent
  (`agentId`): then those belong to the Agent, and the swarm only narrows
  what it may do here. A bound member is edited in the inspector, which
  edits the saved Agent itself through the Agent editor's draft
  ([AGENT_MODEL.md](../Agents/AGENT_MODEL.md)); `agent.set` on its behaviour is
  refused with that explanation. "Open in Studio" from the Agent editor
  makes a one-member draft bound to the Agent.
- A relationship the runtime can't execute (`informs`, or a shape the
  harness rules refuse) is kept under `sketch`, drawn dashed, labelled
  "sketch only" and never sent to the runtime. It isn't pretended to work.
- Keys that look like credentials, and values that look like provider keys,
  are refused everywhere a document enters (YAML, import, commands) with
  `CREDENTIAL_REFUSED`. Models are named by provider and model id only.

## Rules

- **One writer.** Every surface calls `Studio.apply` / `applyAll`. A batch
  is all-or-nothing. `document.replace` (the YAML editor) and `layout.view`
  (the camera) are refused from the conversation's tools.
- **Invalid text never destroys a draft.** YAML that doesn't parse or
  validate leaves the draft as it was and reports the line.
- **Stale edits fail closed.** An edit from the conversation carries the
  draft id and the revision it read (`studio_edit {draft_id,
  expected_revision}`); another draft or a different revision returns
  `STALE_DRAFT` and changes nothing.
- **Runs are pinned.** A run copies the document it starts with. Editing
  the draft afterwards doesn't change a run in progress.
- **Tests are isolated.** The lab runs in a new temporary profile. Each
  Library scope gets its own folder holding only that scope's fixtures, so
  one scope's members never see another's files. A bound member runs a
  snapshot of its saved Agent (the locked version if the draft pins one,
  else the current definition) under the same id, and nothing else of it:
  no chats, memories or tasks; a bound member with no snapshot refuses the
  run (`HARNESS_BINDING`). Nothing is read from or written to the person's
  conversations, memories or Libraries.
- **Spending is the person's.** A draft on a paid provider is refused
  (`PAID_NOT_AUTHORIZED`) until the person allows spending with a limit in
  the Test tab. `StudioStore::authorizeSpending` is not reachable through
  the gateway or any tool. Tests use a scripted model and cost nothing.
- **Only the Studio's conversation edits.** `Studio.chatId` is the chat in
  the Studio's Chat panel. The `studio_*` tools are offered to it, or for one
  message that asks for a team, and `AITools::execute` refuses them anywhere
  else with `permission_denied`. The chat's agent also needs the "Edit
  drafts" permission (`studio.edit`), which agents have unless a person turns
  it off in the agent editor; `agents_edit`, which edits a selected saved
  Agent's definition (and the Workbench editor's draft), needs the same one. Migration 29 gave it to saved agents that still
  had every default permission; one a person had restricted stays restricted. A draft that is still open after leaving is
  not shown to other conversations.
- **YAML never overwrites a newer edit.** The YAML view applies its text
  with the revision it was taken at; text from an older revision is refused
  (`STALE_YAML`) when the definition changed since; moving cards or the
  camera doesn't count. A definition change is written, and its revision
  moved, before views hear of it. While you type, a change from the canvas, inspector or
  conversation leaves your text alone and the bar offers "Apply mine" or
  "Use the draft's"; auto-apply waits for that choice.
- **The inspector shows what runs.** A bound member's card and inspector read
  `AgentVersions::resolve`, as runs do: its locked version, else the saved
  Agent. Unsaved edits to it run once saved.
- **Selection is not authorization.** Selecting an agent puts `@agent`
  references on the conversation as removable chips. It never exposes that
  agent's private conversation: no gateway action or tool returns
  `studio_messages`.
- **Activity is real.** A card lights and a line pulses only from the
  runner's task events, never from a timer.

## Conversations

The Studio's Chat panel has two kinds of recipient, shown in the bar above
it:

- **Designer**: the ordinary conversation, with the draft's state and the
  `studio_*` tools. It edits the draft with the person.
- **An agent** (`Talk` on a card or in the inspector, or "let me talk to
  the reviewer"): a private conversation with that agent as drafted, run in
  the lab. It has its own composer and history, kept per agent identity in
  `studio_conversations.member_uid` (migration 30), so a renamed agent keeps
  its history and a new agent given an old handle starts empty; the main
  composer steps aside while it is open.

## The Selection tab

One page per thing, in plain words. An agent: the same editor as the
Workbench's Agent sheet (`AgentDefinitionEditor`): name, model (every model
of every provider in one list), role, personality, instructions, personality
tuning, and for a bound agent its memory and a Save to the Agent; then "In
this swarm" (what it may do here, only narrowing) and who it works with. A
relationship: gives work to, or reviews. The swarm: its name, purpose, who
starts, and saved versions. Everything else the document can hold (named
variants, budgets per review, sampling, memory scopes) stays reachable in
the YAML and through the conversation, but isn't a control until it is
clearly defined.

## Entering, leaving and the lock

Coming in starts a new chat, from the top bar, from Home, and when the app
was closed in the Studio and opens there again (`studioFound` in
`DockWorkspace.qml`). It puts what was open away in
the Well and locks the arrangement (`WorkspaceStore::setArrangementLocked`):
every panel stays in place and every tab in its panel. The dividers still
move, and the sizes are kept as the person's own layout. Leaving unlocks it,
puts the previous panels back and selects the previous chat. A Studio chat
left without a message is used again next time. The Layout menu in the
canvas header unlocks, saves the arrangement as `my_studio_layout` or
`my_studio_large_canvas` (ordinary templates, used on entry when present)
and restores the built-in one.

## How a team is laid out

`layout.arrange` ("Tidy up", and every change of structure made by the
conversation) places agents as an org chart (`OrgChart` in
`studio_document.cpp`): whoever starts on top, the agents they give work to
centred underneath, a reviewer under the work it checks, left to right in
the order work passes between teammates. More than five plain workers under
one manager wrap onto staggered rows. Agents nobody gives work to stand
below. The conversation never places agents: positions in its commands are
ignored, so the picture always matches who works for whom. A person can
still drag a card anywhere; it stays until the team itself changes through
the conversation.

## Layouts and templates

A **layout** is where panels are. A **template** is a recipe: named slots
and what each holds, bound to the current draft when it is applied, so it
names no ids. `studio_workbench` and `studio_immersive` are built in. A
person's own are JSON files in `<profile>/workspace-templates/`, saved from
the Layout menu or by asking the conversation (`workspace_template`).

Entering the Studio applies a template as a temporary arrangement; leaving
puts the previous arrangement back. Locks and preferences are honoured by
the same compose path every other arrangement uses.

## Files meant to be edited by hand

| To change | Edit |
| --- | --- |
| Grid spacing (keep `StudioDocument::gridStep` equal: cards snap to the lines), lights, card glass, relationship colours, motion | `qml/App/Graph/SpatialTokens.qml` |
| How an agent card looks | `qml/App/Workbench/Studio/AgentCard.qml` |
| The built-in Studio arrangements | the template list at the top of `workspace_compose.cpp` |
| What the conversation is told about the Studio | the tool descriptions in `studio_tools.cpp` |
| The commands and their help text | `StudioCommands::catalog()` in `studio_document.cpp` |
| A draft | its YAML, in the Studio or exported as `.studio.yaml` |

## Tests

| Test | Covers |
| --- | --- |
| `core-studio-test` | YAML, the document, every command, validation, sketches, variants, references |
| `core-studio-lab-test` | Planning a run, isolation, authorization, cancellation, failure, identity-keyed conversations, snapshots of saved Agents, per-scope fixture Libraries and Agent trials, with a scripted model |
| `studio-store-test` | The store over a real database: one history across surfaces, stale and invalid edits, privacy of agent conversations, spending, pinned runs, restart, variants, the tools' refusals |
| `core-ai-runtime-test` | A real turn: the Studio's conversation may edit, any other is refused |
| `core-ai-tool-contracts-test` | The tools' schemas (snapshot) |

Run one with `npm run test:native -- -R '^studio-store-test$'`.

## Spending

- A test's limit is the run's: `StudioLabPlan::authorized` lowers every
  budget in the document to fit the allowed spend and never raises one. The
  run's cap and each member's cap are both enforced by the task runner; a
  member's own budget (or a saved Agent's `taskBudgetMicros`) can only be
  smaller than the run's.
- `costProfile` says whether a draft can bill (any member on a paid provider
  with `models.paid`), and so whether the Test tab asks for a limit.
- An authorization belongs to one draft and one Agent. Opening another draft
  or another Agent stops a running test and clears the limit, so it never
  carries over.
- Cancelling a test stops its tasks; what was spent until then is recorded
  with the run.

## Limits

- Only `delegates` and `reviews` execute, in the shapes the harness rules
  allow. Everything else is a sketch.
- A test's Libraries hold only the draft's fixtures. Agents that need the
  person's own files can't be tested against them, by design.
- A real-model run needs the person to allow spending in the Test tab;
  nothing automated does it.
- The canvas is 2D drawn with depth (shadow, bevel, tilt). There is no 3D
  scene.

## Known gaps

Recorded in the final stabilization pass (PR 212), not built:

- A saved swarm runs only in the Studio's lab (a disposable profile) and from
  the command line (`Export runnable`, then `npm run harness -- run`). There
  is no way to start one from a Workbench chat against the person's own
  Libraries, and so no Workbench view of its delegation, status, cancel,
  results or artifacts. A saved Agent works in the Workbench as a chat's
  agent, and an Agent with `tasks.delegate` assigns tasks to other saved
  Agents (`tasks_*`), whose status and results show in the task views.
- Locking a member to a version is done in the YAML (`agentVersion`); the
  inspector shows it but has no control for it.
- Shared memory between Agents doesn't exist yet: everything an Agent recalls
  is its own (see "Memory and permissions" in the Agents README).
