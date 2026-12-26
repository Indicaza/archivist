# Context Assembly v3

Decides what a model sees for one turn: which instructions, conversation,
attached files, Library excerpts and recalled messages, within one budget for
the whole provider request. Agents opt in by choosing the
`context-assembly` v3 Context Compiler (Agent editor → Context). Saved Agents
keep their compiler; nothing is migrated.

## Modules

| File | Layer | Owns |
| --- | --- | --- |
| `context_contracts.{h,cpp}` | Contracts | `Kind`, `Trust`, `EvidenceRef`, `SearchCandidate`, `ContextItem`, `AccessScope`, `Policy`, `ContextRequest`, omission reasons |
| `token_estimator.h` | Contract | `TokenEstimator` interface, `CharacterEstimator` (chars ÷ 4, the estimate every compiler has used) |
| `budget_ledger.{h,cpp}` | Accounting | `BudgetLedger`: output reserve, named reserves, per-kind usage, caps, over-budget flag |
| `context_assembler.{h,cpp}` | Selection | `assemble()` → `CompiledContext`, `admitToolResult()`, `policyFromConfig()`, the manifest |
| `context_sources.{h,cpp}` | Database adapters | stored messages, attachments, Library FTS and Chat recall → items and candidates |

Dependency direction:

```
ai_runtime.cpp ──► context_sources ──► ChatRepository, LibraryFiles, LibraryRetrieval, chat-message FTS, Retrieval (hybrid)
       │                 │
       └──────────► context_assembler ──► budget_ledger, token_estimator, context_contracts
```

The assembler has no database, provider, UI or run state. It takes a
`ContextRequest` and returns provider-agnostic messages (`role`, `content`)
plus a full record of what was included and why the rest was not.

## Contracts

- **`ContextRequest`**: one turn: instructions (final system text), serialized
  tool definitions, the current request, pre-built items (history,
  attachments), `SearchCandidate`s from any retriever, items a source already
  dropped (`preOmitted`), the `AccessScope` and the `Policy`.
- **`ContextItem`**: one unit that may be sent. Stable `id`, `kind`, `trust`,
  `priority`, `order` within its kind, `dedupeKey`, `coveredByKey`, and an
  `EvidenceRef`.
- **`EvidenceRef`**: provenance. Source type and id, Library, file, path, line
  range, Chat, who produced it (`chat-history`, `library-file-fts`,
  `attachment`, `chat-message-fts`). `key()` is the identity used to
  de-duplicate; `label()` is the citation.
- **`SearchCandidate`**: what a retriever returns: kind, content, score,
  reason, `EvidenceRef`. Retrievers never budget.
- **`BudgetLedger`**: total = output reserve + named reserves (tool results)
  + input. Required content is charged unconditionally; optional content goes
  through `tryCharge`, which refuses on the kind's cap (`category-budget`) or
  the input limit (`total-budget`).
- **`CompiledContext`**: messages, every `Outcome` (included or omitted with a
  reason), the ledger, warnings. `manifest()` keeps every field the Context
  Inspector already reads and adds `assembly {version, estimator, ledger,
  items[]}`.

## Kinds and trust

| Kind | Trust | Sent as |
| --- | --- | --- |
| instructions, tool-definitions | authoritative | provider system text / tools field |
| current-request | user-intent | last `user` message |
| conversation-history | user-intent or model-output | `user` / `assistant` messages, oldest first |
| attachment, library-evidence, conversation-recall, wiki-knowledge | untrusted | one `user` message wrapped in `<archivist-reference-material>`, before the current request |
| memory | untrusted | reserved; same envelope once produced |
| tool-result | untrusted | the provider's tool-output channel |

Trust comes from the kind, never from the source: a source cannot mark its
own content authoritative, and a stored `system` message in Chat history is
sent as a quoted `user` note. Quoted content cannot close the envelope or open
a new `<source>`. Instructions tell the model the envelope is quoted data.

## Selection

1. Charge instructions, tool definitions and the current request. They are
   never dropped; if they alone exceed the input limit the ledger reports
   `overBudget` and a warning says so.
2. Hold back `toolResultTokens` when tools are offered.
3. Turn candidates into items, ranked within their kind by score, then by
   `EvidenceRef.key()` so equal scores order the same way every run.
4. Sort all optional items by priority, kind, order, id. The newest
   `historyFloorMessages` messages get `historyFloorPriority` (85).
5. For each item, in order: empty → `empty`; outside `AccessScope` →
   `out-of-scope`; same `dedupeKey` or same normalized text as something
   included → `duplicate`; an included attachment of the same file →
   `covered-by-attachment`; history older than a message that did not fit →
   `older-than-omitted`; kind item limit → `item-limit`; per-file excerpt
   limit → `per-file-limit`; then the ledger.

Default policy (all in the v3 config, all optional except the two budgets):

