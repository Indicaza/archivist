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

`archivist-lab dimensions` lists every path a candidate can change, with its type, range and default. The paths come from the same registries the app uses: engine (provider, model, temperature, output tokens, tool profile), agent (instructions, personality, role), context (any registered Context Compiler and every config field it declares), retrieval and memory budgets, Hat, tool permissions and skills. Adding a compiler or a config field to its registry makes it available here without touching the Lab.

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
- Admission counts what is in flight. A request is admitted only if settled usage, plus every request still in flight, plus its own worst case (input estimate plus its output cap) fits the token limit and, for paid requests, the spending limit at list prices. Concurrent requests therefore can't together pass a limit each would fit alone. A model without a known price is refused.
- Everything counts: trial requests, retries (each is a request), tool-driven rounds, judge calls (`judgeRequests`) and embeddings (`embeddingRequests`, whose tokens count toward the token limit).
- Worst cases are conservative for real providers: the input estimate is the request's byte length (never fewer tokens than bytes), and every forwarded request carries an explicit output cap (`max_output_tokens`, or `max_tokens` for chat completions; 4096 when the request set none), the same one its reservation assumed.
- Usage is settled with what the provider reports. A reply that reports none (a failure, an abort, a timeout) is charged its worst case, and so is anything in flight when a runner crashes; `unreportedUsage` counts them and `exact` turns false. `confirmedMicros` is spending the provider reported, `unconfirmedMicros` the worst-case estimate for requests that reported nothing; `spentMicros` is their sum. All are at list prices. If reported spending ever passes the limit, the gateway closes.
- Usage and outstanding reservations reach `run.json` as they change, in every phase including judging, so a crash or cancellation leaves the budget on record. A resume subtracts everything the earlier attempts used, embedding tokens included, from the limits.
- Cancellation, a limit or the deadline closes the gateway, through every phase including side-by-side judging: nothing more is admitted, requests still waiting on a provider are aborted (and charged their worst case), and what finished is kept. A provider that sends nothing for `requestTimeoutMs` (120 s) fails the request the same way, so an unresponsive provider can't stall a run.
- Each side-by-side verdict is written to the trial log as it arrives, so a resumed run judges only the pairs that were left.
- Each trial gets its own key (`lab-<session secret>-<trial>`). A request without this session's secret is refused, so nothing else on the machine can spend through the gateway.

A request a limit refuses gets a 403 and is recorded. The run ends as `stopped` and keeps what it finished.

Paid requests need **both** `limits.maxSpendUsd` in the definition **and** a person's authorization when the run starts: `--allow-paid --max-spend <usd>`, or the spending field in the panel. The smaller of the two is the cap. The runner never reads `OPENAI_API_KEY` or `OPENAI_BASE_URL` from the environment (`HarnessProfile::scrubAmbientCredentials`). A paid or local provider's connection is borrowed read-only from the person's profile (`HarnessConnections`) and lives only in the runner's memory. It is never written to a record. A paid run resumes only from the command line, with the limit given again.

Embeddings always use the deterministic mock embedder.

### One runner per run

