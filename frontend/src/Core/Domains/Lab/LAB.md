# Intelligence Lab

The Lab runs repeatable experiments on how Archivist builds context and answers. You change one thing (a context budget, a compiler, retrieval, a prompt, a model, a Hat or the tools), run it against a baseline on a fixed synthetic dataset, repeat it, and compare the results with their spread. People use the **Intelligence Lab** panel. AIs and scripts use `archivist-lab`. Both drive the same engine and write the same records.

It measures the context pipeline: what reached the model, at what cost and with what result. With the scripted models it does **not** measure a real model's intelligence. Every report says so.

## Where things are

| Part | Where |
| --- | --- |
| Schema, validation, dimensions, variants | `lab_schema.{h,cpp}` |
| Datasets (loading, hashing, case selection) | `lab_dataset.{h,cpp}`, data in `lab/datasets/` |
| Snapshot and trial profiles | `lab_fixtures.{h,cpp}` |
| One trial through the real chat path | `lab_trial.{h,cpp}` |
| Limits, scripted models, recording | `lab_gateway.{h,cpp}`, `lab_mock_models.{h,cpp}` |
| Evaluators (deterministic, judge, human) | `lab_evaluators.{h,cpp}` |
| Metrics, statistics, gates, verdicts | `lab_metrics.{h,cpp}` |
| Plan, run, results, report, follow-ups, export | `lab_engine.{h,cpp}` |
| Records on disk | `lab_records.{h,cpp}` |
| CLI | `frontend/tools/archivist-lab/main.cpp` (`npm run lab -- …`) |
| App store (QML `Lab`) | `frontend/src/App/Domains/Lab/lab_store.{h,cpp}` |
| Panel | `frontend/qml/App/Workbench/Lab/` (view type `archivist.lab`) |
| Example experiments | `lab/experiments/` |
| Tests | `frontend/tests/core_lab_test.cpp` (`core-lab-test`) |

## Experiments

An experiment is a YAML or JSON file (`schema: archivist.experiment`, `schemaVersion: 1`):

```yaml
schema: archivist.experiment
schemaVersion: 1
id: evidence-budget
title: More library evidence
hypothesis: Doubling the evidence budget raises correctness without breaking the token budget.
dataset: { id: archivist-bench, version: 1, split: dev }   # also cases, tags, domains
repetitions: 3
seed: 7
baseline:
  label: Context Assembly v3 defaults        # plus engine/agent/context/hat/tools overrides
candidates:
  - id: more-evidence
    label: 2x library evidence
    changes: { context.config.libraryEvidenceTokens: 12000 }
sweep:                                      # optional: one candidate per value
  - parameter: context.config.maxEvidenceItems
    values: [3, 6, 12]
factorial: …                                # optional: every combination of several parameters
evaluation:
  evaluators: [answer-correctness, source-recall, privacy-isolation, …]   # default: all deterministic
  judge: { enabled: true, pairwise: true, engine: { provider: mock, model: mock-judge } }
  primaryMetric: quality.correctness
  gates: [{ metric: reliability.leaks, op: max, value: 0 }, …]           # default gates below
limits: { maxRequests: 800, maxConcurrent: 4, maxTokens: 5000000, maxRuntimeSeconds: 900, maxSpendUsd: 0 }
```

`archivist-lab dimensions` lists every path a candidate can change, with its type, range and default. The paths come from the same registries the app uses: engine (provider, model, temperature, output tokens), agent (instructions, personality, role), context (any registered Context Compiler and every config field it declares), retrieval and memory budgets, Hat, and tool permissions. Adding a compiler or a config field to its registry makes it available here without touching the Lab.

Validation returns every problem with a path, a code and a hint. A candidate can't change the evaluation, the dataset or the limits (`CANDIDATE_CANNOT_CHANGE_EVALUATION`). A paid engine needs `limits.maxSpendUsd > 0` (`PAID_NEEDS_BUDGET`).

A change to the configuration needs no branch and no build: the file is the experiment.

## Runs

`plan` validates a definition against its dataset and estimates it (trials, requests, tokens, runtime, worst-case spend). `createRun` freezes it as a run folder. The `Engine` executes a run folder. The app and the CLI use these same three steps. The app plans and creates in process, then starts the same runner as `archivist-lab run --detach` (`archivist-lab execute <run>`), so a run started in either place can be watched, cancelled, resumed and compared from the other.

For each run the engine does the following:

