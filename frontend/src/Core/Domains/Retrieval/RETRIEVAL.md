# Semantic retrieval

Embeddings, background indexing and hybrid search for Library text. This is
shared infrastructure: Library chunks were the first source; Living Wiki
claims (`wiki-claim`) and pages (`wiki-page`) now ride the same tables,
indexer and vector store, and memories will too.

Semantic indexing is **opt-in per Library** because Library text is sent to
OpenAI. Keyword search (SQLite FTS5) never depends on it: without consent, an
API key or a network connection, retrieval is exactly what it was.

## Modules

| File | Layer | Owns |
| --- | --- | --- |
| `embedding_config.h` | Contract | `EmbeddingConfig` (model, dimensions, input version), source types and scopes |
| `vector_codec.{h,cpp}` | Storage format | Float32 little-endian BLOBs, normalization, dot product |
| `embedding_client.{h,cpp}` | Provider | `EmbeddingClient` interface; `OpenAIEmbeddingClient` (POST `/v1/embeddings` on the existing OpenAI connection) |
| `embedding_index.{h,cpp}` | Repository | Every SQL statement: vectors, sources, consent, jobs, usage, status |
| `vector_store.{h,cpp}` | Search backend | `VectorStore` interface; `ExactVectorStore` (bounded exact scan) |
| `embedding_indexer.{h,cpp}` | Scheduling | `EmbeddingIndexer`: the persistent job queue, batching, retries, budgets |
| `library_retrieval.{h,cpp}` | Keyword search | `LibraryRetrieval`: FTS5 over Library chunks with subject-aware reranking, and index repair |
| `hybrid_retrieval.{h,cpp}` | Ranking | `HybridPolicy`, exact-term detection, reciprocal rank fusion, `searchLibrary()` |
| `semantic_index_service.{h,cpp}` | App boundary | The "ArchivistEmbeddings" thread and the `SemanticIndex` QML singleton |

Dependency direction:

```
QML SemanticIndexStrip ──► SemanticIndexService ──► EmbeddingIndexer ──► EmbeddingClient (OpenAI)
                                                          │
ai_runtime ──► ContextSources::hybridLibraryEvidence ──► hybrid_retrieval ──► LibraryRetrieval (FTS5)
       │                                                  │
       └──► OpenAIEmbeddingClient (query)                 └──► VectorStore ──► embedding_index ──► SQLite
```

Nothing in this folder depends on the UI, the AI runtime or Context Assembly.
Context Assembly depends on it through one adapter in `context_sources`.

### Boundaries

- **Keyword and hybrid search include nothing from AI.** `LibraryRetrieval`
  lived in `Domains/AI/` until M1 10c, which made `hybrid_retrieval` (and
  Context) include AI only to reach plain SQLite search. It now lives here;
  the AI tools (`ai_tools_read`, `chat_evidence`) call it like any other
  caller. `scripts/test-retrieval-boundary.mjs` keeps it that way.
- **The one remaining AI include is the OpenAI connection.**
  `embedding_client.h` and `semantic_index_service.cpp` read
  `AIProvider::OpenAIConfig` (API key, base URL) so embeddings use the same
  account as chat. Moving that config into its own domain would break the
  AI ↔ Retrieval include loop, but it would also split provider settings that
  are edited and stored together, so it is left for the provider redesign
  after M1.

## Storage (migration 22)

```
embedding_vectors           content_hash + model + dimensions + input_version → vector BLOB
embedding_sources           (source_type, source_id) → scope, content_hash, citation metadata
semantic_library_settings   library_id → enabled, consented_at, paused
semantic_source_consents    library_id + source class (files|wiki|memories) + destination → consented_at
embedding_jobs              one row per indexing run; at most one active per scope
embedding_usage             tokens and requests per UTC day
```

- **Content-addressed cache.** A vector belongs to a content hash and an
  `EmbeddingConfig`, never to a chunk. Library chunks already carry the
  SHA-256 of their text, so a moved, renamed or re-chunked chunk with the same
  text finds its vector and costs nothing. Identical text in two files is
  embedded once.
- **Sources** point a source (`library-chunk` + chunk id) at a hash and keep
  what a citation needs: scope (Library id), parent (file id), locator
  (relative path) and line range. Search reads the live chunk for the current
  path and text; the stored locator is for sources without a table of their
  own (future Wiki pages, memories).
- **Recalculation.** Changing `model`, `dimensions` or `inputVersion` (bump it
  when the text sent for a hash changes) makes every source pending again and
  garbage collection drops the old vectors.
- **Cleanup.** A trigger deletes a chunk's source row with the chunk. The
  indexer also removes sources whose file became unavailable or whose
  document is no longer indexed, then deletes vectors nothing points at.
  Disabling a Library deletes all its sources, then the unreferenced vectors.
