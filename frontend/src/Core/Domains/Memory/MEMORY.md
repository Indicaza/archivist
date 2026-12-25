# Memory

What Archivist remembers from conversations, so a later conversation (or a
long one that no longer fits) can use it. Core domain `Memory`; plain Qt,
SQLite through `CoreDatabase`. Migration 36 adds the tables.

```text
memory_formation   person's messages → rules → NewMemory   (after each reply)
memory_store       remember / supersede / correct / archive / forget / history
memory_retrieval   FTS5 (+ vectors) over readable memories → Hits
Context sources    Hits → Kind::Memory candidates            (Context domain)
App store          MemoryInspectorStore (QML "Memories")     (Hat editor)
```

Memory includes UserIntelligence only. It never includes Retrieval, AI,
Context or Chats: deletion propagates through SQL triggers and the vector
dot product is local, so no include loop forms.

## Records

`memories` holds one row per memory:

| Field | Meaning |
| --- | --- |
| `kind` | `semantic` (a fact), `procedural` (a rule or procedure), `episodic` (one summary per conversation and owner), `working` (a plan for this conversation) |
| `scope` | `agent` (one Agent under one Hat), `hat`, `user`, `library`, `shared` |
| `origin` | `person` (the person said it), `observed`, `inferred`, `summary`. Kept apart; an inferred memory ranks lower |
| `status` | `active`, `superseded` (kept for history, with `valid_until` and `superseded_by`), `archived` (set aside, never used) |
| `review_status` | `unreviewed`, `approved`, `rejected` (never reaches a model) |
| `valid_from`, `valid_until` | when it held |
| `importance`, `confidence` | from the rule that formed it; a correction raises confidence |
| `revision`, `previous_id` | corrections form a chain |
| `sources_json` + `memory_sources` | the messages (or chat, run, person-edit) it came from |
| `retention`, `expires_at` | `normal`, `pinned`, `expiring` |
| `access_count`, `last_accessed_at` | how often it reached a model |

`memory_search` is an FTS5 index kept by triggers. Deleting a message or a
chat deletes the memories formed only from it; deleting a memory removes its
search row and vector source and puts back anything it had superseded.

## Formation (deterministic)

`formFromChat` runs after each settled reply when "Remember from
conversations" is on (`user_profile.settings_json.memoryEnabled`, default on).
It reads the conversation's unread messages (`messages.memory_read_at`),
groups them by Agent and Hat, and runs sentence rules over **the person's own
messages only**: explicit ("remember that", "for the record"), procedures
("from now on", "always", "never"), decisions ("we decided"), changes
("is now", "renamed to"), plans (working memory for this conversation) and
plain statements ("the X is Y"). Questions and hedged sentences are skipped.
Nothing the model said becomes a memory: an AI's assertion is not verified
truth because it was remembered. Credentials and sensitive traits are never
stored.

The subject is normalized (articles, possessives, "current/new/old" dropped,
text before the last clause break removed), so "Big news: after the refit,
the party's ship is now called the Heron" has the subject `party ship` and
supersedes "The party's ship is called the Swift Gull". Supersession is by
subject, scope, owner and kind, ordered by `valid_from`, so a memory formed
out of order never replaces a newer one. The same content in the same scope
merges sources and never raises confidence by repetition.

## Retrieval

`Memory::search` binds a `Reader {agentId, hatId, libraryId, chatId}` and
reads only what that reader may (`readableSql()`, the same rule as
`readable()`; a test checks they agree for every combination). Chat recall
never crosses Hats, and neither do memories. Scoring:
`relevance × origin weight + subject named + importance + confidence +
recency`; superseded memories count only when the request asks about the
past (`asksAboutThePast`) or the compiler says `memoryHistory: always`.
Episodic summaries are searched only when the request asks about episodes.
With a query vector, memories embedded with the Library (see
`Retrieval/RETRIEVAL.md`) are found by meaning too.

In Context Assembly memories are `Kind::Memory` candidates (priority 75, 400
tokens, 8 items) rendered as quoted reference material with
`memory-kind`, `origin`, `scope`, `status`, `review`, `valid-from` and
`valid-until` attributes, never instructions. A memory formed from a message
the conversation already sends is skipped. When older messages don't fit,
`formedFrom` brings back the memories formed from them (compaction without
forgetting).

## Curation

The Maintenance librarian (see [LIBRARIAN.md](../Knowledge/LIBRARIAN.md))
calls `Memory::duplicates` on each pass: current, non-episodic memories of
the Library with the same kind and reader whose words overlap by 80% or more.
It records a `duplicate-memory` finding and changes nothing. Supersession by
subject stays the only automatic change, and it happens when a memory is
formed, not later.

## The person's controls

The Hat editor's **Remembered** section (`qml/App/Hats/HatMemories.qml`)
lists current, replaced and set-aside memories with where each came from.
**Correct** writes a new revision with origin `person` and keeps the old one
in history; **Set aside** archives; **Forget** deletes it and everything
derived. The Context Inspector lists the memories a reply used and why.

## Tests

`tests/core_memory_test.cpp` (store, supersession, corrections, deletion
triggers, scope rules, formation rules, credentials, embeddings) and
`tests/core_ai_runtime_test.cpp` (retrieval in a turn, compaction rescue,
inspector manifest, use counts). Benchmarks: `lab/datasets/archivist-memory`
and `lab/datasets/archivist-continuity`.
