# Capabilities

What Archivist can do, described once so that everything that explains,
teaches or operates the app reads the same thing: lessons, the AI's
`help_*` tools, and later agents and plugins. A feature that registers its
capabilities here can be explained, taught and (where allowed) performed
without building tutorial infrastructure of its own.

| Piece | Where | Role |
| --- | --- | --- |
| Registry data | `capabilities.json` (compiled in as `:/archivist/capabilities/capabilities.json`) | States, capabilities and their actions |
| Registry | `capability_registry.h` | Parses and validates; `shared()` for readers on any thread; `registerCapability()` for components and plugins; `bind()` fills typed parameters |
| Live state | `capability_registry.h` (`LiveState`) | The app's states as last reported, readable from the AI thread |
| QML store | `frontend/src/App/Domains/Capabilities/capability_store.h` (QML `Capabilities`) | The registry for QML; `reportState()` |
| State evaluator | `frontend/qml/App/Capabilities/CapabilityState.qml` | Evaluates every state from the stores that own it and reports it |
| AI | `help_capabilities` in `frontend/src/Core/Domains/AI/ai_tools_help.cpp` | What the app can do, and whether it can right now |

## The model

```text
capability   a feature a person would name          "Terminal", "Panels"
action       something they can do with it           workspace.panels.split
state        a named fact about the live app         folder-open, panels-split
```

Each action has:

| Field | Meaning |
| --- | --- |
| `id` | Stable semantic identity. Never a selector, coordinate or label, so a redesign doesn't break it. |
| `title`, `summary`, `instruction` | Purpose for a person, and one short instruction ("Click Split right in the panel's header."). |
| `parameters` | Typed inputs (`enum` or `string`). An enum's values can name a source the registry resolves from the code that owns it (`shell.panels` is the rail's panel ids). `{name}` in `target` or `argument` is replaced by `bind()`. |
| `requires` | States that must hold first (preconditions). |
| `produces` | The state that holds once it's done: how success is verified, never assumed. |
| `target`, `fallback` | The `TutorialTarget` to highlight, and another way when it isn't on screen. |
| `operation`, `argument`, `narration` | How Archivist performs it (`operations()`: `home`, `workspace`, `panel`, `split`, `terminal`), performed by `TutorialPlayer.qml` through the same stores and workspace intents a click uses. Empty when only the person can do it. |
| `permission` | `arrange`: Archivist may do it once the person asks. `person`: only the person (credentials, choosing a folder, sending a message). |
| `reversibility` | `undoable` (Put back or Undo reverses it) or `persistent` (it stays, like a started terminal). |
| `sideEffects` | What changes, in plain words. Required. |

From these follow the four experiences, per action:

```text
Explain       always: title, instruction, otherWay
Guide         a target or a produces state to watch
Demonstrate   performable and undoable: shown on a practice arrangement, then put back
Execute       performable (permission arrange, has an operation), after the person confirms
```

## Rules

- **One source of truth.** Lessons wait on the registry's states
  (`Tutorials::conditionIds()`), use its operations
  (`Tutorials::demoActions()`) and teach its capabilities (`lessons.json`
  names them by id). `scripts/check-tutorials.mjs` fails when an action points
  at a control no QML declares, uses a state `CapabilityState.qml` doesn't
  evaluate, or names an operation the player can't perform.
- **No invented actions.** The AI may only name registered action ids;
  anything else is refused by validation, never quietly dropped.
- **Nothing a person must do is Archivist's.** Validation refuses an
  operation on a `person` action and anything but `person` on a credential
  control (`settings.ai.*`). States are booleans: no state, action or target
  can read a field's text.
- **Success is observed.** An action is done when its `produces` state holds
  in the live app, not when a step was clicked through.
- **Live state is reported, not guessed.** `CapabilityState.qml` reports
  every state twice a second and on navigation and layout changes. Code off
  the UI thread reads `LiveState::snapshot()`; when nothing was reported
  (tests, a headless run) tools say so instead of claiming availability.
- **Registration is validated.** `registerCapability()` applies the same
  checks as the built-in file and refuses a duplicate id.

## Adding a capability

1. Add it to `capabilities.json` (or call `registerCapability()` from the
   component that owns it). Give every action an instruction, side effects,
   a permission and reversibility.
2. A new state goes in `states` and in `holds()` in `CapabilityState.qml`.
3. A new operation goes in `operations()` and in `perform()` in
   `TutorialPlayer.qml`, implemented through the store or intent the UI
   already uses, never a second handler.
4. Mark the control with `TutorialTarget` (see the [Tutorials README](../Tutorials/README.md)).
5. Run `npm run check:tutorials`, `core-capabilities-test` and `core-ai-test`.

## Definition of done (the AI capability programme)

The programme is done when each line below is true and covered by a test or
a repeatable check:

1. **Honest search.** `help_lessons` returns only relevant lessons, can list
   and get them, and says `no_match` with a reason (PR 190).
2. **Shared registry.** Capabilities, actions, typed parameters, states,
   preconditions, success states, targets, permissions, side effects and
   reversibility live here; lessons and AI tools read them; plugins register
   through the same validation (this change).
3. **Composed lessons.** The AI builds a lesson only from registered action
   ids; Archivist validates it deterministically before anything runs and
   answers with errors and alternatives, never a partial lesson.
4. **Live-state aware.** A composed or built-in lesson skips steps whose
   success state already holds, adds missing prerequisites it can, and says
   why a step can't run now.
5. **Sessions.** The AI can read the running lesson's step, what it waits
   for and why it's blocked; the person can cancel, replay, and put back
   reversible changes.
6. **Four experiences.** Explain, Guide, Demonstrate and Execute, with
   Execute only after the person confirms.
7. **Temporary or saved.** Composed lessons are temporary until the person
   saves them.
8. **Proved end to end.** At least three composed lessons that differ by
   live state run through validation and the lesson runner in tests.
