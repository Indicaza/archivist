# Tutorials

Short lessons that point at real controls and wait for the person to use
them. Help (F1, or the button beside the gear) lists and searches them;
the welcome flow offers the quick tour.

| Piece | Where | Role |
| --- | --- | --- |
| Lessons and capabilities | `lessons.json` (this folder, compiled in as `:/archivist/tutorials/lessons.json`) | The data: what each lesson teaches and its steps |
| Catalog | `tutorial_catalog.h` | Parses and validates the data, searches it, lists the conditions a step can wait for |
| Runner | `frontend/src/App/Domains/Tutorials/tutorial_store.h` (QML `Tutorials`) | One lesson at a time; progress and a paused lesson per profile (`tutorials/` in QSettings); target and flag registry |
| Targets | `frontend/qml/App/Tutorials/TutorialTarget.qml` | Marks a control a lesson can point at |
| Overlay | `frontend/qml/App/Tutorials/TutorialOverlay.qml` | Dim, ring and instruction card; evaluates conditions |
| Help | `frontend/qml/App/Tutorials/HelpPopup.qml` | Search, quick tour, resume, set up again, reset progress |

## Rules

- **A lesson never acts for the person.** It points and waits. Moving on is
  the person's click, Next, or a condition becoming true because they did
  the step.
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
`help_lessons` tool (`frontend/src/Core/Domains/AI/ai_tools_help.cpp`). It
ranks lessons against the question (`Tutorials::rank`) and returns their
real steps, so the model explains from them (Explain) and never names a
control that isn't in a lesson. Each lesson carries a `guideLink`
(`archivist://lesson/<id>`); the model adds it as a link such as
**Show me**, and clicking it opens the overlay (Guide). The chat opens only
lesson ids that exist, so a made-up link does nothing. Nothing in this path
changes the app or reads the workspace; Demonstrate and Execute modes are
not built.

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
   `fallback`. A step that waits on a control needs a fallback.
3. A new condition goes in `conditionIds()` in `tutorial_catalog.cpp` and in
   `conditionMet()` in `TutorialOverlay.qml`. A surface without a store of
   its own reports state with `Tutorials.setFlag(name, value)` (Settings
   does this for `settings-open`).
4. Run `npm run check:tutorials` and `core-tutorials-test`. The check fails
   when a lesson names a target no QML declares or a condition the overlay
   doesn't evaluate, so renaming a control breaks the build, not a lesson.

## Conditions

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
