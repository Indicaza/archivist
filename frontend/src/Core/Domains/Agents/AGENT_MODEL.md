# Agents

The authoritative description of what an Agent is in Archivist, how it is stored, edited, compiled into instructions and run. Other documents link here instead of repeating it: [STUDIO.md](../Studio/STUDIO.md) for swarms, [ORCHESTRATION.md](../Orchestration/ORCHESTRATION.md) and [AGENT_FOUNDATION.md](../Orchestration/AGENT_FOUNDATION.md) for tasks and harnesses, [AI_TOOLS.md](../AI/AI_TOOLS.md) for the conversational tools.

## The model

An Agent has eight areas. Only the first four are behaviour a person writes; the rest stay structured because the runtime enforces them.

| Area | What it holds | Where |
| --- | --- | --- |
| Identity | the persistent id, the display name, created/updated/archived times | `agents` row |
| Role | one short line: what it is for | `role` |
| Personality | who it is, in markdown, plus optional extensions (HEXACO) | `personality`, `personality_extensions` |
| Instructions | how it works: goals, steps, rules, answer shape, in markdown | `instructions` |
| Engine | provider, model and its controls | `generation_config` |
| Tools | the permissions it holds | `policy_config.permissions` |
| Memory | the context compiler and its settings (recent messages or assembled context, recall scope) | `context_compiler_*` |
| Policy | approvals, budget per task, attempts, delegation depth and count | `policy_config` |

Runtime truthfulness rules (how to use tools, cite evidence, report errors and spending) are not part of any Agent. Each mode adds its own (`ai_runtime.cpp`, `task_prompt.cpp`), after the Agent's text, and a character can't change them.

### Definition format 2

```yaml
name: Mira
role: Keeps the archive and finds things in it.
personality:
  text: An eccentric, thoughtful old wizard who loves a good index.
  extensions:
    hexaco: {enabled: true, version: 1, traits: {openness: 0.95, conscientiousness: 0.7}}
instructions: |
  - Cite the file you read.
  - Say when you didn't find something.
generation: {provider: openai, model: gpt-6.1-terra, maxOutputTokens: 4000}
context: {compiler: {id: context-assembly, version: 3}, config: {...}}
policy: {permissions: [library.read, models.paid], taskBudgetMicros: null, maxAttempts: 2, ...}
```

`AgentPortable::definition` gives exactly this from a stored Agent, and nothing else: no id, timestamps, chats, memories, keys or paths. Exports (`.archivist-agent.json`, `formatVersion: 2`), versions, Studio snapshots and the editor's YAML view all use it.

Blank text is stored as `""`, never null. Extensions this build doesn't know are kept verbatim and never interpreted, so a round trip loses nothing (`theDefinitionRoundTripsAndCarriesNoIdentityOrSecrets`).

### Defaults

A new Agent is neutral: no role, personality or instructions, extensions off. It inherits nothing from the built-in Agent. Its context is assembled (context-assembly v3: memories, Wiki claims, recalled messages and Library evidence within the budget). Until migration 48 every Agent, the built-in one included, started on recent-history v1, which reads no memory at all; the migration moves Agents still on that untouched seed context and leaves any context a person changed. The built-in **Archivist Default Agent** has its own explicit definition (`AgentLegacy::builtInRole`, `builtInPersonality`, `builtInInstructions`), shown and editable like any other.

Starters (`AgentStarters`) are ordinary definitions with original text: Blank, Research assistant, Critical reviewer, Creative collaborator, Dungeon master and Fictional companion. Choosing one fills a new draft; nothing links the Agent back to it.

## Identity, versions and sessions

```text
definition   what the Agent is told and may do (format 2 above)
identity     the persistent id; never reused, never derived from the name
version      an immutable snapshot of the definition, pinned on every save (agent_versions)
session      a chat, a task or a Studio conversation; it records the version it ran
assignment   what a swarm or a chat lets it do there; it only narrows
```