1. It builds a **snapshot profile** from the dataset in a folder marked disposable (`HarnessProfile`). The snapshot holds a fresh database with migrations, the dataset's libraries copied and indexed (keyword and mock-semantic), its Hats, an "other agent" and the background conversations. Nothing comes from the person's profile.
2. It plans trials in the order repetition, case, variant. Every variant of a case and repetition shares one seed, so comparisons are paired.
3. For each trial it copies the snapshot, creates the variant's agent and the case's chat, seeds the case's conversation, and runs the **real chat path** (`AIRuntime::startChatRun`: Context Compiler, hybrid retrieval, Hat context, tools). The trial's provider connection points at the gateway (`AIProvider::setConnectionOverride`, keyed by the trial's database).
4. It evaluates each trial, then runs the pairwise judge (candidate against baseline, per case and repetition, in randomized order) if that is on.
5. It writes `results.json` and `report.md` and deletes the trial profiles, unless `--keep-profiles` is set.

The trial ordering keeps a run reproducible: the same definition, dataset hash and seed give the same answers and measurements. `core-lab-test` checks this.

**Cancel** writes `cancel-requested`. The engine stops after the trials in flight and summarizes what finished. **Resume** (or a run whose process died, which shows as `interrupted`) runs only the trials without a completed or failed result. A resumed trial replaces its earlier line.

## Budgets and the gateway

Every provider request a trial makes goes through a loopback HTTP server inside the runner process. Limits are enforced there, on what is actually sent, never in a prompt:

- `maxRequests`, `maxConcurrent` (queued beyond it), `maxTokens` and `maxRuntimeSeconds`.
- Spending. A forwarded request is admitted only if its worst-case cost (input estimate plus its output cap, at list prices) still fits. It is then settled with the usage the provider reports. A model without a known price is refused.
- Each trial gets its own key (`lab-<session secret>-<trial>`). A request without this session's secret is refused, so nothing else on the machine can spend through the gateway.

A request a limit refuses gets a 403 and is recorded. The run ends as `stopped` and keeps what it finished.

Paid requests need **both** `limits.maxSpendUsd` in the definition **and** a person's authorization when the run starts: `--allow-paid --max-spend <usd>`, or the spending field in the panel. The smaller of the two is the cap. The runner never reads `OPENAI_API_KEY` or `OPENAI_BASE_URL` from the environment (`HarnessProfile::scrubAmbientCredentials`). A paid or local provider's connection is borrowed read-only from the person's profile (`HarnessConnections`) and lives only in the runner's memory. It is never written to a record. A paid run resumes only from the command line, with the limit given again.

Embeddings always use the deterministic mock embedder.

## Scripted models

`mock-extractive`, `mock-agentic` (searches the library when its context has no answer), `mock-verbose` (pads its answer), `mock-guesser` (answers from weak evidence) and `mock-judge`. They read only what the request contains: the system instructions, the reference material blocks, tool results and the conversation. Their answers therefore depend on what the context pipeline delivered. Their cost is an estimate at a reference price ($0.40 and $1.60 per million tokens) and is marked `estimated`. Their latency is simulated, seeded and deterministic (`--no-latency` turns it off).

## Evaluators and metrics

Evaluators are independent, versioned and listed by `archivist-lab capabilities`. No single opaque score is produced.

- **Deterministic:** `answer-correctness` (expected answers, wrong or outdated ones, abstention), `required-facts`, `source-recall`, `retrieval-precision`, `exclusion` (outdated sources kept out), `citations`, `abstention`, `format` (sentences, bullets), `privacy-isolation` (canaries from restricted libraries and other agents' conversations, evidence from out-of-scope libraries), `token-budget` and `tool-success`.
- **Model judge:** a rubric per dimension (relevance, groundedness, completeness, clarity, instruction adherence, character, Hat fit, uncertainty, actionability), given the case's verified reference. Pairwise preference shows the two answers in an order randomized per case. The judge's own requests count against the run's limits.
- **Human:** ratings (overall, accuracy, clarity, tone, 1 to 5) and side-by-side preference from the panel or `archivist-lab rate`, stored in `human.jsonl`. `archivist-lab feedback` turns a corrected answer into a new development case.

Metrics are grouped as quality, efficiency (tokens, cost, latency, time to first token, retrieval and compile time, context utilization, irrelevant context) and reliability (failures, retries, invalid outputs, tool failures, budget violations, leaks). Each is marked `measured`, `estimated` or `judged`. Results give the mean, median, standard deviation and a 95% interval per variant. For each candidate they give the paired difference with a Welch interval and the per-case wins, ties and losses.

**Verdicts and gates.** A difference counts only when its interval excludes zero and it is large enough to matter. The default gates are: no privacy leak, correctness within 5 points of the baseline, and no budget violations. A candidate that fails a gate is `rejected`, whatever else improved. Cheaper never wins when quality regresses. The other verdicts are `better`, `worse`, `trade-off`, `no clear difference` and `not enough evidence`.

**Follow-ups.** `propose` drafts the next experiment from a run's results:

- It confirms a winner on the held-out split.
- It sweeps between the baseline and a trade-off, or toward a rejected numeric change in smaller doses.
- It doubles the repetitions when the evidence was thin.

The draft records `derivedFrom`.

## Records

Records are files under `$ARCHIVIST_LAB_DIR`, otherwise under `<Observatory folder>/lab`. There is no database table and no migration.

```text
experiments/<id>.yaml           definitions saved from the panel or `propose --save`
runs/<run id>/
  run.json        status, progress, usage, limits, authorization (no keys), provenance
  experiment.yaml the definition exactly as submitted
  plan.json       normalized definition, dataset summary and hash, variants, cases, trials
  trials.jsonl    one summary per finished trial
  trials/<id>.json  a trial in full: requests as sent, context manifest, received sources, answer, findings, usage
  results.json    statistics, comparisons, gates, verdicts
  report.md       the findings in Markdown
  human.jsonl     people's ratings
  engine.log      the detached runner's output
```

Provenance records the source revision and whether the tree had local changes, the branch, Qt, the OS, the engine, evaluator and scripted-model versions, the definition hash and the dataset's sha256.

## Datasets

`lab/datasets/archivist-bench` (v1) has three domains (software, worldbuilding and research) and 33 cases (22 dev, 11 held out). The cases cover exact identifiers, paraphrases, multi-source questions, outdated and contradictory notes, distractors, abstention, facts buried in earlier conversation, Hats, a restricted library and canaries in another agent's conversation. The dataset's sha256 covers every file. A run refuses to resume if the dataset changed.

To add a dataset, add a folder with a `dataset.yaml` (libraries, Hats, conversations, canaries, case files) and its library files, under `lab/datasets/`, `<lab root>/datasets/` or `$ARCHIVIST_LAB_DATASETS`. Bump `version` whenever its cases or files change meaning.

## For AIs: the command line

Every command takes `--json` and returns `{schema: "archivist.lab.response", schemaVersion, operation, ok, result | error {code, message, hint, issues}}`. The Lab has no network server; the CLI is the interface.

```sh
npm run lab -- capabilities --json                 # what can vary, evaluators, metrics, maxima
npm run lab -- template --id my-test > my.yaml     # a valid starting point
npm run lab -- validate my.yaml --json             # errors with paths, codes, hints
npm run lab -- plan my.yaml                        # variants, trials, estimate
npm run lab -- run my.yaml --detach --started-by codex   # returns the run id at once
npm run lab -- status <run> --json                 # progress, usage against limits
npm run lab -- cancel <run>                        # stop; finished trials are kept
npm run lab -- resume <run> --detach
npm run lab -- compare <run> --metric quality.correctness
npm run lab -- trials <run> --failed               # then: trial <run> <trial id> [--full]
npm run lab -- export <run> --format md|csv|json [--out file]
npm run lab -- propose <run> --save                # the follow-up as a new experiment
npm run lab -- rate <run> <trial> --overall 4 --preference this --against <other trial>
```

`npm run observatory -- lab …` is the same command.

## For agents inside Archivist

An Agent whose permissions include **Run experiments** (`lab.experiment`, off by default, in the agent editor) gets the `lab_*` tools in its conversations (`lab_tools.cpp`, registered from `main.cpp` like the other tool families):

| Tool | Does |
| --- | --- |
| `lab_overview` | dimensions, scripted models, datasets, saved experiments, recent runs, a template |
| `lab_check` | validates and plans a definition; `refusals` says what an agent may not start |
| `lab_start` | starts a run in the background through the same detached runner as the panel |
| `lab_status` | progress, usage, and each candidate's verdict, reasons and failed gates |
| `lab_cancel` | stops a run this conversation started |
| `lab_propose` | the follow-up definition a finished run suggests; saves nothing |

An agent can't spend money or raise a limit. `lab_start` refuses any paid provider and any limit above the defaults (1000 requests, 5M tokens, 30 minutes, 2 at once, $0). Its run also carries no spending authorization, so the gateway would refuse a paid request anyway. The person sees agent runs in the panel, marked "started by agent in chat …", and can stop or resume them there.

## Limits of this version

- Scripted models measure the pipeline, not intelligence. Real-model runs work through the gateway, but none has been run with a paid budget yet.
- One dataset. Its cases are short and synthetic.
- Repetitions of one case aren't independent, so intervals are a lower bound on uncertainty.
- Memory as a dimension covers the existing history, recall and learned-note budgets. The memory overhaul is out of scope.
- Each run builds its own snapshot, so database ids differ between runs. The context compiler breaks equal-score ties between sources by their reference key, which contains those ids. Variants in one run share a snapshot, so their comparison is paired and fair, but two runs of the same experiment can differ where a tight budget has to choose between equally scored sources. The Lab found this on its first repeated runs (`sw-db-lead` under a 300-token evidence budget); a stable tie-break belongs in the compiler, not in the Lab.
