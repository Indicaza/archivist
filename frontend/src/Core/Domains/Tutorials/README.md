# Tutorials

Short lessons that point at real controls and wait for the person to use
them. Help (F1, or the button beside the gear) lists and searches them;
the welcome flow offers the quick tour.

| Piece | Where | Role |
| --- | --- | --- |
| Lessons | `lessons.json` (this folder, compiled in as `:/archivist/tutorials/lessons.json`) | The data: each lesson's steps, and the capabilities it teaches by id |
| Capabilities and states | the [capability registry](../Capabilities/README.md) | What the app can do, the states a step can wait for, the operations a demo can use |
| Catalog | `tutorial_catalog.h` | Parses and validates the data, searches it, lists the conditions a step can wait for |
| Runner | `frontend/src/App/Domains/Tutorials/tutorial_store.h` (QML `Tutorials`) | One lesson at a time; progress and a paused lesson per profile (`tutorials/` in QSettings); target and flag registry |
| Targets | `frontend/qml/App/Tutorials/TutorialTarget.qml` | Marks a control a lesson can point at |
| Overlay | `frontend/qml/App/Tutorials/TutorialOverlay.qml` | Dim, ring and instruction card; evaluates conditions |
| Player | `frontend/qml/App/Tutorials/TutorialPlayer.qml` | Show me and Do it for me: performs step demos, puts a demonstration back |
| Help | `frontend/qml/App/Tutorials/HelpPopup.qml` | Search, quick tour, resume, set up again, reset progress |

## Rules

- **Guide never acts for the person.** It points and waits. Moving on is
  the person's click, Next, or a condition becoming true because they did
  the step. Guide is the default everywhere, including chat links.
- **Show me (Demonstrate) is practice.** Archivist does each step's `demo`
  and narrates it, on the real window but as a temporary arrangement:
  however the demonstration ends, the workspace, Home and the sidebar are
  put back, unless the person presses Keep this layout. It never touches
  files, never runs a command and never starts a terminal (terminals stay
  open, so it describes that step). When a change couldn't be put back (no
  project open, or an earlier arrangement still waiting for Keep or Put
  back) it describes the step instead. Pause, Back (undoes the previous
  step and waits for Play), Let me try (puts it back and starts the lesson
  in Guide) and Exit work at any point.
- **Do it for me (Execute) asks first.** The card lists what will change,
  and only Do it starts it. Workspace changes then get the usual "Arranged
  for this task · Keep · Put back" line; a terminal opens idle. Steps that
  are the person's (choosing a folder, anything on a key field) wait for
  them. Exit stops at once and says what already happened.
- **Nothing traps.** The dim and ring take no input, so every control stays
  usable. Exit and Pause are always on the card. A missing control shows
  the step's `fallback` and Continue.
- **Done steps are skipped** when reached with Next, never with Back.
- **Geometry only.** A target is an object pointer used for its rectangle.
  No lesson, step, flag or condition reads a field's text, so a key typed
  into a highlighted field stays out of tutorial state, logs and progress.
  Only the person types credentials.
- **Kinds.** One `tour` (the quick tour), `chapter` lessons grouped by
  `chapter` (the deep tour), and stand-alone `task` lessons.

## Tutorials from chat

When a message reads like a question about using the app ("how do I ...",
"where is ...", "walk me through ..."), the run also offers the
`help_lessons` tool (`frontend/src/Core/Domains/AI/ai_tools_help.cpp`). Its
`action` is `search` (rank lessons against the question with
`Tutorials::rankScored` and return their real steps), `list` (every lesson,
without steps) or `get` (one lesson by id). Every answer has a `status`:
`found`, `listed`, `not_found` or `no_match`. Search returns only relevant
lessons, never filler: whole-word matches, at least a third of the
question's words, and at least half the best lesson's score. When nothing
qualifies it says `no_match` with a reason, so the model says so instead of
presenting an unrelated lesson. `capabilities` tells the model what it can
honestly offer beyond the curated lessons. The model explains from the
returned steps (Explain) and never names a control that isn't in a lesson. Each lesson carries a `guideLink`
(`archivist://lesson/<id>`), and a lesson with demos a `watchLink`
(`.../watch`); the model adds them as links, and clicking one opens the
overlay in Guide or Show me. The chat opens only lesson ids that exist, so a
made-up link does nothing, and a link never starts Do it for me. Nothing in
this path changes the app until the person clicks. Asking the chat to do
something ("set it up for me") goes through the workspace tools and their
approvals instead.