- **Duplicate** creates a new identity with the same definition and no history (`duplicateAgent`, optionally on another model).
- **Changing the model** keeps the identity; it is a new version.
- **Editing** never changes a run already pinned to an earlier version.
- **Restoring a version** replaces the definition only; chats and memories are untouched.
- **Renaming** keeps the id, history and conversations.
- **Archiving** keeps the row; an archived id is never reused.
- The display name, a Studio member's handle (`@writer`), a graph node id and the persistent id are different things. Studio conversations are keyed by the member's identity (`member_uid`), never the handle: a bound member's is its Agent's id, a member made in the swarm gets `member:<uuid>` when it is added. That uid survives renaming the handle, undo, redo and YAML edits; a uid a document doesn't own (a copied one, another member's, an Agent id) is replaced, so no member inherits another's conversation. A swarm holds each saved Agent once.
- A swarm owns its topology and assignments. It never rewrites a saved Agent: a bound member's role, personality, instructions and model are edited in the inspector, or from the Studio's conversation with `agents_edit` once the member is selected, and both edit the Agent itself.
- **What a bound member runs** is `AgentVersions::resolve`: the version the swarm locks it to (`agentVersion` in the YAML), else the Agent's saved definition. The Studio's cards, its inspector, its tests and harness launches all read it, and the inspector says which version runs; unsaved edits never run.

## Editing: one draft, one set of commands

Every edit goes through `AgentCommands`, whoever makes it: a field in the Workbench editor or the Studio inspector, a slider, a preset, the YAML view, a starter, a restored version, or the conversation's `agents_edit` tool.

```text
agent.set           {field, value}   name, role, personality, instructions, provider, model, controls,
                                     permissions, approvalRequired, taskBudgetMicros, maxAttempts,
                                     maxDelegationDepth, maxDelegatedTasks, context
context.set         {compiler?, settings}   one context setting at a time; the rest is kept (null removes a key)
extension.enable    {extension, enabled}
trait.set           {extension, trait, value}   value null resets it; turns the extension on
trait.reset         {extension}
preset.apply        {extension, preset}
definition.replace  {definition}
```

A command returns a new definition or a refusal (`INVALID_COMMAND`, `INVALID_VALUE`, `NOT_FOUND`, `NO_CHANGE`); a batch is all or nothing. Commands that change what an Agent may do or spend (`isSensitive`: permissions, approvals, budgets, delegation, `definition.replace`) are the person's: the conversation is refused them.

`AgentDraftStore` (App) holds the one open draft that both surfaces show:

- undo and redo (single-field edits within 1.5 s coalesce), dirty state, changed paths, revert, cancel;
- a draft id and a revision. The conversation must send both (`agents_edit {draft_id, expected_revision, commands}`); another draft or an older revision is refused (`STALE_DRAFT`, `STALE_REVISION`) and nothing changes;
- only the chat the editor is open beside reaches it (`AgentDrafts::Gateway`, the same pattern as the Studio's);
- save sends the `updatedAt` it started from. If someone saved since, the save is refused (`STALE_AGENT`) and the editor shows both: use the newer one, or save mine over it;
- the last change and who made it ("from the conversation") are shown in the editor's header;
- the YAML view sends the revision its text was taken at (`applyYaml(text, baseRevision)`). Text from an older revision is refused (`STALE_YAML`), so it never replaces a newer edit, permissions included. Untouched text follows the draft; edited text is kept, and when the draft moves under it the editor offers "Use the draft's" or "Apply mine over it" (one undoable step). The Studio's YAML view works the same way.

The Workbench editor is modal, so **Refine in chat** tucks it into a pill at the top of the window: the draft stays open beside the chat it was opened from, the chat can change it with `agents_edit`, the pill says when a change came from the chat, and **Open editor** brings it back. In the Studio the inspector sits beside the chat, so nothing needs tucking.

From a conversation, `agents_edit` needs the "Edit drafts" permission (`studio.edit`), the same as the Studio's tools, and reaches only the draft open beside that chat.

Limits are one set, in `agent_schemas.h`, for the editor, YAML, imports and the Studio: name 120 characters, role 200 (one line), personality 20,000, instructions 50,000.

The Workbench editor (`qml/App/Agents/AgentEditorSheet.qml`, a centered modal laid out as a page: `AgentDefinitionEditor` with `document: true`) and the Studio inspector (the same editor as a compact form) both render `AgentDefinitionEditor`. In the Studio, a member bound to a saved Agent is edited through `AgentDraftStore`; a member that exists only in the swarm is edited through the Studio's own commands (`StudioMemberModel`). Assignment settings ("In this swarm") stay separate from the definition.

### Profile images

A portrait is the Agent's photo or, without one, its initial on its hue, always a circle (`qml/App/Agents/AgentPortrait.qml`, used by the editor, Studio cards, the inspector, Talk and the chat's agent picker). The photo belongs to this profile, not to the definition: `AgentStore.setAvatar` crops the chosen image to a 256 px circle (so every renderer shows it round) and keeps it as `<profile data>/agent-avatars/<agentId>.png`. It is not part of a version, an export, a duplicate or anything sent to a model, and deleting the Agent removes it. A new Agent's photo is a preview (`previewAvatar`) until it is created.

