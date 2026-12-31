# Library preparation

A Library prepares itself after it is registered, so a person can browse,
search, read and discuss it at once and gets better answers as background
work finishes. `Preparation::PreparationService` drives it on its own thread
(`ArchivistPreparation`) and with its own database connection. It runs no
matter which Library, chat or layout is open.

## Stages

Each Library goes through the stages in order. Each one is usable before the
next starts.

| Stage | What happens | Usable after it |
| --- | --- | --- |
| Catalog | `LibraryFiles::scan(..., {.index = false})`: files, folders, availability, exclusions, symlinks, unsupported types. No text is read. | The Explorer tree, opening files |
| Keyword index | `LibraryFiles::indexPending` in steps of `keywordFilesPerStep` files (100). Only new, changed or moved files; a file that failed is not retried until it changes. | Keyword search, chat retrieval |
| Assessment | Files, text files, chunks, characters, token range, the embedding and librarian cost range for the first pass. | The estimate in Background Activity |
| Semantic index | Turned on once under the cloud approval policy; `EmbeddingIndexer` does the work (see [RETRIEVAL.md](../Retrieval/RETRIEVAL.md#indexing)). | Hybrid search |
| Initial librarian pass | A bounded plan: maintenance, research on `clamp(round(sqrt(text files) / 2), 3, 10)` subjects, verification. Each step is a librarian run with trigger `preparation`. | Wiki pages and proposals to review |
| Maintenance | Catalog every 10 minutes and on every save or scan; changes flow through the same stages. | |

The Library is "prepared" (`initial_completed_at`) once the keyword index is
complete, the semantic index has reported `completed` (or isn't covered by
the policy) and the librarian pass has finished or isn't allowed. From then
on spending counts as maintenance.

The worker does one unit of work per tick, round-robin across Libraries,
the selected Library first. While a chat streams (`setInteractiveBusy`) it
yields: no keyword step, no new embedding request, no librarian job starts.

## Persistence

`library_preparation` (migration 44) holds each stage's timestamp, the
assessment, `paused`, the origin and the last error. `librarian_initial_passes`
holds the plan and how far it got. Everything resumes after a restart from
these rows and from the index tables themselves; nothing already done is
done again.

Libraries that existed before migration 44 have origin `existing`. Their
keyword index, embeddings and librarian work are kept, and preparation
starts no cloud work for them unless the person approved cloud work for
"all Libraries", so content that was never authorised is not sent
anywhere. Libraries registered later have origin `new`.

## Policy and spending

Settings live in `background_settings` (`Spending/background_settings.h`):

| Setting | Default | |
| --- | --- | --- |
| `automatic` | on | prepare new Libraries without asking |
| `cloudApproved`, `cloudEmbeddings`, `cloudLibrarian` | off | the reusable approval to send Library text to the cloud provider |
| `cloudScope` | `new` | `new`: Libraries added after the approval; `all`: every Library |
| `initialEmbeddingsUsd`, `initialLibrarianUsd` | $0.25, $0.75 | per Library, first pass (about $1 together) |
| `maintenanceEmbeddingsUsd`, `maintenanceLibrarianUsd` | $0.10, $0.50 | per Library, per month |
| `profileDailyUsd`, `profileMonthlyUsd` | $1, $5 | everything together |
| `unpricedTokenLimit` | 0 | tokens allowed for a model without a known price; 0 refuses it |
| `embeddingConcurrency`, `embeddingBatch` | 2, 64 | |
| `yieldToChat` | on | |

The approval records its destination (the provider), scope and limits. It
is withdrawn in one click. Local providers need no approval and cost
nothing.

Every paid request reserves its estimated cost in `spending_ledger` first
(`SpendingLedger::reserve`, a single `BEGIN IMMEDIATE` transaction, so two
threads can never both take the last of an allowance), then commits the
provider's reported usage, or the estimate when the provider reported none,
or releases the reservation when nothing was sent. Interrupted reservations
are settled at start-up. "Approve $0.50 more" adds a grant
(`spending_grants`) to the Library's phase.

Librarian calls in a `preparation` run skip the per-run and per-day call
caps and are limited by the ledger instead (`LibrarianPolicy::reserveModelCall`).

## States

`PreparationService::library(id)` reports a `status` per Library:

| Status | Meaning | Recovers |
| --- | --- | --- |
| `queued`, `preparing`, `running` | working | |
| `waiting-provider` | offline, rate limited, server errors | by itself |
| `waiting-budget` | allowance or profile limit reached | next day or month, or "Approve more" |
| `needs-approval` | cloud work not approved for this Library | when approved |
| `waiting-credentials` | no key, or the key was refused | when the key changes |
| `paused` | paused by the person | only by Resume, never by itself |
| `failed` | broken configuration or repeated malformed replies | Retry |
| `completed` | prepared | |

`attention` lists only what the person has to act on; `needs-approval` is
offered once, in the Background Activity banner, not flagged as a problem.

## UI

- `qml/App/BackgroundActivity/BackgroundActivityDialog.qml`: Activity (one
  card per Library with stages, progress, spending and actions), Review (the
  pending Wiki proposals of every Library in one list) and Settings.
- The status bar's right end: a quiet indicator ("Preparing 2 Libraries",
  "1 Library needs you").
- The Explorer's readiness line under the Library name, with Details and the
  existing semantic index and Wiki strips behind its chevron.

## Observatory and diagnostics

`LiveEvents` area `preparation`: markers `started`, `keyword-complete`,
`semantic-enabled`, `initial-complete`, `paused`, `resumed`, `cancelled`,
`settings-saved`; spans `catalog` and `keyword-step`.

`npm run diagnose:preparation` reads the database read-only and writes a
report without Library names, paths, file names or text
(`runtime/logs/preparation-diagnostic.txt`). Pass `-- --db <file>` for a copy.

## Code and tests

| File | |
| --- | --- |
| `preparation_store.{h,cpp}` | rows, assessment, policy decision, the initial librarian plan |
| `preparation_service.{h,cpp}` | the worker, the QML singleton `Preparation`, hooks to the semantic index and Wiki |
| `../Spending/` | pricing, Background settings, the ledger |
| `frontend/tests/core_preparation_test.cpp` | the journeys: new Library, approval, a person's choice, pause across restart, yielding to chat, incremental changes, bounded librarian pass, reservations, concurrency, a 2,000-file Library |
| `frontend/tests/core_library_files_test.cpp` | catalog first, then keyword steps |
| `frontend/tests/core_database_test.cpp` | a populated v43 profile through migration 44 |
| `scripts/test-diagnose-preparation.mjs` | the report leaks no names, paths or text |