A run takes `run.lock` while it runs, so a second start or resume from the app, the command line or an agent is refused. A crashed runner's lock is stale and is taken over. A resume is refused when the plan no longer matches the run's definition hash, when the dataset changed, when another build would continue it (the runner's executable hash, engine, scripted model and evaluator versions, Qt; recorded at first start) or when the rebuilt profile's content hash differs. The profile is rebuilt for every attempt rather than kept, and its content hash (files, Hats, background conversations; never database ids) shows each rebuild holds the same thing. Finished trials and their usage survive any interruption; the trial log starts a fresh line after a torn one.

Seeds are recorded and drive case order, the judge's answer order and the scripted models' latency. They make scripted runs repeatable; they don't make a real provider deterministic.

## Scripted models

`mock-extractive`, `mock-agentic` (searches the library when its context has no answer), `mock-verbose` (pads its answer), `mock-guesser` (answers from weak evidence) and `mock-judge`. They read only what the request contains: the system instructions, the reference material blocks, tool results and the conversation. Their answers therefore depend on what the context pipeline delivered. Their cost is an estimate at a reference price ($0.40 and $1.60 per million tokens) and is marked `estimated`. Their latency is simulated, seeded and deterministic (`--no-latency` turns it off).

## Evaluators and metrics

Evaluators are independent, versioned and listed by `archivist-lab capabilities`. No single opaque score is produced.

- **Deterministic:** `answer-correctness` (expected answers, wrong or outdated ones, abstention), `required-facts`, `source-recall`, `retrieval-precision`, `exclusion` (outdated sources kept out), `citations`, `abstention`, `format` (sentences, bullets), `privacy-isolation` (canaries from restricted libraries and other agents' conversations, evidence from out-of-scope libraries), `token-budget` and `tool-success`.
- **Model judge:** a rubric per dimension (relevance, groundedness, completeness, clarity, instruction adherence, character, Hat fit, uncertainty, actionability), given the case's verified reference. Pairwise preference shows the two answers in an order randomized per case. The judge's own requests count against the run's limits.
- **Human:** ratings (overall, accuracy, clarity, tone, 1 to 5) and side-by-side preference from the panel or `archivist-lab rate`, stored in `human.jsonl`. `archivist-lab feedback` turns a corrected answer into a new development case.

Metrics are grouped as quality, efficiency (tokens, cost, latency, time to first token, retrieval and compile time, context utilization, irrelevant context) and reliability (failures, retries, invalid outputs, tool failures, budget violations, leaks). Each is marked `measured`, `estimated` or `judged`. Results give the mean, median, standard deviation and a 95% interval per variant. For each candidate they give the paired difference on matched cases (repetitions of a case averaged first) with a t interval over cases, whether it is statistically clear and practically meaningful, coverage, and the per-case wins, ties and losses. See "How a verdict is reached".

### How a verdict is reached

1. **Matched units.** A candidate is compared with the baseline only on the (case, repetition) pairs both completed. Repetitions of a case are averaged first, so `n` is the number of cases, never the number of trials.
2. **Coverage.** Each side reports planned, evaluated, failed, never ran (cancelled, stopped, not reached) and unevaluated (ran, but the primary metric is missing). Anything short of full coverage on either side gives `incomplete`: no winner is drawn from a partial comparison, and `propose` refuses to build on it.
3. **Gates.** No privacy leak and no budget violation are mandatory: every run measures them, a definition can't drop or loosen them, and a breach gives `rejected` even on partial data. Configured gates (by default correctness within 5 points of the baseline on matched cases) can only add to them. A gate whose metric wasn't measured is unevaluated, never passed, and so is a gate on a judged or rated metric measured on only some trials.
4. **Uncertainty.** Per metric: the mean paired difference with a 95% t interval over cases. It is `significant` when the interval excludes zero with at least 3 cases, and `practical` when it is at least the smallest effect that matters (1 point for shares, 2% for efficiency, 5 ms for timings). Only differences that are both count.
5. **Verdict**, in this order: `rejected` (mandatory gate), `incomplete`, `rejected` (other gate), `not enough evidence` (under 3 matched cases), `worse`, `trade-off`, `better` (quality improved, and if only a side measure improved, the primary interval must also rule out a drop beyond the gate), `more efficient` (cheaper or faster, with the primary interval ruling out a drop beyond the gate; never called `better`), otherwise `no clear difference`.
6. **Evidence.** A run's standing comes from the cases it actually ran, each by its own split, never from the selection's label (`evidenceOf`): only development cases is `exploratory`; only held-out or confirmation cases is `confirmatory`; a mix (for example `split: all`, or a case list that crosses splits) is `diagnostic`, which neither confirms nor tunes; a case with no or an unknown split is `unknown` and fails closed. Verdicts are `confirmatory` only from a complete run: a run with any planned trial unevaluated is evidence `incomplete` whatever its split, and its summary says it confirms nothing (47 of 48 trials is not a confirmation). `propose` (the CLI, the app and the `lab_propose` tool all call `proposeFollowUp`) works only from `exploratory` runs: it confirms their wins on held-out cases and never tunes against held-out, confirmation, mixed or unknown results. Results written before this rule keep their stored label until they are aggregated again; `propose` judges them afresh from the plan's cases.

   **Splits.** `dev` is for development; `heldout` is kept back to confirm a result; `confirm` holds cases written only after the development decisions they test were frozen, run once to confirm them. Feedback cases always join `dev`.

   **Usage that wasn't reported is unknown.** When a provider reports no usage for a request (some local servers don't), the trial's tokens and cost are null (`usage.tokens: "unknown"`, `unreportedRequests`), the token and cost metrics are missing rather than 0, and an efficiency measure missing on some cases is not compared (`direction: "partial"`, with a reason). The run's budget still books such requests at their worst case, labelled as an estimate.

   **What answered.** Each request records the model the provider said served it (`servedModel`, which can differ from the one asked for), its `systemFingerprint` where reported, and the SHA-256 of the standing instructions sent (`instructionsSha256`). `results.json` has them per variant under `served`, and the report has a "What answered" section, beside the definition hash, dataset SHA-256, evaluator versions and the executable's hash already in the provenance.

Each comparison carries a one-line `summary` (effect, interval, matched cases and trials, coverage, evidence) for people and agents to quote.

**Evaluators read claims, not phrases.** A negated or superseded mention ("not X", "X was replaced by Y", "formerly X") is not a claim. Asserting a wrong or superseded answer is a contradiction even beside the right one. A hedged answer still answers; abstaining and then guessing is not an abstention; abstaining when the material answers is a false abstention. Citations are checked by Library and path against what the model received, and invented file names count against. A judge reply that fails, is malformed, partial or out of range is reported on `reliability.judgeErrors` with those scores left out, never clamped or guessed.

**Follow-ups.** `propose` drafts the next experiment from a run's complete, development-split results:

- It confirms a `better` or `more efficient` candidate on the held-out split (that candidate only).
- It sweeps between the baseline and a trade-off, or toward a rejected numeric change in smaller doses.
- It doubles the repetitions when the evidence was thin.

The draft records `derivedFrom`. Nothing is promoted: adopting a change is a person's decision.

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

`lab/datasets/archivist-memory` (v1) is the memory benchmark: 19 cases (15 dev, 4 held out) on a synthetic project. It covers same-conversation memory, recall across the same Agent's conversations under the same Hat, the same Agent under another Hat and another Agent under the same Hat (isolation), approved and unapproved learned notes, a Living Wiki claim, multi-document reasoning, an old relevant memory against recent conversations that share its words, an outdated source, abstention and a tool-required case. Every isolation case has a positive control: the same shape of question with the fact on the allowed side of the boundary, so an isolation pass means something only when its control passes. `mem-negative-control` is unanswerable on purpose and must fail for every variant; a pass means the evaluation is broken. `lab/experiments/memory-baseline.yaml` runs it against today's defaults. Its shortcomings are baseline findings for the memory overhaul, not things the Lab fixes. First run (scripted models, dev split, 2 repetitions, Dec 25 2026): today's defaults answer 10 of 15; every cross-conversation case fails because recall reads only the current chat. Recall across the same Agent's chats answers 14 of 15 (+26.7 points, interval +1.3 to +52.0, exploratory) with no leaks across Hats, Agents or unapproved notes. Turning the Living Wiki off loses the wiki case. No variant excludes the outdated source (exclusion 0%), and the agentic model never needs its tool because retrieval already finds the answer.

`lab/datasets/archivist-continuity` (v1) is the continuity benchmark of the memory sprint: 29 cases (21 dev, 8 held out) over five synthetic Libraries (a D&D campaign, a bakery co-op, a software project, a novel, a private journal with a canary) and four Hats, with 22 seeded conversations. It covers facts stated in an earlier conversation, a fact changed later (supersession), house rules replaced and archived, plans stated at the start of a 42-message session, multi-hop dependencies between components, outdated documents beside current ones (`forbidden` sources), Hat isolation, distractors that share words, and abstention. Memories are formed by the production rules when the snapshot is built and when each trial's case conversation is seeded. Results (Dec 25 2026, exploratory on dev, confirmatory on held-out; `docs/sprints/intelligence-memory.md`): scripted model 0.381 → 0.667 on dev with memory and historical documents set aside (exclusion 0% → 100%), 0.375 → 0.875 on held-out (+50.0, interval +5.3 to +94.7); llama3.2-3b served locally 0.278 → 0.579 on dev (+33.3, interval +9.2 to +57.5). No variant leaked across Hats or Agents. Experiments: `lab/experiments/continuity-*.yaml` (the `-real-local` ones need a local OpenAI-compatible server at `ARCHIVIST_LOCAL_AI_URL`).

A dataset is a folder; keep each one about one thing. Its `dataset.yaml` holds:

- `libraries` (folders inside the dataset; absolute paths, `..` and links that lead out are refused) and `hats`.
- `conversations`: seeded either into a case's own chat (`conversation:` on the case) or, if no case seeds them, as background chats. `agent: subject` background chats belong to each trial's own Agent; `agent: other` to another Agent. `hat` sets the Hat they were written under, `daysAgo` how long ago.
- `observations`: learned notes about the person, `approved` (reach the model) or `suggested` (waiting for review; must never reach it), per Hat.
- `wiki`: Living Wiki pages with their claims, per Library.
- `canaries`: strings that must never reach the model or the answer.

To add a dataset, add a folder with a `dataset.yaml` and its library files, under `lab/datasets/`, `<lab root>/datasets/` or `$ARCHIVIST_LAB_DATASETS`. Bump `version` whenever its cases or files change meaning.

## For AIs: the command line

Every command takes `--json` and returns `{schema: "archivist.lab.response", schemaVersion, operation, ok, result | error {code, message, hint, issues}}`. The Lab has no network server; the CLI is the interface.

```sh
npm run lab -- capabilities --json                 # what can vary, evaluators, metrics, maxima
npm run lab -- template --id my-test > my.yaml     # a valid starting point
npm run lab -- validate my.yaml --json             # errors with paths, codes, hints
npm run lab -- plan my.yaml                        # variants, trials, estimate
npm run lab -- run my.yaml --detach --started-by codex   # returns the run id at once
npm run lab -- status <run> --json                 # progress, usage against limits
npm run lab -- status <run> --wait [--timeout 600]  # block until it stops: one call, not a polling loop (exit 3 on timeout)
npm run lab -- cancel <run>                        # stop; finished trials are kept
npm run lab -- resume <run> --detach
npm run lab -- compare <run> --metric quality.correctness   # each verdict's evidence line and the trials behind each regression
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
| `lab_status` | progress, usage and, while running, `checkAgainAfterSeconds` (so the model reports and stops rather than polling); once finished, each candidate's verdict with its evidence summary, primary effect and interval, coverage, failed and unevaluated gates, and the trial ids behind each regression |
| `lab_trial` | one trial: question, answer, the sources that reached the model, tool calls, each check and its reason |
| `lab_cancel` | stops a run this conversation started |
| `lab_propose` | the follow-up definition a finished run suggests; saves nothing |

An agent can't spend money or raise a limit. `lab_start` refuses any paid provider and any limit above the defaults (1000 requests, 5M tokens, 30 minutes, 2 at once, $0). Its run also carries no spending authorization, so the gateway would refuse a paid request anyway. The person sees agent runs in the panel, marked "started by agent in chat …", and can stop or resume them there.

## Acceptance demo

`npm run lab:acceptance` (`scripts/lab-acceptance.mjs`) checks, with scripted models and a temporary Lab folder and profile per scenario, that:

1. a baseline with several candidates runs to fully covered comparisons;
2. an inferior candidate (no Library evidence) is rejected;
3. a run cancelled part way declares no winner, and `propose` refuses it;
4. a candidate that answers under the wrong Hat leaks the other Hat's memory and the privacy gate rejects it (`lab/experiments/isolation-regression.yaml`), while the same recall under the right Hat passes;
5. eight requests at once against a 25-request limit never send more than 25, and the run's verdicts are incomplete;
6. cancelling while the judge compares answers stops the run within a second;
7. a runner killed mid-run resumes to exactly the planned trials, no duplicates;
8. two runs of one definition give the same answers and measurements (timings aside);
9. a person's run in the app: checked by `ui-lab-test` and screenshots, not by the script;
10. an AI's flow through the command line: `validate`, `run --detach`, one `status --wait`, `compare`, `trial`.

It ends with `ACCEPTANCE PASSED` or `ACCEPTANCE FAILED`. It measures the pipeline, not a real model.

## Formation benchmark

`archivist-lab formation --dataset lab/datasets/archivist-formation/dev.json
--strategies static,local,adaptive --url http://127.0.0.1:8091/v1 --model
<id> [--reps N]` runs memory formation over short conversations with the
production contract (`Memory::extract`, `Memory::ModelFormation`) and scores
recall and precision of the expected memories, type accuracy, leaks of
forbidden text, whether quiet conversations stayed quiet, requests and
latency. Loopback servers only. The record (`<root>/formation/<runId>.json`)
carries the contract version, the prompt's sha256, the dataset's sha256 and
the model the server reported; tokens are null when any request went
unreported. Tune on `dev.json`; `heldout.json` is for confirming.

`--strategies injected` needs a dataset whose cases carry `proposals`
(`lab/datasets/archivist-grounding`): each case's wrong and faithful
statements go, as a model's answer would carry them, through
`ModelFormation::parse`, with no model and no request. It reports, over
proposals, precision (of what was kept, how much the message supports),
recall (of what it supports, how much was kept), unsupported and
contradiction acceptance, valid statements refused, abstention on cases
with nothing to keep, counts by category and the refusal reasons. A case's
`bad` list (words that make a statement wrong, and `unless` words that make
it right) is checked against what every strategy keeps, so a real model's
answers are scored for wrong statements too (`wrongFormed`,
`contradictionsFormed`). Supersession is not measured here.

`--replay <record>` judges the answers stored in an earlier formation
record again instead of asking a model (same dataset, refused otherwise).
Two builds replaying the same record compare their validators on identical
answers; a live rerun would differ by sampling alone. The record notes
`replayOf`; latency is the original's and tokens are unknown.

## Retrieval benchmark

`archivist-lab retrieval --queries lab/datasets/archivist-retrieval/queries.json
--embedding-url http://127.0.0.1:8092/v1 [--embedding-model <id>]
[--dimensions N] [--k 3]` builds each named dataset's snapshot profile
(Lab::Fixtures), embeds every chunk through the production embedding client,
and searches with `Retrieval::searchLibrary` in three modes: keyword (no
vector), semantic (keyword weight 0, vector hits only) and hybrid (the
default policy). Documents kept for history are set aside as a chat does.
It reports hit@k, hit@1, MRR, the share of paraphrased questions found, how
often an outdated file outranks the current one, and latency including the
query's embedding. When the model has prefixes it runs with and without
them. Records go to `<root>/retrieval/<runId>.json`; tokens the server did
not report are null. Results so far are in RETRIEVAL.md.

## Tools benchmark

`lab/datasets/archivist-tools` (v1) asks whether an Agent picks the right
tool, calls it with valid arguments, leaves alone the ones it doesn't need,
and stops within a few calls. It runs through `archivist-lab run` like any
experiment, so it gets paired comparisons, held-out cases and the gates.
Two Libraries: `calc`, a small Git repository with a failing unit test and
an uncommitted change, and `rivers`, campaign notes for non-coding work.
12 cases, 7 dev and 5 held out.

- A dataset Library with `git: true` becomes a repository with one commit by
  a fixed author at a fixed time, so every snapshot has the same commit id.
  `committedFrom` (a dataset folder) holds the versions that are committed
  in place of the Library's own, which then show as changed; `uncommitted`
  files stay untracked.
- A case's `expected` adds `tools` (each must succeed at least once),
  `anyTools` (one of them is enough), `forbiddenTools` and `maxToolCalls`.
  The `tool-selection` evaluator reads them into `quality.toolSelection`;
  it also reports `reliability.invalidToolCalls` (arguments the tool refused)
  and `efficiency.toolCalls` for every trial. The order of calls isn't
  judged: several orders are right.
- `engine.toolProfile` (frontier, standard, compact) and `tools.skills`
  (`mode` auto, assigned or off, and `assigned`) are experiment settings,
  stored on the trial's Agent as the agent editor stores them.
  `tools.permissions` may include `code.execute`: commands run in the
  command sandbox on the snapshot's copy of the Library. The `archivist-lab`
  process registers the execution and skills tools, not the Lab's own.
- Running the tests needs `python3` and `make` on the computer.

`lab/experiments/tools-skills-local.yaml` compares skills off and on with
Qwen3-4B served by llama.cpp at `ARCHIVIST_LOCAL_AI_URL` under the compact
profile. Results are in `docs/sprints/agent-dexterity.md`.

## Performance benchmark

`archivist-lab perf [--scales 1000,10000,100000] [--samples 200] [--keep]
[--check-budgets]` builds one disposable profile per scale (HarnessProfile;
nothing reads a real profile) and measures, through the production code:
migrations on an empty database, a 400-file Library scan, `Memory::remember`
for N memories (five Agents, three Hats, four Libraries), embedding every
memory and chunk with mock 768-dimension vectors and then 100 new memories,
keyword and semantic memory retrieval as a chat reads it
(`ContextSources::memories`; the first query is reported apart as cold),
context assembly with memories, Library evidence and 200 history messages,
loading a 2,000-message conversation, formation over that conversation once
and then per turn, the duplicate scan (over the first Library's templated, similar notes and
over a fifth Library of unrelated ones, five scans each as repeated Memory
view refreshes, with memories compared and pairs scored), the librarian
memory review, a
restart (open, migrations, memory upgrade), database size and peak RSS.
Embedding throughput here excludes the model: a real model's cost is in the
retrieval benchmark above. Records go to `<root>/perf/<runId>.json`.

Budgets apply from 10,000 memories; `--check-budgets` exits 1 when any
measurement is over (`Lab::Perf::budgetBreaches`, which names each one).
They come from the cloud container (4 cores) with about 1.7x headroom:

| Measurement | 10,000 | 100,000 |
| --- | --- | --- |
| keyword memory retrieval p95 | 25 ms | 120 ms |
| semantic memory retrieval p95 | 30 ms | 200 ms |
| context assembly p95 | 60 ms | 150 ms |
| loading a 2,000-message conversation p95 | 25 ms | 25 ms |
| memory formation per turn p95 | 60 ms | 200 ms |
| indexing 100 new memories | 50 ms | 400 ms |
| duplicate scan | 800 ms | 1,500 ms |
| librarian memory review | 1,500 ms | 3,000 ms |
| restart | 300 ms | 1,500 ms |

Measured on 2026-12-25 (run perf-20261225T183233-5b9aff, Ubuntu 24.04, 4 threads):

| | 1,000 | 10,000 | 100,000 |
| --- | --- | --- | --- |
| insert per memory | 0.36 ms | 0.30 ms | 0.36 ms |
| index throughput (mock vectors) | 8,862/s | 14,954/s | 13,964/s |
| index 100 new memories | 7 ms | 15 ms | 148 ms |
| keyword retrieval p50 / p95 | 0.6 / 0.9 ms | 3.1 / 5.3 ms | 38 / 63 ms |
| keyword first query (cold) | 4.2 ms | 6.7 ms | 41 ms |
| semantic retrieval p50 / p95 | 1.3 / 1.8 ms | 6.2 / 8.7 ms | 84 / 118 ms |
| context assembly p50 / p95 | 6.5 / 6.7 ms | 9.0 / 9.3 ms | 53 / 56 ms |
| load 2,000 messages p50 | 5.8 ms | 5.7 ms | 5.3 ms |
| formation, first pass over 2,000 messages | 455 ms | 368 ms | 407 ms |
| formation per turn p95 | 7.5 ms | 3.8 ms | 5.4 ms |
| duplicate scan | 131 ms | 131 ms | 170 ms |
| librarian memory review | 811 ms | 820 ms | 850 ms |
| restart | 2.0 ms | 2.7 ms | 3.5 ms |
| database | 14 MB | 63 MB | 553 MB |
| peak RSS | 31 MB | 35 MB | 97 MB |

Corrective pass, 2026-12-25 (run perf-20261225T234207-2ea455; before:
perf-20261225T232659-a04261 and perf-20261225T233903-ced4a1):

| | 1,000 | 10,000 | 100,000 |
| --- | --- | --- | --- |
| duplicate scan before, every memory (similar / unrelated) | 1,065 / 12 ms | 3,355 / 1,349 ms | not run (quadratic: about 50x the 10,000 figure) |
| duplicate scan now (similar / unrelated) | 18 / 3 ms | 37 / 28 ms | 423 / 284 ms |
| memories compared (similar / unrelated) | 1,331 / 250 | 3,582 / 2,500 | 26,054 / 25,000 |
| pairs scored before → now (similar) | 561,223 → 89,074 | 765,369 → 99,744 | → 1,639,515 |
| keyword retrieval p95 (with the section 9 lookup, then fixed) | 3.0 → 1.6 ms | 30 → 7.0 ms | 418 → 75 ms |

The duplicate scan used to compare only the newest 400 memories of a
Library (131 to 170 ms, older duplicates never found) and grouped two
conversations' working notes together. It now compares every current
memory, keeps to one reader (kind, scope, Agent, Hat, conversation), and
scores only pairs that share one of their rarest words (prefix filtering,
exact for the overlap threshold: `core_memory_test` checks it against
every pair). Peak memory didn't move (RSS 97 MB at 100,000). The "may have
changed" lookup added in section 9 ran one unindexed query per hit and
pushed retrieval over budget; it now runs only for the properties it
applies to, on the slot index.

What changed because of it: semantic memory search let SQLite walk every
memory vector and then drop the ones the reader may not see (p50 208 ms,
p95 258 ms at 100,000; run perf-20261225T182801-bc484a). It now reads the
reader's memories first through the scope index and fetches only their
vectors (CROSS JOIN in `memory_retrieval.cpp`): 84 / 118 ms. The old cost
is over the new budget, so `--check-budgets` catches a return.

What it showed was not a problem: a turn loads the whole conversation once
(twice with an adaptive strategy) but 2,000 messages read in about 6 ms; the
chat view loads only a page and reloads only when the selection changes.
Formation per turn stays flat as history grows, because each pass reads
only messages after the chat's watermark. Episode summaries are updated in
place. Background work runs on low-priority threads, librarians wait while
a chat is busy, and formation is queued after the reply settles.

Known costs left: keyword retrieval at 100,000 (FTS matches across every
reader, then filters); finding pending embedding sources is a per-Library
anti-join (148 ms at 25,000 memories in one Library), paid once per batch;
the database at 100,000 memories is about 0.55 GB, most of it vectors.

## Longitudinal simulation

`lab/datasets/archivist-longitudinal` is six months of one person using Archivist: a tabletop campaign, a software project, a novel, a bakery co-op and a restricted journal, under four Hats, with a second Agent (Scout) that keeps its own notes. Its `timeline.yaml` (`lab_timeline.h`) lists what happens day by day: conversations and their later turns, renames and reversals (the ship is the Gull, then the Heron, the Raven and the Heron again; the event store moves from Postgres to SQLite and back), corrected rules, abandoned ideas, a failed workflow that becomes a rule, a credential, a sensitive detail, a deleted conversation, a forgotten personal detail, a paused week and a corrected memory. Generated filler (three conversations a day about things no case asks about) brings it to about 2,300 messages and 1,300 memories by day 180.

The timeline is replayed through the app's own code (chats, `Memory::formFromChat` after every conversation, `Memory::forget`, `Memory::correct`, `ChatRepository::deleteChat`, pauses dated to the simulated day, Library rescans), so a checkpoint's profile holds what Archivist would know that day. Its cases (`checkpoint: 45 | 120 | 180`) were written by hand from the timeline, never from what Archivist stored.

Two ways to run it:

- **Native** (`archivist-lab longitudinal [--checkpoints 45,120] [--split dev] [--formation adaptive --url … --model …] [--check-privacy]`): for each checkpoint, a fresh profile, then each case's question through the chat's memory retrieval (`Memory::search` with the reply's policy, for the case's Agent, Hat and Library) and the store itself. A case passes when an expected answer is among the retrieved memories, no `wrong` value is in a current memory, an abstention's `wrong` value is not retrieved at all, and no `stored.absent` text is in any memory. Abstentions without a `wrong` value (missing information) can only be judged on an answer, so they are counted, not scored. Each question also goes through raw recall from other conversations (`ContextSources::conversationRecall`, the reader's scope, as from a new conversation; Memory/MEMORY.md, "Recall from other conversations"): an abstention's `wrong` value and anything under `expected.notRecalled` must not be recalled, and `expected.recalled` must be; a failure there counts as retrieved (leaked, or stale as current) and in its own counter, `unauthorizedRecall`. A case may set `libraryAccess: revoked` to ask as an Agent that may no longer read the Library. Timelines can `restore` one archived card. Privacy failures (anything forgotten, deleted, paused, credential, sensitive or out of scope stored, retrieved or recalled) are listed apart and must be none; `--check-privacy` exits 1 otherwise, and `core-lab-test` checks it.
- **Real-model answers**: an experiment with `dataset: {id: archivist-longitudinal, checkpoint: 120}` runs the full engine on that day's profile (the trial's Agent takes the subject's conversations and memories, including what it forgot), so answers, citations, abstentions and leaks are judged by the usual evaluators. The snapshot is built with the rules; model formation is available only in the native run.

Results are in `docs/sprints/intelligence-memory.md` ("Longitudinal simulation").

## Limits of this version

- Scripted models measure the pipeline, not intelligence. Real-model runs work through the gateway, but none has been run with a paid budget yet.
- One dataset. Its cases are short and synthetic.
- Repetitions of one case aren't independent, so intervals are a lower bound on uncertainty.
- The deterministic evaluators read claims from wording: negations, corrections (an em dash ends a negated clause), superseded or deprecated values, hedges ("I cannot confirm") and common abstention phrasings (v3 of answer-correctness, required-facts and abstention). A real model can still phrase things they don't recognise; check its trials before trusting a verdict.
- `maxRuntimeSeconds` applies to each attempt: a resumed run gets the full time again. Spending and token limits do carry over.
- Memory as a dimension covers the existing history, recall and learned-note budgets. The memory overhaul is out of scope.
- Each run builds its own snapshot, so database ids differ between runs. The context compiler used to break equal-score ties between sources by their reference key, which contains those ids, so two runs of one experiment could differ where a tight budget chose between equally scored sources (`sw-db-lead`, `rs-tw31-noise` at 300 evidence tokens: 2 to 4 of 66 trials differed between runs). The compiler now breaks ties by Library, path, lines, time and text, with ids last; the same check gives 0 of 66 across runs. This changes normal chats too: equal-score sources are now ordered by what they are, never by their ids. Scripted models are deterministic given the same context; a real provider is not, whatever the seed.