## How behaviour is compiled

`AgentBehavior::compile` is the only compiler. Every surface uses it: Workbench chats, direct conversations, Studio conversations and tests, delegated tasks and harness members. Sections, in order:

```text
identity      "You are <name>." and the role             authored
personality   the personality text                      authored
tuning        each enabled extension's guidance          generated
instructions  the instructions                          authored
integrity     character never changes what is reported   runtime (only when there is character)
```

A blank Agent compiles to the identity line alone. Tuning opens by saying that the personality text wins where they disagree. The integrity section says that tools, actions, spending, errors, permissions and evidence are reported truthfully even when the character would not; a dishonest or deceptive character is still a character. The compiler is deterministic. The editor's Advanced section shows the compiled sections with their origin and an estimated token count.

## Personality extensions

An extension is a small built-in class registered in `PersonalityExtensions::registry()`. It declares its dimensions and presets (editors, YAML and the conversation read `catalog()`; none hardcodes a framework), validates and migrates its own settings, and contributes guidance lines. Guidance is derived on every compile; it is never written into the person's text. Extensions describe character only: nothing they hold can grant a permission, raise a budget or change what the runtime enforces.

### HEXACO

`HexacoExtension` (`hexaco`, version 1) has six continuous dimensions, each from 0 to 1 with 0.5 neutral: Honesty-Humility, Emotionality, Extraversion, Agreeableness, Conscientiousness and Openness to Experience. It is off by default. Values near neutral add nothing. Values further out produce graded lines ("slightly", "clearly", "strongly"). Presets: Patient mentor, Blunt critic, Curious explorer; "Reset all" returns every dimension to neutral. It is a writing aid inspired by the HEXACO model, not an assessment: there are no facets, no questionnaire items and no scoring.

### Adding a framework

1. Add `<name>_extension.{h,cpp}` in this folder with a class derived from `PersonalityExtension`: `id()` (lowercase, dots allowed, such as `acme.temperament`), `version()`, `title()`, `summary()`, `dimensions()`, optional `presets()`, `normalize()` (refuse anything out of range or unknown with a reason; migrate older versions first) and `guidance()` (empty when off or neutral).
2. Register it in `PersonalityExtensions::registry()` (`personality_extensions.cpp`), in the order its guidance should compile.
3. List the files in `frontend/CMakeLists.txt`.
4. Add tests beside the HEXACO ones in `tests/core_agent_behavior_test.cpp`: neutral says nothing, out-of-range is refused, guidance is deterministic, prose still wins.

The editor, the YAML view, `agents_draft`'s `tuning` schema and `agents_edit` pick it up from the catalog; no QML or tool changes are needed. Saved settings for an extension a build doesn't have stay inert and are listed as such in the editor.

## Memory and permissions