| Kind | Cap (tokens) | Priority |
| --- | --- | --- |
| attachment | 8000 (4000 per file) | 90 |
| library-evidence | 6000, 8 items, 3 per file | 70 |
| conversation-history | whatever is left | 60 (newest 2: 85) |
| conversation-recall | 1500, current Chat (`recallScope: all-chats`: other conversations the reader may read, Memory/MEMORY.md "Recall from other conversations") | 40 |
| wiki-knowledge | 2000 (`wikiTokens`), 6 items (`maxWikiItems`) | 50 (`wikiPriority`) |
| tool results | 6000 reserve | — |

## Runtime integration

`ChatRunJob::prepare` routes on the Agent's compiler: v1/v2 compilers go
through `prepareCompiled` (unchanged), `context-assembly:3` through
`prepareAssembly`. Tool selection (`planTools`) depends on how many Library
excerpts reach the model, and tool definitions are part of the budget, so
`prepareAssembly` plans, assembles, and re-plans until the count settles (at
most three passes). During the tool loop each result is passed through
`admitToolResult`, which draws from the tool-result reserve and replaces an
oversized result with a JSON notice plus as much of the output as fits. The
final ledger, including tool output, is stored with the context run.

Run events, Observatory steps, streaming, cancellation, tool permissions and
edit proposals are shared with the older path. So is privacy: both paths
read with the turn's `Memory::Reader` (`memoryReader()`, which also records
whether the reply is generated off this computer), and recall from other
conversations is the same search for both (Memory/MEMORY.md "Where memories
may go"). Choosing a compiler never changes what may leave the device.

## The person's preferences

Before either compiler path runs, `ChatRunJob::prepare` calls
`UserContext::prepare` for the conversation's Hat. Its authored text is
appended to the instructions after the Agent's own; approved learned notes go
in one quoted user-role message just before the current request. Both paths
record the result under `userContext` in the manifest. See
[Hats and user intelligence](../UserIntelligence/USER_INTELLIGENCE.md).

## Hybrid Library retrieval

When the Chat's Library opted in to semantic indexing and the Agent's config
does not set `semanticRetrieval: "off"`, the runtime embeds the user's
message before `prepareAssembly` and Library evidence comes from
`ContextSources::hybridLibraryEvidence` (FTS5 + vectors, reciprocal rank
fusion, exact matches first) instead of `libraryEvidence`. Candidates keep the
same kind, source type and chunk ids, so nothing below changes; `producer` is
`library-semantic` or `library-hybrid` for vector hits, and the manifest gains
`retrieval {mode, timings, counts, policy}`. Any embedding failure falls back
to keyword search with a context warning. See
`Core/Domains/Retrieval/RETRIEVAL.md`.

## Wiki knowledge

When the Chat has a Library, `wikiTokens > 0` and `wikiRetrieval` is not
`off`, `prepareAssembly` also asks `ContextSources::wikiKnowledge` for the
Library's Living Wiki (FTS5, plus vectors when the question was embedded).
Candidates are kind `wiki-knowledge`, source type `wiki-claim` or
`wiki-page`, and never carry a Library file id, so they cannot count as
evidence for a file or cover an attachment. Their `<source>` block says what
they are: `kind="wiki-knowledge"`, the virtual `wiki-page` path, the claim
type, verification status, confidence, freshness, and the `original-sources`
(Library paths and lines) the claim rests on. Library evidence keeps the
higher priority (70 vs 50), so when the budget is tight the originals win.
Retracted and stale claims and inactive pages are never sent. The manifest
gains `wikiRetrieval` diagnostics. See `Core/Domains/Knowledge/KNOWLEDGE.md`.

## Persistent memory

Unless the config says `memoryRetrieval: "off"`, `prepareAssembly` asks
`ContextSources::memories` for what the Agent remembers under the
conversation's Hat (`Core/Domains/Memory/MEMORY.md`). Candidates are kind
`memory`, source type `memory`, producer `memory-fts` or `memory-hybrid`;
their `<source>` block carries `memory-kind`, `origin`, `scope`, `status`,
`review`, `valid-from` and `valid-until`. A memory formed only from messages
this conversation already sends is dropped. Config: `memoryTokens`,
`maxMemoryItems`, `memoryPriority`, `memoryMinCoverage` (0-100),
`memoryHistory` (`auto` | `always` | `never`).

**Compaction without forgetting.** After assembly, if conversation messages
were left out, the memories formed from them (and from none of the included
ones) are added with producer `memory-compaction` and the context is
assembled once more. The manifest's `memoryRetrieval` records the counts and
an `items` list (excerpt, kind, origin, why, status, reason) for the Context
Inspector. Each memory that reached the model counts one use.

## Historical documents

A Library document in an archive-like folder (`archive/`, `old/`,
`deprecated/`, `obsolete/`, `superseded/`, `outdated/`) or whose first lines
say it is outdated, superseded, deprecated or replaced is *historical*
(`LibraryRetrieval::isHistoricalDocument`). With `historicalDocuments: auto`
(the default) keyword search leaves historical documents out **before**
ranking whenever a current document matches, so an archived copy cannot
crowd out the one in use; they appear in the Inspector as omitted with
reason `historical`. They stay in when the request asks about the past (or
the assisted plan says so), when nothing current matches, and with
`historicalDocuments: include` (the pre-sprint behaviour). Kept historical
excerpts carry `document-status="historical"`.

## Strategies

The v3 config's `strategy` chooses how retrieval is planned
(`Context/context_planner.h`). All three share the contracts, sources,
assembler and budget.

| Strategy | What it does | Cost |
| --- | --- | --- |
| `static` (default) | the request as written is the query | none |
| `assisted` | one bounded call to the Agent's own model first: up to 3 standalone queries (pronouns resolved, parts split), which sources matter, whether the past is asked about | one request, 300 output tokens, 20 s timeout |
| `adaptive` | static, and assisted only when deterministic signals say so: a short request that refers back, several questions or a dependency question, or a question static retrieval found nothing for | a probe search; a request only when it escalates |

The planner sees the request and the last four turns as quoted data and must
return JSON. `parsePlan` validates it (at most 3 queries of 160 characters,
duplicates and control characters removed). A plan can only add queries and
narrow sources: it never adds instructions, changes the access scope, Hats,
permissions or the budget. Any failure (no connection, timeout, malformed
reply) falls back to static and says why in the manifest's `strategy`
(`{strategy, escalated, reasons, plan, fallback}`), which the Context
Inspector shows. Measured with a 3B local model, `assisted` added 3.6 s to the
first token without raising correctness (`docs/sprints/intelligence-memory.md`),
so `static` stays the default.

The planner can be another model than the reply's: `plannerProvider`
(`same`, the default, `local` or `openai`) and `plannerModel` (an identifier,
validated). A paid planner needs the Agent's "Use paid models" permission like
the reply. The manifest's `strategy.planner` records the provider, the model
and `plannerContractVersion` (bump it when the planner's input or output
changes).

## Reranking

Retrievers score on their own scales, so after retrieval and before assembly
`Context::Rerank::apply` (`context_rerank.h`) scores every Library, Wiki and
persistent-memory candidate against the request (and the planner's queries)
on one 0–1 scale. The v3 config's `reranker` chooses who scores:

| `reranker` | Scores by | Cost |
| --- | --- | --- |
| `deterministic` (default) | share of the request's content words covered, plus a shared phrase | none |
| `local` | a cross-encoder on this computer (`rerankerModel`, llama.cpp `/v1/rerank` at `ARCHIVIST_LOCAL_RERANK_URL`, else the local AI server); the deterministic checks still apply | one local request, 4 s at most; any failure falls back to deterministic and says so |
| `off` | nothing (the first sprint's behaviour; Lab baselines pin it) | none |

Then, with the reason in the manifest's `rerank.items` and as an omission:

- `low-relevance`: below 30% of the best score (and always below 0.08). Word
  coverage can't refute a match found by meaning or by a deliberate hop, so
  semantic, hybrid, linked and compaction candidates are never dropped for it.
- `near-duplicate`: word trigrams overlap 80% or more with a better-scoring
  candidate (a memory restating a document, two copies of a chunk).
- `other-context`: tied to a setting the request doesn't name ("at the
  farmers market stall" for "in the shop"), while another candidate about
  the same subject names no setting. Nothing is ranked by kind: a document
  tied to another setting yields to a neutral memory just the same.

The order within a kind follows the reranked score; priorities between kinds
are unchanged.

Measured: on ct-price-now a real cross-encoder (qwen3-reranker 0.6B) scores
the market-stall memory 0.99988 and the price list 0.99975. It can't see that
the memory is about another setting; the deterministic setting check is what
leaves it out. The reranker URL is an environment setting only (no settings
screen yet).

## Adding a retriever (semantic search, Wiki, memory)

1. Add a function to `context_sources` that returns `SearchCandidate`s with a
   full `EvidenceRef` (stable `sourceType` + `sourceId`, Library id when it has
   one, `producer`).
2. Use an existing kind or the reserved `WikiKnowledge` / `Memory` kinds, and
   give the kind a `KindPolicy` (cap, priority, item limit) in
   `policyFromConfig` and the v3 config schema.
3. Read with the turn's reader (`memoryReader()`), so Agent, Hat, Library
   and destination rules apply inside the search, before any limit, and mark
   device-only candidates so `keepForDestination` and the last check see
   them.
4. Append the candidates to `ContextRequest::candidates` in
   `prepareAssembly`. Ranking against everything else, de-duplication across
   retrievers, budgeting, rendering and the manifest need no change.

## Future integration points

- **Tokenizers**: implement `TokenEstimator` for a model and pass it to
  `assemble()` and `admitToolResult()`.
- **Access control**: `AccessScope` filters by Library today (the Chat's
  Library plus its attachments' Libraries). The identity engine will fill it
  per user and Agent.
- **Multi-agent work**: a `ContextRequest` is plain data, so an orchestrator
  can build one per agent with its own policy and scope.

## Tests

`tests/core_context_assembly_test.cpp` covers budgeting and priorities,
determinism, history contiguity, de-duplication, limits, trust boundaries,
provenance, access scope, tool-result admission, a replaceable estimator,
compatibility with the saved compilers, and the database sources.
`tests/core_ai_runtime_test.cpp` covers the runtime path end to end: legacy
shape unchanged, v3 request shape and manifest, tool-result budgeting, and
streaming with cancellation.
