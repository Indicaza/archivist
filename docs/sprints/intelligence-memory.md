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

Phase: memory, strategies and historical-document handling built and measured
(dev split). Next: UI (memory inspector, strategy picker), local embeddings for
memories, Wiki aliases and supersession, librarian curation, held-out
confirmation, Mac verification.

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
- [ ] M3 Retrieval: local embedding provider for memories, contextual chunk text, reranking.
- [ ] M5 Wiki: supersession and bounded relation expansion.
- [ ] M6 Librarians: memory curation and index maintenance.
- [ ] M7 Experiments: candidates vs baseline (dev), confirm on held-out.
- [ ] UI: memory inspector, compiler strategy, why-retrieved.
- [ ] Final: integration, tests, docs, Mac verification, unified PR.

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

Run ids: memory-baseline lab-20261225T045201-26a413, evidence lab-20261225T045210-f1a3f2,
mem-v1 lab-20261225T050634-e6c085, cont-v2 lab-20261225T053747-73f7d4 (labroot2),
real lab-20261225T051613-7b7ae6, real v2 lab-20261225T054248-566155. Experiment files: `lab/experiments/memory-v1.yaml`, `continuity-v2.yaml`,
`continuity-real-local.yaml`, `continuity-real-local-v2.yaml` (the real ones
need a local OpenAI-compatible server at `ARCHIVIST_LOCAL_AI_URL`).

## Experiments and hypotheses

- H1 memory answers cross-conversation questions: supported (mock and real).
- H2 setting aside historical documents removes outdated facts: supported on
  mock (exclusion 0 → 1). Real-model run real-continuity-v2 in progress.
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

## Outstanding bugs

- llama-server's streamed replies carry no usage, so real-model runs show 0
  input/output tokens (context estimate is still recorded).