- Automatic retrieval from the chat's Library is a Library read: an Agent without `library.read` gets nothing from it, retrieved or through tools (`retrievalNeedsTheLibraryReadPermission`). Explicit attachments are separate from automatic retrieval and are what the person chose to share.
- Conversation recall beyond the current chat reaches only the messages of the Agent executing the request, passed in by the runtime, never the chat's current assignment; with no executing Agent it stays in the chat (`searchesChatMessagesAndAddsEvidence`). Each message records the Agent that answered it when it was written (`messages.agent_id`, migration 31). Older messages are owned only on evidence, the run that answered them; migration 32 leaves the rest without an owner (NULL), so they reach no one beyond their chat. So reassigning a chat to another Agent or deleting an Agent never hands its private history to another (`reassigningOrDeletingAnAgentKeepsItsHistoryPrivate`). This is the ownership contract the memory system builds on; there is no shared memory yet.
- Delegation and swarm assignments only narrow an Agent's permissions. Paid execution needs `models.paid` and a spending authorization. Prose in a personality or instructions grants nothing.

## Trying an Agent

**Try agent** in the editor talks to the draft as it is, saved or not. The run happens in the Studio lab (`StudioLabPlan::trialDocument`): a disposable profile with a snapshot of the draft under the Agent's id, no delegation, nothing of the person's chats, memories or Libraries, deleted when the reply arrives. A paid model needs a spending limit the person allows in the panel (`PAID_NOT_AUTHORIZED` otherwise); a saved Agent with no budget of its own runs within that limit. Each reply records the revision, whether it was unsaved, the model, permissions, tokens, cost, latency, tools and errors. Trying the built-in assistant runs its draft in place of the lab profile's own seeded copy; the real one is untouched. A spending limit belongs to the Agent it was given for: opening another Agent (or another Studio draft) stops a running trial and clears it. A few exchanges show a setup works; they can't prove how a character holds up over a long conversation.

## Migration from format 1

Migration 30 adds the format 2 columns and leaves the old ones (`description`, `identity_config`, `profession_config`, `output_contract`, `doctrine`, `system_instructions`) untouched. On start, `AgentRepository::upgradeLegacyDefinitions` consolidates each format 1 row once, in one transaction (`AgentLegacy::consolidate`):

- `jobTitle`, or else a short `description`, becomes the role (a description that isn't used as the role is kept under "About" in the instructions);
- `personality`, `temperament`, `voice` and `backstory` become the personality text;
- `mission`, `expertise`, `responsibilities`, `successCriteria`, `limitations`, `doctrine`, `responseStyle`, formatting, citations, follow-up and `systemInstructions` become the instructions, in that order, as markdown;
- a field equal to the old application default is left out and recorded as inherited in `legacy_review`; an untouched built-in gets its explicit definition.

A format 1 role longer than 200 characters or on several lines keeps its whole text under "Role" in the instructions and is shortened at a word. The editor shows a consolidated Agent's original fields under Advanced so a person can check the result. Running the upgrade again does nothing. Format 1 exports import through the same adapter, and versions pinned before migration 30 are read through it too (`AgentPortable::canonical`), so restoring, comparing, exporting or running an old version keeps its behaviour.

### Personality files

`PersonalityAssets::write` is the one writer of personality Markdown (`agents/personalities/*.md`, Studio exports). Only an unindented `# Personality` or `# Instructions` line splits sections; a line in the text that looks like one is written with a leading backslash and read back without it, so headings and code blocks round-trip exactly.

## Files

| File | Holds |
| --- | --- |
| `agent_repository` | the `agents` table: create, update (with `expectedUpdatedAt`), duplicate, snapshot, archive, restore, delete, legacy upgrade |
| `agent_schemas` | validation of a definition's parts |
| `agent_commands` | the command model above |
| `agent_behavior` | the compiler and its preview |
| `personality_extensions`, `hexaco_extension` | the extension registry and HEXACO |
| `agent_legacy` | format 1 consolidation and the built-in's definition |
| `agent_portable` | definition, canonical form, hash, export and import |
| `agent_versions` | immutable versions and the timeline |
| `agent_starters` | the starters |
| `agent_draft_gateway` | the hop from the AI thread to the open draft |
| `App/Domains/Agent/agent_draft_store` | the editor's draft, save, conflicts and trials |
| `App/Domains/Agent/agent_store` | saved Agents for QML, export and import, profile images |
| `qml/App/Agents/` | the editor shared by the Workbench sheet and the Studio inspector |