- Vectors are stored at unit length, so cosine similarity is a dot product.
- Semantic vectors carry no confidence, feedback or authority. Ranking
  systems that decide what is trustworthy belong next to retrieval, not in
  these tables.

## Indexing

`EmbeddingIndexer` runs on its own thread with its own connection and network
manager. Requests are asynchronous, so the thread's event loop stays free and
neither the UI nor chat streams wait on it.

The queue is the database. A job row says what is happening; the work left is
always "indexed chunks of available files without a current source row and
vector", recomputed from the tables. That makes every control simple:

| Event | Effect |
| --- | --- |
| Enable | Records consent, queues a job |
| Scan finished, file saved, every 90 s | `sync()`: drop stale sources, GC, queue a job if anything is pending |
| Pause | Drops the request in flight; job `paused` (reason `user`) |
| Resume | Clears any pause or failure; job `queued` |
| Cancel | Drops the request; job `cancelled`; Library paused until Resume |
| Disable | Cancels, forgets sources, GC |
| Restart | `running` jobs go back to `queued` and continue where the tables say |

Each step reuses cached vectors for a page of pending chunks without any
request, then sends one request with up to `batchSize` distinct texts and
`maxBatchTokens` estimated tokens. When it returns, vectors and source rows are
written in one short transaction, and only for chunks whose hash is still the
one that was sent.

Safeguards (`IndexerPolicy`, filled from Background settings by
`policyFromSettings`):

| Setting | Default | Effect |
| --- | --- | --- |
| `batchSize` | 64 | inputs per request (Settings > Background) |
| `maxBatchTokens` | 60,000 | estimated tokens per request |
| `maxConcurrentRequests` | 2 | across Libraries, at most one per Library (Settings > Background) |
| `minRequestIntervalMs` | 250 | between request starts |
| `maxAttempts` | 6 | consecutive malformed replies before `failed` |
| backoff | 2 s doubling to 15 min | honors `retry-after`; offline, 429 and 5xx wait, never fail |
| `yieldToChat` | on | no new request starts while a chat streams |

There are no token budgets in the indexer any more. Money is the limit: before
each request the indexer reserves its estimated cost (estimated tokens ×
model price × 1.25) in the spending ledger
(`Spending/spending_ledger.h`), and commits the provider's reported usage
when it returns, or releases the reservation when nothing was sent. The
reservation is refused, and the job waits, when it would pass the Library's
allowance for its phase (initial or monthly maintenance) or the profile's
daily or monthly limit. Prices come from `Spending/spending_pricing.cpp`;
local providers are free. A model with no known price is refused unless the
person set an unpriced token limit. Estimates are not bills: the ledger
shows estimated, reserved and committed amounts separately.

A job's `lifecycle` (in `EmbeddingIndex::status`) is one of `queued`,
`running`, `waiting-provider` (offline, rate limited, server errors; retries
by itself), `waiting-budget` (allowance or limit reached; resumes when the
month or day turns or the person approves more), `waiting-authorization`
(cloud embeddings not approved for this Library), `waiting-credentials`
(no key or a refused key; resumes when the key changes), `paused` (by the
person; never resumed automatically), `failed`, `completed`. `failed` is kept
for a broken configuration or repeated malformed replies.

One bad input no longer stops a job. When the provider refuses a batch as
too large or invalid, the indexer splits it to find the inputs it refuses,
records them in `embedding_input_failures` and goes on with the rest. An
input refused five times is quarantined until its text changes; Background
Activity shows the count and "Retry skipped passages". Chunks longer than
the model's `maxInputTokens` (8,000 for OpenAI models) are shortened before
sending.

Keyword search rows (`library_chunk_search`, FTS5) are linked to their
chunk by `library_chunks.search_rowid` (migration 45). The triggers delete
by rowid: the `chunk_id` column is UNINDEXED, so deleting by it read the
whole index once per chunk, which held the write lock for over a minute in a
large profile.

## Hybrid search

`searchLibrary(database, libraryId, query, queryVector, policy, limit)`:

1. Keyword candidates from the existing FTS5 search (`LibraryRetrieval`,
   unchanged, including its subject-aware reranking).
2. Semantic candidates from the `VectorStore`, scoped to this Library only,
   above `minSimilarity`.
3. Exact terms from the query (file names, identifiers with inner capitals or
   underscores, `A::b` names, backticked text), matched case-sensitively.
4. Weighted reciprocal rank fusion:
   `score = lexicalWeight/(k + lexicalRank) + semanticWeight/(k + semanticRank)`,
   plus `exactMatchBoost` for an exact file name (half for an identifier).
   The boost is far larger than any RRF score, so exact matches lead.
5. Ties break on keyword rank, then chunk id: same inputs, same order.

Without a query vector (semantic off, not indexed, offline, embedding failed)
the result is keyword search with the same shape.

