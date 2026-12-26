# archivist-tools

The tools benchmark (LAB.md, "Tools benchmark"): does an Agent pick the
right tool, call it with valid arguments, avoid the ones it doesn't need and
stop in a few calls?

- `calc` is a Git repository built by the snapshot (`git: true`): the
  committed `calc.py` comes from `committed/calc` (subtract returns `a - b`),
  the working copy returns `b - a`, so `git diff` shows the change and
  `make test` fails `test_subtract`. `notes/todo.md` is left untracked.
  Running the tests needs `python3` and `make` and the Agent's
  `code.execute` permission; they run in the command sandbox.
- `rivers` is a non-coding Library (campaign notes) for the
  `organize-research-notes` skill and for checking that coding tools stay
  unused there.

Each case's `expected` adds `tools` (each must succeed), `anyTools` (one
is enough), `forbiddenTools` and `maxToolCalls`, read by the
`tool-selection` evaluator. 7 development cases, 5 held out.
