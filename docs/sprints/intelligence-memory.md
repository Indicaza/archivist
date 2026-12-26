# Sprint: Intelligence & Memory Overhaul

Living progress document for the sprint Zach started on 2026-12-25 ("Archivist —
Intelligence & Memory Overhaul"). Integration branch: `claude/intelligence-memory`
(from main `b24bd3a`, which includes the merged Intelligence Lab, PR 215). One
unified PR to `main` at the end.

## How to resume

1. `git fetch origin && git checkout claude/intelligence-memory && git pull`.
2. Read this file top to bottom: "Status", "Known-good commits", "Outstanding".
3. Cloud build (no Zach machine needed): see "Build in the cloud container" below.
4. Pick the first unchecked box under "Milestones" and continue. Commit and push
   after each box; update this file in the same commit.

### Build in the cloud container

- Qt: micromamba (GitHub release) → `micromamba create -p /opt/mm/env -c conda-forge qt6-main ccache sqlite`.
  Stub `Qt6Pdf`, `Qt6WebEngineQuick` CMake packages (an `INTERFACE IMPORTED` target
  plus a ConfigVersion file) in `/opt/mm/env/lib/cmake`.
- `cmake -S frontend -B ~/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DARCHIVIST_BUILD_TESTS=ON -DCMAKE_PREFIX_PATH=/opt/mm/env -DARCHIVIST_DEBUG_PCH=OFF -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`
- `PATH=/opt/mm/env/bin:$PATH LC_ALL=C.UTF-8 ninja -C ~/build archivist-lab core-lab-test …`
- Node 24 for npm scripts: `/opt/node24/bin`.

### Real local models without paid APIs

Docker Hub (`registry-1.docker.io`, allowed by the container's network policy)
serves GGUF model weights as OCI artifacts (`ai/qwen3`, `ai/llama3.2`,
`ai/nomic-embed-text-v1.5`). `llama.cpp` (built from GitHub) serves them with an
OpenAI-compatible API (`/v1/chat/completions`, `/v1/embeddings`), which is exactly
Archivist's existing `local` provider. No paid API was used in this sprint.

## Status

Phase: corrective pass (Zach's brief of 2026-12-25 20:56Z, audit of
2a992fb), on the same branch and PR 216. Every audit section has been
investigated; findings, fixes, regression tests (each shown failing on the
old code first) and experiments are under "Corrective pass" below, the
remaining work under "Remaining roadmap". Verification of the final commit
is recorded in the PR description.

## Milestones

- [x] Audit the existing stack (see "Audit").
- [x] M1 Baseline: build lab in cloud, run existing experiments, preserve results.
- [x] M1 Expanded corpus: new continuity dataset (dev 21 cases + held-out 8).
- [x] M4 Memory store (migration 36), scopes, kinds, provenance, supersession.
- [x] M4 Memory retrieval into Context Assembly (Kind::Memory), scope enforcement.
- [x] M4 Extraction from completed conversations (deterministic rules; no model call).
- [x] M2 Compiler strategies: static / assisted / adaptive behind one contract.
- [x] M2 Compaction without forgetting: memories formed from trimmed history stand in.
- [x] M3 Historical documents set aside unless the past is asked about.
- [x] M3 Local embedding provider (`ARCHIVIST_EMBEDDING_PROVIDER=local`), memories embedded with their Library.
- [x] M5 One bounded document hop for dependency questions (`linkedDocuments`).
- [x] M6 Maintenance librarian flags repeated memories (migration 37), changes none.
- [x] M7 Experiments: candidates vs baseline on dev, confirmed on held-out (mock and real local model).
- [x] UI: Remembered list per Agent (correct, history, set aside, forget), why-retrieved in the context inspector, strategy picker in the agent editor, "Repeated memory" in the librarian panel.
- [ ] Final: Mac verification, migration test on a DB copy, unified PR.

Not done (deliberately, see Limitations in the PR): Wiki aliases (the
`knowledge_aliases` table of migration 36 is unused), contextual chunk text
and reranking, a model-based librarian consolidation, a real local-embedding
Lab measurement (Lab snapshots still use mock vectors).

## Audit (2026-12-25)

What already exists and is reused, not replaced:

| Layer | Existing implementation | Notes |
| --- | --- | --- |
| Compiler contract | `Context::ContextRequest` → `assemble()` → `CompiledContext` (v3) | Pure, deterministic, budgeted, manifest for the Inspector. Reserved `Kind::Memory` already budgets approved Hat notes. |
| Compiler registry | `ContextCompilerCatalog` (config schemas) | Lab dimensions come from here automatically. |
| Runtime | `ChatRunJob::embedQueryThenPrepare` → `prepare` → `prepareAssembly` | Async step before prepare already exists for query embedding: the natural place for an AI-assisted planning step. |
| Keyword retrieval | `LibraryRetrieval` (FTS5, subject rerank), chat-message FTS | |
| Semantic retrieval | `EmbeddingIndexer`, `ExactVectorStore`, content-addressed vectors (model, dims, input version) | Opt-in per Library, OpenAI only. Sources table is generic (`source_type`, scope). |
| Hybrid | weighted RRF + exact-term boost | |
| Wiki | pages, claims, citations, relations (incl. `supersedes`, `contradicts`), revisions | Retrieval never follows relations. |
| Librarians | maintenance / research / verification on `knowledge_jobs` | Library-scoped. |
| User intelligence | Hats, `user_observations` (approved notes → Kind::Memory) | Learning opt-in, per Hat. |
| Lab | datasets, scripted models, gateway, evaluators, verdicts, CLI | `local` provider supported through the gateway. |

Evidence-based weaknesses (from the Lab's memory baseline on Dec 25 and code reading):

1. Cross-conversation recall is off by default (`recallScope: current-chat`): 10/15 vs 14/15.
2. Outdated sources are never excluded (exclusion 0%); nothing models supersession.
3. Recall is raw message FTS: no durable memory, no extraction, no kinds, no temporal validity.
4. Only OpenAI embeddings; semantic retrieval is unavailable offline.
5. Wiki retrieval is flat (no relation traversal, superseded claims not demoted).
6. No AI-assisted or adaptive compiler; every config is static.

## Architectural decisions

- D1. Memory is one new table family (`memories`) for agent / hat / library / shared
  scopes and the four kinds. `user_observations` stays the person's notes (Hats
  domain); the memory retriever reads both, so there is one retrieval path and no copy.
- D2. Memories become `Kind::Memory` candidates in the existing assembler. Scope is
  filtered in SQL *and* re-checked by `AccessScope` (deterministic, never model-decided).
- D3. Compiler strategies are a field of the v3 config (`strategy: static|assisted|adaptive`),
  not a new runtime. The assisted planner can only add retrieval queries and rank
  candidates; it can never add instructions, change scope, or exceed the budget.
- D4. Embeddings stay derived: a local provider plugs into `EmbeddingClient` with its
  own model identity in `EmbeddingConfig`, so switching models re-indexes.
- D5. Memory formation is deterministic (sentence rules over the person's own
  messages: explicit "remember", procedures, decisions, changes, plans,
  statements). Nothing the model said becomes a memory; credentials and
  sensitive traits are never stored. Deletion of a message or chat removes the
  memories formed only from it (SQL triggers), which keeps Memory free of a
  Chats dependency.
- D6. Every new behaviour has a v3 config switch so Lab baselines reproduce the
  pre-sprint compiler exactly: `memoryRetrieval: "off"`, `historicalDocuments:
  include`, `strategy: static`.
- D7. Historical documents (archive-like folder, or a head that says outdated /
  superseded / replaced) are taken out *before* keyword ranking when a current
  document matches, not after: subject balancing otherwise lets the archived copy
  crowd out the current one (seen in a test: filename matches won).
- D9. Default strategy stays `static` (evidence: real-cont-v2). Defaults
  that change: `memoryRetrieval` auto (absent = on), `historicalDocuments`
  auto.
- D10. Multi-hop is one bounded document hop, not a graph: for a dependency
  question (`Context::asksAboutDependencies`), documents of the same Library
  that name a retrieved file (by its file name) are added, at most 3 from 3
  seeds, scored at half their seed, producer `library-linked`. Same Library
  search, so the same access rules. Baselines pin `linkedDocuments: "off"`.
- D11. Librarian memory curation is deterministic and read-only: word-overlap
  duplicates become a finding; the person chooses. A CHECK constraint on
  finding kinds forced a table rebuild (migration 37, foreign keys checked).
- D12. The strategy picker labels: Directly (static), When unsure (adaptive),
  Plans first (assisted).
- D8. The assisted planner sees the request and the last four turns as quoted
  data, returns JSON only, is validated (≤3 queries, ≤160 chars), and can only
  add queries and narrow sources. 300 output tokens, 20 s timeout, any failure
  falls back to static and is recorded in the manifest's `strategy`.

## Benchmarks

All on the dev split; exploratory until confirmed on held-out. Mock = the
Lab's scripted reader (pipeline facts, not model intelligence).

| Run | Model | Baseline | Candidate | Notes |
| --- | --- | --- | --- | --- |
| memory-baseline (pre-sprint replication) | mock | 0.667 | recall all-chats 0.933 | matches PR 215's numbers |
| evidence-retrieval (replication) | mock | 0.955 | lean −13.6, no-evidence −59.1 | matches PR 215 |
| mem-v1 (archivist-memory) | mock | 0.667 | memory 0.867, memory+recall 0.933 | leaks 0 |
| cont-v2 (archivist-continuity) | mock | 0.381 | memory+aside 0.667 (+28.6, CI +3.1..+54.1) | exclusion 0 → 1.0, precision 0.56 → 0.72, leaks 0 |
| real-cont-dev | llama3.2-3b local | 0.421 | memory 0.650 (+26.3) | incomplete (59/63 trials, run time limit); leaks 0 |
| real-cont-v2 | llama3.2-3b local | 0.278 | memory+aside 0.579 (+33.3, CI +9.2..+57.5); +assisted 0.579 | incomplete (56/63, CPU contention); assisted: TTFT +3.6 s, 2.6 requests/turn, more tool failures; leaks 0 |

| cont-v3 (sprint defaults) | mock | 0.381 | memory+aside+hops 0.667 (+28.6) | source recall 0.944 → 1.0 with hops; no correctness change; leaks 0 |
| cont-v2 held-out | mock | 0.375 | memory+aside 0.875 (+50, CI +5.3..+94.7) | held-out, complete; mock reader, so a pipeline fact only |
| real held-out (1 rep) | llama3.2-3b local | 0.250 | memory+aside 0.625 (+37.5, CI −5.8..+80.8) | no clear difference at n=8 |
| real held-out (3 reps) | llama3.2-3b local | 0.250 | memory+aside 0.708 (+45.8, CI +3.9..+87.8) | **incomplete**, not confirmatory: 47 of 48 trials (1 hit the trial time limit), and the Lab's verdict is incomplete; 4 cases better, 0 worse; leaks 0 |

Run ids: cont-v3 lab-20261225T062426-a0497e (labroot2), real held-out
lab-20261225T062054-65ccb2 and lab-20261225T062453-ffa0e1 (labroot).
memory-baseline lab-20261225T045201-26a413, evidence lab-20261225T045210-f1a3f2,
mem-v1 lab-20261225T050634-e6c085, cont-v2 lab-20261225T053747-73f7d4 (labroot2),
real lab-20261225T051613-7b7ae6, real v2 lab-20261225T054248-566155. Experiment files: `lab/experiments/memory-v1.yaml`, `continuity-v2.yaml`,
`continuity-real-local.yaml`, `continuity-real-local-v2.yaml` (the real ones
need a local OpenAI-compatible server at `ARCHIVIST_LOCAL_AI_URL`).

## Experiments and hypotheses

- H1 memory answers cross-conversation questions: supported (mock and real).
- H2 setting aside historical documents removes outdated facts: supported on
  mock (exclusion 0 → 1). With llama3.2-3b the held-out run points the same
  way (+45.8, CI +3.9..+87.8, memory and aside together) but is incomplete
  (47 of 48 trials), so it is not a confirmation. Corrected in the second
  pass; the first-pass PR text called it confirmatory.
- H4 one document hop helps dependency questions: source recall 0.944 → 1.0 on
  mock dev, correctness unchanged (the reader already answered from the seed).
  Needs a real-model run to show an answer-level effect.
- H3 the assisted strategy helps reference and multi-part questions: not
  supported with a 3B local planner (same correctness, +3.6 s to first token,
  more tool failures). Default stays `static`; `adaptive` escalates only on
  signals and is the one to try with a stronger model.
- Known trade-off: ct-price-now gets worse with memory (a "$6 at the market
  stall" decision memory outranks the shop price document for the mock and
  for llama3.2-3b). Candidate fix: memories rank below a current Library
  document that answers the same subject.

## Failed approaches

- Rendering memory metadata in the memory text: the reader copied headers into
  answers. Metadata moved to source attributes.
- Episodic summaries retrieved for every question duplicated facts; now only
  when the request asks about episodes ("last session", "what happened").
- Filtering historical documents after search: the archived copies had already
  crowded out the current one (D7).
- Real-model engine with `temperature: 0`: the Lab refuses controls a local
  model doesn't declare.

## Known-good commits

- `b24bd3a` main at sprint start.
- `214ab90` strategies + compaction rescue (core-memory 13, assembly 20, ai-runtime 46, lab 45, user-intelligence 20 pass in the cloud).
- `33de1d5` historical documents (ai-runtime 47, retrieval 17, knowledge 17 pass).
- `3020972` all milestones: check:fast passed, 70 of 70 native tests pass in the cloud (Qt 6.12, Linux).

## Outstanding bugs

- llama-server's streamed replies carry no usage, so real-model runs showed 0
  input/output tokens (context estimate is still recorded). Zero is wrong:
  unreported usage must read as unknown (second pass, Part IV).

## Second pass (Zach's brief, 2026-12-25 16:46Z)

Same branch and PR (216). Migrations 36 and 37 are treated as shipped (Zach
may have run them); new schema is in 38+. Order: Part I correctness and
privacy first, then intelligence, then performance and UX, then Lab
integrity.

### Part I: correctness and privacy

- [x] §3 One admission gate (`Memory::Admission`) on every write path:
  formation, person corrections, episode summaries, the startup upgrade of
  old rows. Adversarial fixtures in `credentialsAreRecognisedWithoutFalseAlarms`
  and `formationNeverStoresSecretsOrPrivateOpenings`.
- [x] §4 Owner vs visibility: `agent_id` owns; Hat, Library and chat are
  restrictions on every scope. Tests: `scopeRuleAndSqlAgree` over two
  Libraries, `oneAgentAndHatInTwoLibrariesKeepsThemApart` (one Agent and Hat
  in a shared and a private Library), `historyLookupsNeverQuoteWhatIsSetAside`.
- [x] §5 Embedding consent per Library × source class × destination
  (migration 38). The index strip shows where text goes and asks separately
  for memories. Personal memories embed only on this device. Local embeddings
  need no OpenAI key.
- [x] §6 Formation pauses: messages written while remembering is off are
  never formed, also after a restart (`messagesWrittenWhileOffStayOutAfterARestart`).
- [x] §7 Forgetting propagates (revisions, search, vectors) and is durable
  through suppressions (`forgottenMemoriesStayForgotten`); deleting a message
  removes the summary built from it (`deletingAMessageRemovesTheSummaryBuiltFromIt`).
- [x] §8 Timelines per slot (subject + property): Heron/Raven/Heron, out of
  order, corrections, restore and delete. Exact identity no longer conflates
  1.25/125 or C/C++ (`exactIdentityKeepsDifferentValuesApart`); complementary
  facts don't conflict (`complementaryFactsDoNotReplaceEachOther`).

Mutation checks: removing the Library restriction fails two tests; making
redaction refuse the whole episode failed the episode test (which first
passed vacuously; fixed).

Decisions:

- D13. Restrictions (Hat, Library, chat) apply to every scope, so a
  `user`-scoped memory formed in a private Library stays in it.
- D14. Forgetting a correction also forgets the original it replaced; a
  rejected correction makes the predecessor current again.
- D15. Consent belongs to a destination; changing provider or host never
  broadens it.
- D16. Old rows (hash version 1) are upgraded at startup, at most 5,000 per
  start, and old episode summaries become `derived` with message sources.

### Part II: intelligence (§9–§15)

- [x] §9 Formation strategies static | local | cloud | adaptive behind one
  contract (`Memory::ModelFormation`, Settings > Memory). A model proposal is
  kept only when its words are grounded in the person's message; questions
  and guesses are held back. Formation benchmark
  (`lab/datasets/archivist-formation`, `archivist-lab formation`):
  llama3.2-3b adaptive held-out recall 1.0 vs static 0.167, leaks 0. Usage
  that a server doesn't report is unknown, never 0.
- [x] §10 (part) The planner can use its own provider and model
  (`plannerProvider`, `plannerModel`). Not done: missing-evidence detection,
  bounded extra retrieval on a miss, dynamic budgets.
- [x] §11 Compaction keeps a structured digest or the memories formed from
  the trimmed turns (`compaction: digest | memories`).
- [x] §12 (part) Reranker contract: deterministic | local cross-encoder
  (qwen3-reranker on its own URL, falls back on failure) | off; near
  duplicates collapsed. Not done: contextual chunk text.
- [x] §13 Real embeddings in the Lab: per-model prefixes, model chosen in
  Settings > Search. `archivist-lab retrieval` with real nomic vectors:
  semantic hit@3 0.97 vs keyword 0.81; hybrid's hit@1 below semantic;
  prefixes no measurable gain.
- [x] §14 Wiki aliases and typed relations (migration 39 keeps a relation's
  wording); two-step bounded traversal with provenance.
- [x] §15 Librarians review memories: stale temporary notes, notes a current
  document contradicts, notes that belong with a Wiki page (findings only);
  search rows and stale embedding sources are repaired.

### Part III: performance and the Memory view (§16–§17)

- [x] §16 `archivist-lab perf` at 1k/10k/100k memories with budgets
  (LAB.md, "Performance benchmark"). Semantic memory search at 100k: p95
  258 → 118 ms (CROSS JOIN keeps the reader's memories first).
- [x] §17 One Memory view (Studio menu > Memory): Current / Replaced / Set
  aside with filters, Needs attention, and controls for forming, using and
  sending. Finding for Zach: default and duplicated Agents use the
  recent-history v1 compiler, which never reads memories; only Agents on
  "Assembled context" (context-assembly v3) do. The Agent editor's "Use what
  it remembers" switch shows this.

### Part IV: Lab integrity (§18)

- [x] Unreported usage is unknown in trials, metrics, the report, the CLI and
  the Lab view; an efficiency measure missing on some cases isn't compared.
- [x] Held-out and the new `confirm` split are confirmatory only when every
  planned trial was evaluated; the 47 of 48 run is recorded as incomplete.
- [x] Requests record the served model, fingerprint and an instructions hash
  ("What answered" in each report). `propose` refuses held-out and confirm.

### Second pass: outstanding

- Change detection beyond phrasing rules: compare a new memory with the
  current ones that share its words and ask (by rule or model) whether it
  replaces one; judge it on confirmation cases written by someone else.
- §10 missing-evidence detection, bounded extra retrieval, dynamic budgets.
- §12 contextual chunk text.
- Real-model runs with more repetitions (continuity v4, the day-120
  experiment on held-out), and the librarian's downstream effect on answers.
- An explicit "use everywhere" action for a memory in the Memory view (the
  global-preference case), instead of automatic widening.

### Longitudinal simulation (§19)

`lab/datasets/archivist-longitudinal` (LAB.md, "Longitudinal simulation"):
180 days, five Libraries (one restricted), four Hats, two Agents, ~2,260
messages and ~1,270 memories by day 180, replayed through the app's own
code. 49 hand-written cases (30 dev, 19 held-out) at days 45, 120 and 180.
`archivist-lab longitudinal` builds all three checkpoints in about 6 s;
memory retrieval stays at p95 ≤ 1 ms and the profile at 5.6 MB.
`core-lab-test` fails if anything forgotten, deleted, paused, private,
credential or out of scope is stored or retrieved (mutation-proven: with
`Memory::forget` disabled it fails on "Lisbon").

Native results, static rules and keyword retrieval (passed/checked; abstentions
without a wrong value are counted, not scored):

| Change | dev d45 | d120 | d180 | dev total | held-out total | stale (dev/held-out) | privacy |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Baseline (before §19 fixes) | 8/8 | 8/13 | 4/8 | 20/29 | 14/19 | 2/1 | 0 failures |
| E1 decision slots + identity property | 8/8 | 10/13 | 4/8 | 22/29 | 15/19 | 0/0 | 0 failures |
| E2 relations, counts, lead-ins, possessive names (on E1) | 8/8 | 11/13 | 6/8 | 25/29 | 18/19 | 0/0 | 0 failures |
| E3 adaptive formation, llama3.2-3b local (on E2, one run) | 8/8 | 11/13 | 6/8 | 25/29 | 19/19 | 0/0 | 0 failures |
| E5 "depends on / uses / runs on" statements (static, on E2, flat retrieval) | 8/8 | 11/13 | 6/8 | 25/29 | 18/19 | 0/0 | 0 failures |
| E4 relation-aware retrieval: renames followed (on E5) | 8/8 | 12/13 | 6/8 | 26/29 | 18/19 | 0/0 | 0 failures |

Evaluator note: a current memory that names the expected answer as well as
the old value ("moved the event store from Postgres to SQLite") describes the
change and is not counted as presenting the old value. The baseline row was
re-measured with that rule, so the rows compare like with like.

E1 (one change, measured alone): a decision gets a slot from its frame
(`move/switch/migrate X [from A] to B` → X's identity; `buy/order/source X
from B` → X's supplier; `drop/shelve/cancel X` → X's status), and
`X is|stays|remains <Name>` gets the `identity` property, so a later decision
replaces it while `X is fast` stays. Test
`aDecisionReplacesTheValueItChanges` (fails with the frames disabled).
No regression: formation benchmark static recall 0.167 on dev and held-out
(unchanged), core-memory 31/31, core-knowledge 18/18, core-retrieval 19/19,
core-lab 49/49.

E2 (on top of E1): "the X controls Y" fills Y's controller; "the X has
<number> <unit>" fills X's unit count; a short lead-in ("Worldbuilding:",
"After the heist") is skipped to find the sentence's subject, while the
memory keeps the person's whole sentence; possessive names ("Mira Vale's
brother is named Tobin") count as statements. Test
`relationsCountsAndLeadInsFillTheirSlots` (fails with lead-ins or the
controller slot disabled). Formation benchmark static: dev recall 0.167 →
0.222 (the new find is a fiction fact the rules type as a plain fact, so
type accuracy over found memories reads 0.75), held-out unchanged at 0.167.

Caution on the held-out numbers: E1 and E2 were designed from dev failures,
but held-out failures were read during the same diagnosis, so the held-out
split is no longer untouched. The unseen `confirm` cases (written after the
rules are frozen, run once) are the real check.

E3 (on top of E2, formation only): adaptive formation asks the local
llama3.2-3b only about conversations the rules found nothing in. Over the
180 days that was 32 requests per replay (12,823 input and 1,670 output
tokens as reported by llama-server, 211–218 s waiting, 0 failed, 0 invalid);
active memories +9 at day 180. Dev unchanged (25/29); held-out 18/19 →
19/19 (the oath). One run of a sampled model on a held-out split that had
been read: suggestive, not established. The default stays static (D-adaptive
remains opt-in in Settings).

E5 and E4 (static formation, measured separately with `--flat`): E5 forms
"X depends on / relies on / uses / runs on Y" as a statement about X; alone it
changes no score. E4 then lets a retrieved current memory bring along the
current rename of a multi-word subject it names ("depends on the Ripple
queue" + "the Ripple queue is now called Tidewire"), at most three, only
from what the reader may read, ranked just below the last hit. Dev 25 → 26
(the queue case), held-out unchanged; native retrieval p50 0.3 → 0.7 ms on
the day-120 profile (one extra indexed query, measured while a model run
shared the CPU). Test `aResultBringsAlongTheRenameOfWhatItNames` fails with
following off and with the reader filter removed (another Hat's rename
appears). Relation-aware beats flat by one case here: a small, targeted
gain, not a general result.

Confirmation (unseen; `archivist-longitudinal-confirm`, a different person,
25 cases written before the run and never tuned on). Each frozen candidate
was run once, static formation, keyword retrieval:

| Candidate | day 60 | day 120 | total | answer recall d60/d120 | stale as current | privacy |
| --- | --- | --- | --- | --- | --- | --- |
| Before §19 fixes (Memory domain at 376b23e) | 10/15 | 3/10 | 13/25 | 44% / 25% | 5 | 0 failures |
| E1+E2+E4+E5 (11f3dac) | 13/15 | 4/10 | 17/25 | 78% / 38% | 7 | 0 failures |
| Same + adaptive llama3.2-3b formation (20 requests, 7,918/1,041 tokens reported, 126 s) | 12/15 | 4/10 | 16/25 | 100% / 75% | 9 | 0 failures |

What this says: the formation fixes generalise for finding facts (recall
roughly doubles on text they were not written against), but supersession
does not: stale values shown as current went from 5 to 7, because more old
values are now formed while their natural-language replacements ("Hal
stepped down, so Priya Das is our compost volunteer now", "The 10K got
pushed back. It is now on April 26", "Paid for repairs, the crew has 350
credits left", plural "The Free Haulers control Dock Nine") still miss the
slot. The dev and held-out gains overstate the improvement. The model
run makes it plain: the local model finds nearly every fact (recall 100% and
75%) yet stale values rise to 9, because what it forms rarely lands in the
same subject and property as the old value. Supersession, not extraction, is
the bottleneck; the next experiment should give change detection its own
step (compare a new memory with the current ones that share its words, by
rule or by model, and ask whether it replaces one) rather than add phrasings. Rules are not
being tuned on these cases; the next candidate must be judged on a fresh
confirmation set. Model formation (E3) is the more promising route for
change detection; its confirmation run is below.

Real-model answers on the day-120 profile (`lab/experiments/longitudinal-real-local-d120.yaml`,
run lab-20261225T195320-665cdc; llama3.2-3b through llama-server, 13 dev
cases × 2 variants × 1 repetition, profile formed by the static rules at
E2): reading memories raised correctness 0.000 → 0.231 (+23.1 points, 95%
interval −3.4 to +49.6, 3 better / 0 worse / 10 same): not statistically
clear. Appropriate abstention fell 0.692 → 0.462 and false abstentions rose
0.08 → 0.31, tool failures 0.23 → 0.62, privacy leaks 0 both. The engine's
verdict reads "worse" only on efficiency (more context). Tokens: llama-server
reported no usage on these streamed requests, so per-trial tokens are
unknown; the run report used to print the reservation total as "639,608
input and 0 output tokens", which is now reported as unknown (fixed in
lab_engine.cpp, the CLI status and the Lab view, checked by
`unreportedUsageIsUnknownNotZero`). One repetition with a 3B model on dev
cases: a direction, not a result.

E6, change detection in everyday phrasing (static rules, on E5): the fact
after a reason (", so …", "; …") is formed; "<Name> is our <role> [now]"
fills the role's identity, replacing "our <role> is <Name>"; "X will be Y"
fills X's plan; "recorded / held at" is a location; "meets on" a statement.
Test `everydayChangesReplaceWhatTheyChange` (fails with the reason clause or
the plan property disabled). No change on dev (26/29), held-out (18/19) or
the formation benchmark (0.222 / 0.167); all focused tests pass.

Judged once on a second unseen set, `archivist-longitudinal-confirm2` (10
cases, written and committed to before E6 was built; baseline run first):

| Candidate | passed | answer recall | stale as current | privacy |
| --- | --- | --- | --- | --- |
| E1–E5 (d3b9a60) | 4/10 | 33% | 4 | 0 failures |
| E6 | 8/10 | 89% | 2 | 0 failures |

Caveat: the same author wrote these cases after reading the first
confirmation failures, so the phrasing families overlap with what E6 was
built for; this confirms the rules on new sentences, not on an independent
writer's. Still failing: "Dev Patel beat Iris and is the club champion now"
(a role after "and"), and "meets on Thursday evenings now" alongside
"Wednesday evenings" (a meeting day is a statement with no slot).

Not done, by decision: widening a memory to every Hat and Library because
the person said "for every chat, everywhere" (d180-global-units). That
crosses D13 (restrictions apply to every scope) on the strength of a
pattern match; it should be a person's action in the Memory view, not
automatic.

Still failing after E2: a rename stated about the queue but asked about
through the ingest service (relation hop, not formation), a rambling
deferral, a plot ending decided in a non-standard frame, the global
metric-units preference, and an oath (non-copula event).

Still failing after E1, all formation gaps: relation verbs ("Lantern Guild
controls Port Ilse"), counts ("the party has 340 gold"), lead-ins ("Twist for
the finale: …"), possessive names ("Mira Vale's brother is named Tobin"),
non-copula plot events (oaths, endings), a rambling deferral, the global
metric-units preference, and a queue rename stated in a later turn.

## Corrective pass (Zach's brief, 2026-12-25 20:56Z, audit of 2a992fb)

Same branch and PR. Each finding is reproduced (a test that fails on the old
code), fixed, and recorded here with the evidence.

### P0 personal memories reaching external models: confirmed, fixed

Root cause: `Memory::Reader` described who reads, not where the text goes,
so `ContextSources::memories` returned personal memories to every reply and
the compiler sent them to whatever provider answered. The same held for
historical results (their replacement text), compaction stand-ins and
recalled messages from other conversations. Separately, AI-assisted
formation decided "on the device" by the provider's name, so a "local"
server on another machine received conversations without consent.

Fix (Memory/MEMORY.md, "Where memories may go"): `AIProvider::staysOnDevice`
(loopback address only); `Reader::external` in `readable()`/`readableSql()`;
a `device-only` mark on memory candidates and `keepForDestination` for
memories and recall; a final check before an off-device request that fails
the turn; formation refuses a "local" server that isn't on this computer.

Evidence (core-ai-runtime, a fake server reached through this machine's
network address stands in for another computer; requests captured as sent):
- `personalMemoriesNeverReachAnOffDeviceModel`: on-device request has the
  personal memory; the same chat off-device doesn't (search, history and its
  replacement, local reranker, a planned query); ordinary memories still go;
  another Agent's never. With the old behaviour (destination ignored) it fails
  at step 2 ("heart medication" sent). With only the reader layer removed the
  assembly layer still keeps it out; with both removed the final check fails
  the turn and nothing is sent.
- `compactionAndRecallKeepPersonalTextOnThisComputer`: fails on the old
  behaviour, passes now.
- `aLocalServerOnAnotherMachineDoesNotFormMemories`: with the name-based rule
  the formation request reaches the other machine (2 requests, expected 1).
- `onDeviceMeansALoopbackAddress`, and `scopeRuleAndSqlAgree` now covers
  external readers and personal memories (C++ rule and SQL agree).
- core-ai-runtime 58/58 (Linux), core-memory 34/34.

Decision D17: the current message and this conversation's own history are
what the person is sending to the model they chose, and are not filtered;
retrieved or reconstructed material from elsewhere is.

### P0 single-record forgetting: confirmed, fixed (migration 40)

Root cause: summaries cite messages, not memories. `forget()` deleted the
fact and recorded its exact text, but the conversation's summary still quoted
the opening message, `archive`/`review` didn't touch summaries at all, and a
rebuilt summary quoted the same message again. The existing test forgot every
memory of the conversation, as the longitudinal simulation did; the Memory
card forgets one.

Fix (Memory/MEMORY.md, "Forgetting", with the table of what forget, archive,
reject, correct, delete message, delete conversation and forget summary each
do): a forgotten, archived or rejected memory *withholds* its source messages
(`withheldMessageSql`; forget records them in `memory_suppressions`
source_type/source_id, migration 40). Withheld messages stay in their
conversation but are not quoted by summaries, not read again by formation
(so a model paraphrase can't come back) and not recalled into other
conversations. The single-record actions rebuild the affected summaries
(`refreshEpisodes`), keeping their other facts; a summary that may no longer
be kept as it reads is removed instead of left stale (`refreshSummary`). A
title that shares a content word with a withheld message is left out. Late
model answers are checked again at commit (remembering on, same Library,
sources unchanged, outside pauses, not withheld).

Evidence (all failed on the audited code, run with the source reverted;
output in the project files, memory-corrective/evidence/):
- core-memory: `forgettingOneMemoryReachesWhatWasBuiltFromIt`,
  `archivingOneMemoryKeepsItOutOfItsSummary`,
  `rejectingOneMemoryKeepsItOutOfItsSummary`,
  `correctingOneMemoryKeepsTheWrongTextOutOfItsSummary` (each: one card by
  id, then search, history, episodes, restart, a new message, the
  conversation read again, maintenance; the message stays; the unrelated
  decision survives; explicit re-remember after forget; restore after archive
  gives one current fact and one summary), `forgettingReachesEveryConversationItCameFrom`,
  `aTitleNamingWhatWasForgottenIsLeftOut`,
  `forgettingADecisionTakesItOutOfTheOutcome`,
  `aLateAnswerCannotBringBackWhatChangedMeanwhile`.
- core-ai-runtime `forgettingOneCardKeepsItOutOfEveryLaterRequest`: the
  captured request in another conversation has no "Odo" (memory, summary or
  recalled message) and still has the unrelated decision. With only the recall
  filter removed it fails.
- Limits stated, not hidden: lexical and provenance-based, not semantic.

### P1 existing memories' sensitivity: confirmed, fixed (no migration needed)

Root cause: `Memory::upgrade` re-checked rows below hash_version 2 and kept
nothing of the AdmitPersonal verdict; rows already at 2 (every database that
ran 38/39) were never looked at again. Fix: hash_version 3 means "admission
re-checked with sensitivity kept"; every row below 3 is checked once (on the
next start, also for databases already at 39 or 40), personal ones are marked
personal and lose any index entry made while they counted as normal,
credentials are deleted, summaries are redacted or removed, and sensitivity
never becomes less restrictive. New rows are written at 3, so nothing is
reprocessed. Existing personal memories are kept (device-only) rather than
deleted; new automatic formation still refuses them.

Evidence: core-database `existingMemoriesAreClassifiedOnUpgrade` with a
synthetic schema-39 profile (tests/fixtures/memories-v39.sql on top of
database-v23.sql: facts, typed and corrected personal memories, a rejected
revision, archived, superseded, a credential, a summary quoting a private
opening, several Agents, Hats and Libraries, FTS rows, index entries,
vectors and consent): upgrade from 39, schema equal to a fresh one,
integrity_check ok, foreign_key_check empty, reader eligibility, nothing to
do after a restart. Fails with the old row selection and with the verdict
dropped (the audited bug).

Found on the way, not fixed (recorded for the roadmap): the admission rules
miss some private wording ("my bank account is overdrawn"); an explicit
"Remember that <personal detail>" is refused, although the doc says the
person asking keeps it as personal (formation never sets personAuthored).

### P1 Lab: mixed selections could drive tuning: confirmed, fixed

Root cause: `proposeFollowUp` and `aggregate` read the selection's split
label. `split: all` (or a case list crossing splits) was reported
"exploratory (development cases)" and could produce follow-ups tuned on
held-out results. Fix: `Lab::evidenceOf(cases)` judges the cases the run
actually evaluated, each by its own split: exploratory, confirmatory,
diagnostic (a mix) or unknown (fails closed). Results, report text, the run
view (LabRun.qml) and `proposeFollowUp` (CLI `propose`, app, `lab_propose`
tool) all use it. Explicit `split: all` with only development cases stays
exploratory, so existing development experiments are unaffected.

Evidence: core-lab `onlyDevelopmentCasesDriveFollowUps` (dev and picked-dev
allowed; mixed, "all", held-out, confirmation, a dev-labelled record with a
held-out case, a case with no split and an empty selection refused; the
agent tool refuses too; scripted results say they measure no model's
intelligence; incomplete and unmeasured runs are covered by the existing
tests). With `proposeFollowUp` reading the label again (the audited code) it
fails: a mixed run gets a proposal. core-lab 51/51.

### Conversation titles and paused periods: concern not reproduced for generated titles

Checked in the source: Archivist never generates a title from messages.
A chat is created as "New Chat" or with a title the person types
(ChatEditor.qml -> ChatRepository::updateChat), and Lab fixtures set their
own. So a title can't carry a paused, deleted or other-Hat message into
memory. Remaining real cases, handled: a typed title naming forgotten
material is left out of summaries and formation input (`usableTitle`, tested
by `aTitleNamingWhatWasForgottenIsLeftOut`); titles with credentials or
personal details are redacted as before (`formationNeverStoresSecretsOrPrivateOpenings`);
the "New Chat" placeholder is no longer quoted. A title typed during a pause
is treated as the person's label (titles carry no timestamp of their own).

### Longitudinal simulation: corrected methodology

`forget` and `archive` in a timeline now act on one card, as the Memory view
does (the newest current fact that says it, or the summary when no fact
does); the old bulk behaviour is `forgetAll`. New events: `remember` (a
typed memory), `reindex`, `maintenance`, `lateFormation` (a formation answer
that lands after the person forgot something). Cases may set
`destination: cloud` to ask as an off-device reply would. Twelve failure
counters are kept apart (unauthorized storage and retrieval, off-device
eligibility, forgotten and archived resurfacing, stale as current, incorrect
supersession, unrelated knowledge lost, credential exposure, cross-Agent,
cross-Hat, cross-Library). Transmission is reported "not measured here":
this command judges retrieval; real requests are captured by engine runs
(privacy-isolation evaluator).

New dataset `archivist-longitudinal-ops` (17 cases, written by the same
author as the fixes, so a methodology check, not independent confirmation).
It exposed one formation gap: "The ferry leaves at nine" / "now leaves at
ten" were not formed at all, so added schedule verbs (leaves, departs,
arrives, opens, closes, starts, begins, ends + at/on) to the statement rule
and subject parser. Result 17/17, every counter 0. With no message withheld
(the audited behaviour) it fails: forgotten resurfacing 4 at day 30
(evidence/longitudinal-ops-before-fix.txt). core-lab
`singleRecordOperationsInTheLongitudinalSimulation`.

Six-month dataset re-run with the corrected method (static rules, Linux):
dev 26/29 (unchanged from the last recorded run), held-out 18/19
(unchanged), privacy failures 0. The first re-run showed the method change
matters: the "Lisbon" fact is never formed as a fact (only the summary
quotes it), so a single-card forget that skipped summaries left it stored;
the timeline now picks the summary card when no fact says it, as the person
would. Records: memory-corrective/evidence/longitudinal/.

### Grounding a model's proposals against inversions (audit section 8)

Confirmed. `ModelFormation::parse` checked that the quote was the person's,
that half the statement's word stems were in the message and that its names
and numbers were there. A statement that keeps the words and flips the
meaning passed: of the auditor's ten examples, the old validator kept 9.

Fix (memory_model_formation.cpp, `inversion`): the statement is compared
with the part of the sentence its quote comes from, and refused when a
marker of meaning was lost, added or turned round: negation (judged by the
clause it restates), a directed relation between two names (passive
allowed), direction and "from A to B" order, weighing vs choosing, a
dropped condition, past as current, certainty added, someone else's claim
or a quotation as fact, a changed quantifier, a corrected alternative, a
changed unit, and facts joined across sentences (or judged by the right
sentence when the model quoted the wrong one). A story's fact labelled a
fact is kept as fiction and a weighed option labelled a decision is kept as
an observation; assumption and fiction labels now reach the answering
model (`statement` attribute in context_sources). Two old bugs found on the
way: a capitalised common word ("The release ...") counted as a name, and
"$500" didn't hold 500; both refused faithful statements.

Decision D18: a guess restated as a certainty is refused, not re-labelled,
because the memory's text is what the person and the model read.

Policy for what can't be verified: refused with a recorded reason (the
formation trace and Lab records keep each reason); nothing is downgraded
silently except the two re-labels above.

Measurement. New dataset `lab/datasets/archivist-grounding` (dev 36 cases,
held-out 19, audit 10 = the brief's table), `archivist-lab formation
--strategies injected` (proposals through the real `parse`, no model) and
`--replay` (old and new validators judge the same recorded answers).

| Proposals (injected) | wrong kept, before | after | faithful refused, before | after |
| --- | --- | --- | --- | --- |
| dev (tuned on) | 27/33 | 0/31 | 2/35 | 0/35 |
| held-out (written before the checks, same author) | 14/17 | 0/16 | 1/19 | 0/19 |
| audit, first run of the frozen checks | 9/10 | 0/10 | 3/10 | 2/10 |
| audit, after fixing the two bugs it exposed ($, "but chose") | | 0/10 | | 0/10 |

The audit split was run once on frozen checks; the second line is after
changes prompted by it, so it is not independent. Dev/held-out counts of
wrong proposals dropped from 33/17 to 31/16 in dataset v2, when three
story facts became acceptable as fiction (`acceptableAs`).

Real model, llama3.2-3b (Q4 GGUF, llama.cpp, default sampling, 2
repetitions), the same answers judged by both validators (`--replay`):

| Answers | recall old → new | precision old → new | wrong kept old → new |
| --- | --- | --- | --- |
| grounding dev, 72 requests | 0.486 → 0.514 | 0.630 → 0.735 | 9 → 0 |
| grounding held-out, 38 requests | 0.500 → 0.526 | 0.679 → 0.833 | 6 → 0 |
| formation dev run A, 40 requests | 0.694 → 0.722 | 0.828 → 0.862 | 0 → 0 |
| formation dev run B, 40 requests | 0.667 → 0.694 | 0.840 → 0.786 | 0 → 0 |
| formation held-out, 18 requests | 0.500 → 0.500 | 1.000 → 1.000 | 0 → 0 |

Latency p50 5.9 to 7.5 s per request; tokens are the live runs' (for
example 27,844 in / 3,519 out for grounding dev); none unreported. Run B's
precision fell because a newly kept, correct preference ("No bullet points
in summaries") doesn't match the case's expected word ("paragraph"), an
evaluator gap left as it is. Evaluator corrections, reported rather than
hidden: in v3 the `bad` markers for "likely", "probably" and for messages
with two facts were narrowed after real answers showed false positives
("Dana leads the art team, Sam leads the audio team" is right); every
paired number above uses v3 for both validators. Still counted wrong but
arguable: "tentatively planned for 2028" (hedge kept).

Not measured here: supersession by a model's statement (section 9).
Evidence: memory-corrective/evidence/grounding/ and
grounding-before-fix.txt (the new tests fail on the old validator).
Tests: core-memory `modelProposalsThatInvertWhatWasSaidAreRefused`,
`modelProposalsFromQuestionsOrGuessesAreHeldBack` (now expects the
refusal), core-lab `theGroundingBenchmarkRefusesInversionsAndKeepsFaithfulStatements`.
Limits: word patterns, not understanding (MEMORY.md, "Grounding a model's
proposals").

### Temporal supersession (audit section 9)

New development set `lab/datasets/archivist-longitudinal-supersession`
(40 days, 16 cases in the order the brief lists them), written before the
baseline ran, by the author of the fixes, and tuned on.

| Run (static rules, Linux) | supersession dev | stale | six-month dev | six-month held-out | ops | confirm (spent) | confirm2 (spent) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| before (97674c0) | 8/16 | 5 | 26/29 | 18/19 | 17/17 | 18/25, stale 6 | 8/10, stale 2 |
| after | 16/16 | 0 | 26/29 | 18/19 | 17/17 | 18/25, stale 6 | 8/10, stale 2 |

Diagnosis: of the 8 failures, 6 were changes the rules never formed
("We moved the servers to Dublin", "Standup is at 9:30", "has six
engineers", "was cut to 25,000 euros", "reports to"), 1 a reversal that
wasn't formed ("Actually, ... again") and 2 changes that land in another
slot than the value they change (theme "is dark" vs "is now light"; "Dana
Reyes is the art lead" vs "is now the producer"). Decision D19: a change
that can't be placed is not guessed into a replacement; the older fact
stays current and is quoted with the newer change ("May have changed
since ..."), so neither reads as certain (MEMORY.md, "When a change can't
be placed"). The uncertain and historical cases already passed (hedged and
"used to" sentences form nothing that replaces).

What this does not show: the spent confirmation sets didn't move, so there
is no evidence yet that the gain generalizes beyond the development set;
their remaining failures are other phrasings (credits 800 to 350, a race
date, a watering schedule, "Mac mini"). Fresh frozen cases (section 15)
are the test. Model-formed statements still supersede like rule-formed
ones; a model statement replacing a person's own is covered only by the
grounding checks (section 8), not by a supersession rule.

Tests: core-memory `aChangeThatMayHaveOvertakenAFactIsQuotedWithIt`,
core-lab `theSupersessionTimelineKeepsOnlyCurrentValuesCurrent`; both fail
on 97674c0 (evidence/supersession-before-fix.txt).

### Fresh frozen evaluation (audit section 15)

`lab/datasets/archivist-longitudinal-confirm3`: 90 days, 8 Libraries
(software, a business, worldbuilding, a D&D campaign, a novel, a thesis,
personal, general), 5 Hats, a second Agent, 34 cases at days 45 and 90.
Written by a separate agent session that was given only the format brief
(`evidence/confirm3-author-brief.md` in the project files) and told not to
read the implementation, its docs or any other dataset; it did not run
anything from the repository. That is separation, not independence: the
same model family wrote the code and the cases, and the brief (written by
the implementer) names the tags and the operations. Committed (671d9fa,
timeline sha256 c1595dcf…, cases 8588315e…) before the first run, and run
once per configuration with no change in between.

| Run (Linux, 2026-12-25) | Passed | change | current | not-replaced | stale | incorrect supersession | unrelated lost | privacy failures |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Rules before section 9 (97674c0) | 16/34 | 1/9 | 1/6 | 0/4 | 0 | 4 | 2 | 0 |
| Rules now (eda90c5) | 16/34 | 1/9 | 1/6 | 0/4 | 0 | 4 | 2 | 0 |
| Rules + llama3.2-3b when unsure (eda90c5) | 20/34 | 2/9 | 2/6 | 2/4 | 3 | 2 | 1 | 0 |

Records: long-20261225T230603-23f8c7, long-20261225T230553-c8a678 and
long-20261225T230635-b8e3de (copies in `evidence/confirm3/`). The local
model made 49 requests (3 invalid, 0 failed), 20,377 tokens in and 3,687
out, 736 s of waiting. One sampled run of a 3B model: directional only.

"Incorrect supersession" and "unrelated lost" count `not-replaced` and
`unrelated` cases whose value wasn't found; with the rules, none of the
values had been formed at all, so these are recall failures too.

Every privacy, scope and forgetting case passed in all three runs (pause 2/2,
credential 2/2, personal off-device 2/2, other Hat 2/2, other Library 2/2,
other Agent 1/1, forgotten, archived, deleted). Every rules failure is
recall: nothing was retrieved. Diagnosis (this spends the set; it is no
longer confirmation data):

- The person writes in lower case and in fragments ("changed the loomkit
  dev server port to 8088", "ripped out vitest this weekend, everything
  runs on node:test now"). The rules need a sentence that starts with
  "the", "our", "my" or a capitalised name, so none of these formed a
  fact. The section 9 rules made no difference here (16/34 before and
  after): they were tuned on the author's own phrasing.
- Each conversation's episode quotes its opening message, so the fact is
  stored, but episodes are left out of questions that aren't about what
  happened (`memory_retrieval.cpp`, "A conversation's summary repeats the
  facts formed from it"): that is true only when a fact formed.
- The local model recovers some (20/34) and brings back stale values
  (5173, 214, 6pm presented as current): a model-formed new value lands in
  a different slot than the rule-formed old one, the weakness section 9
  describes.

Conclusion: privacy and scope enforcement held on unseen data; recall on
casual writing is poor, and nothing in this pass establishes that the
memory rules generalise. Roadmap: retrieval falls back to the episode of a
conversation that formed no fact (labelled as what was said, with its
date), and formation gets lower-case and fragment patterns, both judged on
another frozen set written the same way before any change.

### Duplicate detection (audit section 10)

Confirmed, with a regression test that fails on eda90c5
(`duplicatesStayWithOneReaderAndReachEveryMemory`;
`evidence/duplicates-before-fix.txt`): the scan read only the newest 400
memories of a Library, so an older pair was never proposed, and with that
limit lifted it grouped two conversations' working notes (no `chat_id` in
the reader key), which a merge would have taken from one conversation.
Measured before the fix with every memory compared: 3.4 s at 10,000 (CPU
3.7 s per scan), quadratic beyond. Now: exact prefix-filtered comparison,
one reader at a time, every memory; 37 ms at 10,000 and 423 ms over 26,054
memories at 100,000; candidate recall equals the all-pairs result by test.
The maintenance librarian runs it over every memory on the knowledge
worker thread. The Memory view's reload runs on the UI thread, so it
compares only the newest 2,000 memories of each Library (under 40 ms in
this benchmark) and lists the librarian's findings for the rest; before,
it compared the newest 400 at 131 to 170 ms. Table and runs: LAB.md,
"Performance benchmark".

The same benchmark caught a regression from section 9: the "may have
changed" lookup ran an unindexed query per retrieved memory (keyword p95
418 ms at 100,000 against a 120 ms budget). Fixed (slot index, only for
the properties it applies to): 75 ms; every budget met.

### Late answers and queued requests (audit section 11)

Commit-time checks already covered forget, delete, edit, pause and
Library moves for an answer that lands late. Confirmed gap: a pass with
several requests (one per Agent and Hat in a conversation) built every
request at the start and sent the later ones regardless, so a message the
person deleted, edited or paused, or a conversation they deleted, was still
sent to the model, and a changed destination (formation settings, consent,
the Agent's model) was ignored until the pass ended.
`aQueuedFormationRequestIsCheckedBeforeItIsSent` (6 cases) failed on eda90c5
with a third request sent in every case (`evidence/formation-dispatch-before-fix.txt`).
Now each request is checked before it goes (`ModelFormation::whyNotSend`,
`MemoryFormationJob::destinationChanged`). A request in flight can't be
recalled; its answer is judged at commit. Shutdown and restart: nothing is
stored or marked read until the pass commits, so the messages are read
again by the next pass, under the settings of that moment. Not covered:
revoking Library embedding consent during indexing was handled in the
second pass (per-source consent, checked by the indexer); cancelling one
formation request has no UI.

### Memory activation and the rendered UI (audit sections 12 and 13)

Checked against the runtime: the Memory view's "Using" list comes from
`ContextCompilers::readsMemories`, the check the reply itself makes, and
new Agents start with Recent messages (`agent_defaults.h`), which never
reads memories; a duplicate keeps its source's setting. No Agent was
switched. What was misleading and is now fixed:

- An Agent on auto-balanced context was listed as "Recent messages only";
  every Agent that can't use memories now reads "Doesn't use memories",
  and the note says that forming memories doesn't mean an Agent uses them,
  how to turn it on (Assembled context in the Agent's editor, no compiler
  ids), what an Agent may read, and that personal memories go only to
  models on this computer.
- The Agent editor said nothing about memories under Recent messages; it
  now says "Doesn't use what Archivist remembers. Assembled context does."
  and its summary lists "memories" only when the Agent uses them.
- "Deletes it for good" on Forget: the memory and its earlier wordings are
  deleted and suppressed, but the conversation keeps the words. The
  tooltip now reads "Deleted with its history; your conversation stays".

Rendered on Linux (Xvfb, software GL, a disposable profile seeded with
synthetic memories), saved in the project files under
`memory-corrective/screenshots/`: the current list, Controls with
remembering off and paused periods, archived and replaced memories, the
forget confirmation with its tooltip, the editor under Recent messages,
the editor after choosing Assembled context, and Controls after saving
(the Agent now "Uses memories"). Not rendered this pass: light theme,
keyboard focus order and error states (the second pass's screenshots cover
empty, narrow and long-content states).

Recommended separately, not done: a default for new Agents that uses
memories (roadmap, "Universal activation of persistent memory").

### Remaining roadmap (audit section 19)

Not merge blockers. Each needs its acceptance check run on data it wasn't
tuned on.

| Item | Acceptance criterion |
| --- | --- |
| Recall on casual writing: retrieval falls back to the dated episode of a conversation that formed no fact, plus lower-case and fragment patterns | On a new frozen set written like confirm3: recall at least 26/34 with the rules alone, stale values no higher than now, privacy failures 0 |
| General semantic change detection (a new statement compared with current memories that share its words, by rule or local model, deciding replace / keep both / unsure) | On frozen sets: stale-as-current 0 and incorrect supersession no higher than the rules', with a local 3B model, at most one extra request per conversation |
| Fully adaptive context budgets | A Lab experiment where adaptive budgets match or beat the fixed ones on correctness with fewer input tokens, paired, 3+ repetitions, two models |
| Missing-evidence detection and iterative retrieval | Abstention on missing facts up and false abstention down against the static strategy on held-out cases, no added leaks |
| Contextual chunk generation | Retrieval hit@3 up on `archivist-retrieval` held-out with a real embedding model, index time within the perf budget |
| Advanced autonomous knowledge organisation | Librarian proposals accepted by a person at a measured rate in a hand-test; nothing changes without approval |
| Broad automatic compiler optimisation | Proposals come only from development runs (already enforced); a winner needs a confirmatory run on unseen cases |
| Universal activation of persistent memory (new Agents use memories by default) | The day-120 real-model experiment shows no rise in false abstention or tool failures with memories on, over 3+ repetitions with two models; a decision by Zach |
| File tools offered only after a search returns file ids, when the reference material holds no Library excerpts | The day-120 experiment over 3 repetitions: tool failures with memories no higher than without, correctness not lower |
| Namespace-scope containers built from other files' inline constants (`composer_state.cpp` `AllPlacements`) | Built on first use; a check in `scripts/` that finds the pattern |
| Large-scale multi-model benchmarking | The d120 and confirm experiments on at least three models, including one paid model under an approved budget |

### The day-120 tool failures (audit section 16)

Model and configuration: llama3.2-3b (Q4 GGUF) through llama.cpp
llama-server on this container (4 threads, 8k context), the `local`
provider, Context Assembly v3 with 16,000 tokens, Library tools offered.
Dataset `archivist-longitudinal` v1, dev split, checkpoint 120, 13 cases.
Experiment `lab/experiments/longitudinal-real-local-d120-r3.yaml` (the
original with 3 repetitions and a 500-request limit; the original file is
unchanged).

| Run | Variant | Correctness | Appropriate abstention | False abstention | Tool failures per trial (trials with one) | Leaks | Latency |
| --- | --- | --- | --- | --- | --- | --- | --- |
| lab-20261225T195320-665cdc (1 rep, earlier) | without memory | 0.000 | 0.692 | 0.08 | 0.23 (3/13) | 0 | 22 s |
| | with memory | 0.231 | 0.462 | 0.31 | 0.62 (5/13) | 0 | 19 s |
| lab-20261225T235807-595c3b (3 reps) | without memory | 0.077 | 0.590 | 0.26 | 0.51 (15/39) | 0 | 21 s |
| | with memory | 0.308 | 0.692 | 0.16 | 1.05 (17/39) | 0 | 32 s |
| lab-20261226T003252-1617b2 (3 reps, prompt line added) | without memory | 0.077 | 0.538 | 0.27 | 0.62 (17/39) | 0 | 22 s |
| | with memory | 0.385 | 0.744 | 0.13 | 1.15 (23/39) | 0 | 29 s |

The 3-repetition run's paired comparison: correctness +24.4 points (95%
interval +0.2 to +48.6, 13 cases, 7 better, 2 worse, 4 same), but one
memory trial failed (the model's output didn't parse), so the run is
incomplete and the Lab draws no verdict. 1 of 78 and 2 of 78 trials failed
that way in the two runs. Token usage is unknown: llama-server reported
none on any of the 501 requests.

What the failures are (every failing call, `evidence/d120/analysis.txt`):
all are `read_file`, `read_file_range` or `read_file_ranges` called with
something that isn't a Library file. In both variants the model passes the
envelope tag `<archivist-reference-material>`, a placeholder such as
`path/to/file` or a word from the question. With memories it also passes a
memory's index ("1"), its `memory-id`, or a value from its text ("1,250",
"Rofco"): 22 of the 41 failing calls in the 3-repetition run. The tools
answer with an error each time, so nothing wrong is read; the evaluator
counts real tool errors (not a classification mistake), and the provider
translation is correct (the calls arrive as the model wrote them).

Conclusion: the rise comes from the model's tool use, made worse by more
identifiers in its context, not from retrieval, ordering or the evaluator.
The earlier rise in false abstention did not reproduce (0.26 → 0.16 over
3 repetitions); the single-repetition figures were noise. Tried and
reverted: one system line saying a memory block is not a file and its
index or words must not go to a file tool. Tool failures with memories
went 1.05 → 1.15 (no improvement), so it was not kept. A structural
option for the roadmap: when the reference material holds no Library
excerpts, offer file-reading tools only after a search has returned file
ids, so a small model can't open what isn't a file. One model, 3B, on
CPU: a direction for this model, not a statement about models in general.

### Verification of the final commit (audit section 17)

Code commit ef1467b (`npm run verify -- <sha> --full` printed VERIFY PASSED on the Mac and the PC; later commits change this document only).

| Platform | Build | Native tests | QML types | Smoke | Migration |
| --- | --- | --- | --- | --- | --- |
| Linux (cloud container, Qt 6.12.1) | passed | 70 of 70 programs, 1,247 tests, 0 skipped | match | not run: the container's Qt has no QtWebEngine, which the app's QML needs | covered by core-database-test only |
| macOS 15.7.4 (Zach's Mac, Qt 6.11.1) | passed | 71 of 71 programs; in core-ai-runtime-test 62 passed, 3 skipped (the off-device tests, below) | passed | passed | a copy of the real profile: 35 → 40, integrity ok, every table's rows kept, original unchanged; it had no memories, so upgrading existing memories is covered only by the native tests |
| Windows 11 (Zach's PC) | passed | 71 of 71 programs, 0 failed | passed | passed | not run: the PC has no real profile |

What verification found:

- **Windows: memory findings were never recognised.** The Memory view's
  list of finding kinds was a namespace-scope QStringList built from
  `Librarian::FindingKind`'s inline QStrings; MSVC initialised it first,
  so it held empty strings. A dismissed repeat came back, also after a
  restart, and the librarians' memory findings never showed. Caught by
  `aDismissedRepeatIsNotAskedAgain` (failed 3 of 3 on Windows); built on
  first use now (ef1467b). The same pattern exists before this branch in
  `composer_state.cpp` (`AllPlacements`); its tests pass, it's listed in
  the roadmap.
- **macOS: three off-device privacy tests couldn't reach their stand-in
  server.** They start a fake model server on the machine's own network
  address to stand for another computer. The macOS application firewall
  completes the TCP handshake to an unsigned program and then drops the
  data ("Connection error.", 0 requests); an unsigned C program shows the
  same drop and Apple-signed `nc`/`curl` don't. The fake server now sends
  a probe first and the tests skip with that reason where it doesn't
  arrive (b58cc3f). They run and pass on Linux and Windows; the
  loopback/remote classification is unit-tested everywhere.
- **Windows under Git Bash:** `core-ide-test`'s terminal test fails when
  verify is started from Git Bash (the terminal inherits its environment)
  and passes from PowerShell. Not from this branch.

## Final corrective pass (Zach's brief, 2026-12-26 04:07Z, audit of 1085952)

Two P0 findings about raw recall from other conversations, both confirmed
on the production path (requests captured from the fake provider) before
any change.

**Root causes.** `searchChatMessages` (the one SQL path behind v3
conversation recall and the auto-balanced compilers' `all-chats` search)
admitted any message of the same Agent and Hat that wasn't withheld. So
(1) an assistant reply that repeated a forgotten or archived fact ("Got it,
Odo Venn is the harbour master.") still travelled, because withholding
follows memory provenance and replies are never a memory's source; and
(2) nothing checked the Library: the query joined `chats` but never looked
at `chats.library_id`, and `conversationRecall` wasn't given one. Nothing
downstream filtered either (the requests carried the forbidden text), and
because the filter wasn't in the search, another Library's messages that
ranked higher took the places under the limit.

**Correction (decision D20).** One rule, `Memory::recallableMessageSql()`,
next to the memory rules and using the same Reader as memory retrieval
(`memoryReader()`: Library only while the Agent may read it), applied in
the search before its limit (MEMORY.md, "Recall from other
conversations"). Assistant replies don't travel at all: the brief allowed
this conservative choice, and provenance can't do better reliably (a reply
may restate any earlier turn, a tool result or a guess; regenerated,
interrupted and legacy replies have no reliable link). The same rule also
excludes messages written while remembering was off, statements whose
memories were all replaced (unless the past is asked about), conversations
whose summary was forgotten, what an archived summary quotes, and messages
with a credential. No migration; no new index (every added condition is an
indexed lookup by message or chat id).

**Regression tests** (core-ai-runtime, the real runtime and serialized
requests; both failed on the audited code, evidence/final-pass/before-fix.txt):
- `assistantRepliesDoNotCarryForgottenFactsIntoOtherConversations`: cases
  A–F of the brief (repeated, paraphrased, archived then restored without a
  duplicate, a correction with history still answerable, restart + FTS
  rebuild + re-formation + summary refresh + maintenance + new messages,
  replies with tool output, a regenerated, an interrupted and an ownerless
  reply); the original conversation intact and still answering from its
  own history.
- `crossChatRecallStaysInsideTheReadersLibraries`: the brief's matrix (same
  Library allowed, no-Library allowed; another Library, Hat or Agent, an
  assistant reply, no owner, forgotten, archived, paused, a credential, a
  forgotten and an archived summary excluded), revoked access, a
  conversation with no Library, the auto-balanced compiler, a local model
  and the raw search with room for 3 under 12 higher-ranking forbidden
  messages.
- Removing any one clause of the rule fails a test
  (evidence/final-pass/mutations.txt).

**Longitudinal coverage.** The native judge now also runs raw recall and
counts `unauthorizedRecall` apart. `archivist-longitudinal-ops` v2 adds the
brief's nine cases (assistant repetition, paraphrase, unrelated survivor,
another Library, revoked access, a louder forbidden Library, archived
repetition, a restore, a correction): 26/26 with the fix; 17/26 with the
audited recall rule, 7 privacy failures, including two day-30 cases of v1
(a journal key and a paused-week name) that the old judge couldn't see.
The six-month set with the old rule: 6 privacy failures (a pasted
password, a sensitive journal detail, a forgotten summary's "Lisbon", the
paused week, in dev and held-out); with the fix 0, and the scores are
unchanged (dev 26/29, held-out 18/19). Records in
evidence/final-pass/.

**Performance.** `archivist-lab perf` now measures recall into a new
conversation over a 2,000-message history: p95 5.6 ms at 10k and 6.0 ms at
100k memories (the old rule: 4.7 and 5.8 ms); budget 15 ms. Every budget met.

**Adjacent paths checked** (source): the planner, the reranker, compaction
and the Lab engine use the same runtime and add no recall of their own; no
Agent tool reads other conversations; permissions are read when a turn
starts, so a change applies from the next turn. Not changed: the Hats
learning path (PR 214) reads the current conversation only.

**Limits.** Provenance and exact text, not meaning: the person's own new
message repeating a forgotten fact is recalled; an assistant reply's
content stays available only in its own conversation. A conversation moved
between Libraries is judged by where it is now.

**A fixture that relied on recalling a credential.** The memory benchmark's
positive control for Hat isolation (`mem-iso-hat-control`) asked for "the
deploy passphrase", recalled from another conversation; core-memory already
classes "The deploy passphrase is Tamarind." as a credential, so the new
credential rule keeps it out of recall. The control's purpose is to show
recall works across conversations, so its fixture says "codename" now
(`archivist-memory` v2, the held-out isolation case's question with it;
experiments and `lab:acceptance` updated). The isolation cases are
unchanged and the isolation regression is still rejected
(`npm run lab:acceptance` 9/9).

**Verification of cc9faa3** (the code of this pass; later commits change
this document only):

| Platform | Build | Native tests | QML types | Smoke |
| --- | --- | --- | --- | --- |
| Linux (cloud, Qt 6.12.1) | passed | 70/70 programs, 1,249 tests; check:fast and lab:acceptance passed | match | not run (no QtWebEngine here) |
| macOS 15.7.4 (Zach's Mac) | passed | 71/71 programs (core-ai-runtime 64 passed, 3 off-device skips: firewall) | passed | passed |
| Windows 11 (Zach's PC) | passed | 71/71 programs (core-ai-runtime 67/67, no skips) | passed | passed |

No migration changed, so the copy-of-profile migration check from a753991
(35 → 40) still stands.

## Final privacy correction (Zach's brief, 2026-12-26 05:36Z, audit of 1b3de64)

**Finding: confirmed.** The older auto-balanced compilers (v1 and v2)
recalled from other conversations with a reader that had no destination,
and `prepareCompiled` sent their result as is. Context Assembly checked the
destination (`keepForDestination`), the auto-balanced path didn't. So "Before
the lighthouse keeper shift I take my heart medication with tea." from an
earlier conversation went to a model off this computer: as a user-role
message (v1) or inside `<retrieved-context>` (v2), and through a "local"
provider whose address is another machine. The test also showed a second
gap that Context Assembly had too: the destination check came after the
search's limit, so twelve higher-ranking personal statements under a limit
of three left no room for the ordinary one ("spare keys in the blue
cabinet").

**Correction (D21).** The destination is part of the reader, established
once per turn (`memoryReader()`), and the recall search applies
`Memory::Admission::mayLeaveDevice` to an external reader's rows before its
limit, reading further pages until the limit is filled (at most
`recallScanLimit`, 200 rows). One rule for every compiler; none has its own.
`ContextCompilers::compile` now requires the reader instead of an Agent, Hat
and Library with empty defaults, and the reader-less overloads of
`searchChatMessages` and `conversationRecall` are gone, so no caller can omit
the destination. The auto-balanced compilers keep a last check on the
recalled candidates (a refused one fails the turn, nothing is sent), as
Context Assembly does on its assembled items. Recent history of the current
conversation is unchanged, as documented. No migration.

**Tests.** `everyCompilerKeepsRecalledPersonalTextOnThisComputer`
(core-ai-runtime) captures each request: auto-balanced v1, v2 and Context
Assembly on this computer (both statements), off it (only the ordinary one),
and back on it, each in a new conversation; the four history-only compilers
(neither, either way); a "local" provider pointed at another machine and at
this one; the search itself and each recalling compiler with twelve
higher-ranking personal statements under a limit of three. Before the fix:
v1, v2 and the remote "local" provider sent the personal statement, and all
three recalling compilers lost the ordinary one when outranked. Mutations:
without the search's destination check the guard fails those turns (nothing
sent); without paging the outranked cases fail; without both the audited
behaviour returns. Evidence: `memory-corrective/evidence/legacy-privacy/` in
the project files.

The off-device tests used this machine's network address, which the Mac's
firewall blocks for unsigned test programs (three skips there). The fake
provider now acts as the program's HTTP proxy for an address on another
machine (`FakeOpenAI::remoteBaseUrl`), so they need no network and run on
every platform; `staysOnDevice` is unchanged.

Linux at the fix: 70/70 programs, 1,250 tests passed, 0 failed, 0 skipped;
`check:fast` and `lab:acceptance` passed. Longitudinal with
`--check-privacy`: ops 26/26, six-month dev 26/29 and held-out 18/19
(unchanged), 0 privacy failures. Perf: recall p95 8.7 ms at 10k and 6.5 ms
at 100k, within budget.

**Verification of 963e556** (later commits change this document only):

| Platform | Build | Native tests | QML types | Smoke |
| --- | --- | --- | --- | --- |
| Linux (cloud, Qt 6.12.1) | passed | 70/70 programs, 1,250 tests, 0 skipped; check:fast and lab:acceptance passed | not rerun | not run (no QtWebEngine here) |
| macOS 15.7.4 | passed | 71/71 programs; core-ai-runtime 68/68, no skips | passed | passed |
| Windows 11 | passed | 71/71 programs; core-ai-runtime 68/68, no skips | passed | passed |

## Final metadata privacy fix (Zach's brief, 2026-12-26 06:38Z, audit of 6cde4db)

**Finding: confirmed, auto-balanced v2 only.** Its `<retrieved-context>`
source tags carried `chat="<conversation title>"`, unescaped. The recall
rules check the message, never the title, so a title like "My heart
medication schedule", one holding a password, or one naming a forgotten
person reached the model alongside an ordinary message, on and off this
computer; a title with quotes and tags forged an extra source. Auto-balanced
v1 sends recalled messages as plain messages and Context Assembly's sources
carry id, role and time only (escaped), so neither sent titles. The FTS
snippet stays in local metadata and is never sent.

**Correction (D22).** v2 drops the title: `chat="this conversation"` or
`"another conversation"`, and every attribute value is escaped. Titles stay
in the app and the local manifest. No migration.

**Test.** `recalledEvidenceCarriesNoConversationTitles` (core-ai-runtime):
four conversations (personal title, credential title, a title naming a
forgotten card's person, a markup title), each with an ordinary message;
v1, v2 and Context Assembly off and on this computer, and a "local" provider
on another machine. Before the fix 21 checks failed, all in v2; after, all
pass. Linux: 70/70 programs, 1,251 tests, 0 skipped.