### Policy

`HybridPolicy::fromConfig` reads the Agent's Context Assembly v3 config. All
optional; no settings UI yet.

| Config key | Range | Default | Meaning |
| --- | --- | --- | --- |
| `semanticRetrieval` | `auto` \| `off` | `auto` | `off` never embeds the query |
| `lexicalWeight` | 0–100 (%) | 100 | keyword signal weight |
| `semanticWeight` | 0–100 (%) | 100 | semantic signal weight; 0 turns semantic off |
| `semanticMinSimilarity` | 0–100 (%) | 20 | cosine floor for semantic candidates |

`rrfK` (60), candidate limits (24 each), `exactMatchBoost` (1.0) and
`maxScannedVectors` (200,000) are fields of `HybridPolicy` with defaults.

### Exact search first, measured

`ExactVectorStore` streams the Library's vectors from SQLite and keeps the best
`limit` in a bounded heap: memory is one row plus the results, time grows with
the Library. `maxScannedVectors` bounds the worst case and the result reports
truncation. Measured in `core-retrieval-test` (`exactScanLatency`, Release,
1536 dimensions, warm page cache, Linux container):

| Vectors | Data read | Best of 3 | Peak RSS of the test |
| --- | --- | --- | --- |
| 5,000 | 29 MB | 25 ms | ~23 MB |
| 20,000 | 117 MB | 96 ms | ~23 MB |
| 50,000 | 293 MB | 230 ms | ~23 MB |

Roughly 5 ms per thousand chunks. A Library of a few thousand chunks searches
well inside a chat turn's budget; past ~50k chunks, or when Libraries are
searched together, an ANN index or a SQLite vector extension behind
`VectorStore` is the next step. `ARCHIVIST_VECTOR_BENCH_COUNT` sets the size
for a local measurement. Every search also reports `vectorsScanned`,
`bytesScanned`, `lexicalMs`, `vectorMs` and `totalMs`, which the runtime
stores in the Context Inspector manifest (`manifest.retrieval`) and the
Observatory span `retrieval.hybrid-search`.

## Context Assembly v3

- `ChatRunJob::embedQueryThenPrepare` runs before `prepare()`. Only for the
  `context-assembly:3` compiler, a Chat with a Library, `semanticRetrieval`
  not `off`, and a Library that opted in and has vectors. It embeds the user's
  message with an 8 s timeout. Failure of any kind leaves a context warning
  ("Semantic Library search was unavailable (…), so keyword search was used.")
  and the turn continues with keyword search.
- `prepareAssembly` calls `ContextSources::hybridLibraryEvidence` when a query
  vector exists, else `libraryEvidence` as before. Both produce
  `SearchCandidate`s of kind `LibraryEvidence` with source type
  `library-chunk` and the chunk id, so de-duplication, attachment coverage,
  `AccessScope`, budgeting, trust (always untrusted, quoted reference
  material) and citations are unchanged. `producer` says who found it:
  `library-file-fts`, `library-semantic` or `library-hybrid`; `reason` names
  the signals and ranks.
- Legacy compilers (v1/v2) never embed and never see hybrid results.

## Wiki sources

A Library that opted in to semantic indexing also indexes its Living Wiki:
every active page (title and body) and every claim that still stands
(not retracted, not stale), scoped to the Library. `pendingLibrarySources`
returns chunks first, then Wiki sources; their content hash is the SHA-256 of
the embedded text, so an unchanged claim is never re-embedded, and
`removeStaleLibrarySources` drops sources whose claim or page stopped being
searchable or changed. Deleting a page or claim deletes its source row by
trigger. `KnowledgeRetrieval::search` fuses FTS5 and these vectors the same
way as Library search. See `Core/Domains/Knowledge/KNOWLEDGE.md`.

## Memory sources

Memories formed in a Library's conversations ride along with its index the
same way (source type `memory`, scope the Library): current and replaced
ones, never rejected or archived. Their content hash is Memory's own
normalized hash, so a restated memory reuses its vector. Who may read a
memory is still decided by Memory's scope rules at search time; the vector
only finds it. Forgetting a memory deletes its source row by trigger. See
`Core/Domains/Memory/MEMORY.md`.

## Consent per source and destination

Enabling a Library's index records consent for its files and wiki at the
current destination (migration 38, `semantic_source_consents`). Memories need
their own consent ("Include…" in the index strip, `setMemoryConsent`).
Consent belongs to a destination: `openai`, `local` (a loopback model) or
`provider@host` for any other server, so pointing the embedder somewhere else
never carries consent along; the strip says where text goes
(`destinationLabel`). A model on this computer (`staysOnDevice`) needs no
extra consent beyond enabling the index, and it is the only destination that
embeds memories marked personal. Withdrawing consent removes that class's
sources at the next sync, and garbage collection drops their vectors. A local
embedding provider needs no OpenAI key.

