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

Phase: audit done, baseline in progress.

## Milestones

- [x] Audit the existing stack (see "Audit").
- [ ] M1 Baseline: build lab in cloud, run existing experiments, preserve results.
- [ ] M1 Expanded corpus: new continuity dataset (dev + held-out).
- [ ] M4 Memory store (migration 36), scopes, kinds, provenance, supersession.
- [ ] M4 Memory retrieval into Context Assembly (Kind::Memory), scope enforcement.
- [ ] M4 Extraction from completed conversations (deterministic + optional model).
- [ ] M2 Compiler strategies: static / assisted / adaptive behind one contract.
- [ ] M3 Retrieval: local embedding provider, contextual chunk text, reranking.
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

## Benchmarks

(filled in as runs complete)

## Experiments and hypotheses

(filled in as runs complete)

## Failed approaches

(none yet)

## Known-good commits

- `b24bd3a` main at sprint start.

## Outstanding bugs

(none yet)