## Lessons the AI composes

When no built-in lesson fits, the model can build one with `help_compose`
from the [capability registry](../Capabilities/README.md)'s action ids
(`help_capabilities` lists them). `Tutorials::Compose::compose()`
(`lesson_composer.h`) turns the request into an ordinary `Lesson`, or
refuses it with every problem and registered alternatives. Nothing is
half-built, and the result passes the same `validate()` as `lessons.json`.

- **Live state.** A precondition that doesn't hold, and that no earlier step
  makes true, gets the registered action that produces it inserted first
  (`addedSteps`: a folder before a terminal). A step whose success state
  already holds is reported in `alreadyDone`; the overlay skips it while it
  still holds.
- **The person's steps stay theirs.** An action with permission `person`
  becomes a step Archivist describes (`simulate`) and waits on.
- **Temporary until saved.** A composed lesson lives in memory
  (`Tutorials::Composed`) and works with the usual links. The card's Save
  lesson keeps it in the profile's settings (`tutorials/savedLessons`); Help
  lists saved lessons under Your lessons, with Remove.
- **Links.** `guideLink` and, when Archivist can show or do a step,
  `watchLink` and `doLink` (`archivist://lesson/<id>/do`). `/do` opens the
  lesson with "Do it for me" asking first (`Tutorials.startToExecute`);
  only the card's Do it acts.
- **Sessions.** `TutorialStore` reports the running lesson to
  `Tutorials::Session`: the step, what it waits for, and whether its control
  is missing or a demonstration failed, with why. `help_session` reads it so
  the model can help someone who is stuck. Moving, pausing and exiting stay
  the person's.
- **Levels.** `help_lessons` takes `level`: `experienced` gets step titles
  and the quick way, and `beginner` also gets what each capability is for.
  It is one lesson at three depths, not three lessons.

## Adding a lesson

1. Mark each control it points at:

   ```qml
   Button {
       TutorialTarget { targetId: "dock.split" }
   }
   ```

   Use a literal id. A repeated control can use a known family such as
   `"rail." + id`; a new family needs a resolver in
   `scripts/check-tutorials.mjs`.
2. Add the lesson to `lessons.json`. Each step has an `id`, a `title`, a
   `body`, and optionally a `target`, a `doneWhen` condition and a
   `fallback`. Keep each to one short line: a title is at most 40
   characters, and a body, fallback or narration at most 90 (the catalog
   refuses longer ones), so the card stays small. A step that waits on a
   control needs a fallback. A step may
   carry a `demo`, `{"action", "argument", "narration"}`, with an action
   from `demoActions()` (`home`, `workspace`, `panel <id>`, `split`,
   `terminal`, `simulate`); a lesson with any demo offers Show me and Do it
   for me. A step on a `settings.ai.*` target can't have one but `simulate`.
   The actions besides `simulate` are the capability registry's
   `operations()`; a new one goes there and in `perform()` in
   `TutorialPlayer.qml`.
3. A condition is a registry state (`always` aside). A new one goes in
   `states` in `capabilities.json` and in `holds()` in
   `qml/App/Capabilities/CapabilityState.qml`. A surface without a store of
   its own reports state with `Tutorials.setFlag(name, value)` (Settings
   does this for `settings-open`).
4. Run `npm run check:tutorials` and `core-tutorials-test`. The check fails
   when a lesson names a target no QML declares or a condition the overlay
   doesn't evaluate, so renaming a control breaks the build, not a lesson.

## Conditions

The registry's states (see `capabilities.json`), plus `always`.

| Id | True when |
| --- | --- |
| `always` | never; the step waits for Next |
| `home-active` / `workspace-active` | Home is showing / the workspace is |
| `folder-open` | the current project has a folder (a terminal needs one) |
| `sidebar-open` | the Workspace Navigator is open |
| `panels-split` | the main window has more than one panel |
| `terminal-open` | a terminal view exists |
| `settings-open` / `settings-ai-providers` | Settings is open / showing AI Providers |
| `ai-connected` | the active OpenAI connection passed its check or the local server answered |