## Local embeddings

`ARCHIVIST_EMBEDDING_PROVIDER=local` makes vectors on an OpenAI-compatible
`/v1/embeddings` server on this machine (`ARCHIVIST_LOCAL_EMBEDDING_URL`,
else the local model server's URL), with `ARCHIVIST_EMBEDDING_MODEL`
(default `nomic-embed-text-v1.5`) and `ARCHIVIST_EMBEDDING_DIMENSIONS`
(default 768). Nothing leaves the machine and no key is needed. The model
name and dimensions are the vectors' identity, so switching provider or
model re-indexes and old vectors are never compared with new ones. The
request omits `dimensions` (only OpenAI shortens vectors) and the reply check
still requires the configured size. Tried with llama.cpp's `llama-server
--embeddings` serving nomic-embed-text-v1.5 (768 dimensions).

## Choosing the embedding model

Settings > Search stores the choice in the profile (`user_profile`
settings `embedding`: provider `openai` or `local`, the server's URL, model
and dimensions; `embedding_settings.h`). `CoreRuntime::start` applies it
before the indexing thread starts, so a change takes effect on the next
start: the indexer and every stored vector carry the model they were made
with, and switching mid-run would mix two models' vectors in one search. The
page says when a restart is pending. The `ARCHIVIST_EMBEDDING_*` variables
still win when set (the Lab and tests rely on them), and the page says that
too. A server on another host is its own destination (`local@<host>`), so
consent given for this computer never covers it.

### Per-model preprocessing

Some models are trained to tell documents from questions by a prefix
(`applyPreprocessing`): nomic-embed-text gets `search_document: ` and
`search_query: `, e5 gets `passage: ` and `query: `, and bge and mxbai get
their query instruction. The indexer embeds `embeddingInput(config, text,
Document)` and chat-time queries use `Query`. A prefixed model starts at
input version 2, so vectors made before the prefix are never compared with
vectors made with it; the Library re-indexes once.

Measured (Lab retrieval benchmark, 32 queries, nomic-embed-text-v1.5 on
llama.cpp, Dec 25 2026): prefixes made no measurable difference on this set
(hit@3 0.969 both ways; hit@1 0.938 with, 0.969 without, one query apart).
They stay because they are the model's documented use, not because this run
showed a gain; the benchmark keeps measuring both.

### Keyword, semantic and hybrid, measured

Same run, with the runtime's handling of documents kept for history:

| mode | hit@3 | hit@1 | MRR | paraphrased questions hit@3 |
| --- | --- | --- | --- | --- |
| keyword | 0.813 | 0.750 | 0.781 | 0.714 |
| semantic | 0.969 | 0.969 | 0.977 | 0.952 |
| hybrid (default policy) | 0.969 | 0.906 | 0.945 | 0.952 |

Semantic search finds what keyword search misses when the question shares no
words with the file. Hybrid matches semantic at three results but is behind
at the first one: in two queries a keyword-only distractor ("order" in a
breakfast note for "what decides the order tasks run in") ties the semantic
first hit under reciprocal rank fusion and wins the tie on keyword rank.
Hybrid stays the default because exact names and identifiers (which this
set barely tests) need keyword search; the fusion weights were not tuned
on these 32 queries, which have no held-out split yet.

## Adding a source type

1. Pick a `SourceType` and a scope (`library` with the Library id, or a new
   scope such as a user id for personal memories).
2. Write `EmbeddingIndex::SourceText` rows for the source with its content
   hash; vectors are shared with every other source of the same text.
3. Add a pending query like `pendingLibraryChunks` (or generalize it) so the
   indexer picks the source up, and a cleanup rule for deleted sources.
4. Search with `defaultVectorStore().search()` using that source type and
   scope, and return `SearchCandidate`s of the reserved `WikiKnowledge` or
   `Memory` kinds from a `context_sources` function.

No new embedding subsystem, table or thread is needed.

## Tests

`tests/core_retrieval_test.cpp` (mock embeddings, no network): codec, exact
terms, fusion and policy, the OpenAI client against a local HTTP stand-in
(request shape, out-of-order answers, 401, 429 with retry-after, wrong
dimensions, offline, no key), opt-in and persistence, cache reuse across
identical content, moves and FTS rebuilds, incremental re-indexing,
deletion and garbage collection, configuration changes, Library isolation,
hybrid ranking with exact-match preservation, cancellation, pause, restart
recovery, retries, failures, spending limits, the Context Assembly v3 fit, the
service thread, and the scan-latency measurement.

`tests/core_ai_runtime_test.cpp` covers the runtime: v3 embeds the question
and sends a chunk found only semantically, an embeddings outage falls back to
keyword search with a warning, and saved compilers and `semanticRetrieval:
off` never embed.
