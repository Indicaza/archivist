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
| Keyword index | `LibraryFiles::indexPending` in steps of `keywordFilesPerStep` files (100). Only new, changed or moved files; a file that failed is not retried until it changes. The supported text files are picked in SQL, so a catalog of photos costs nothing per step. | Keyword search, chat retrieval |
| Assessment | Files, text files, chunks, characters, token range, the embedding and librarian cost range for the first pass. | The estimate in Background Activity |
| Semantic index | Turned on once under the cloud approval policy; `EmbeddingIndexer` does the work (see [RETRIEVAL.md](../Retrieval/RETRIEVAL.md#indexing)). | Hybrid search |
| Initial librarian pass | A bounded plan: maintenance, research on `clamp(round(sqrt(text files) / 2), 3, 10)` subjects, verification. Each step is a librarian run with trigger `preparation`. | Wiki pages and proposals to review |
| Maintenance | Catalog every 10 minutes and on every save or scan; changes flow through the same stages. | |

The Library is "prepared" (`initial_completed_at`) once the keyword index is
complete, the semantic index has reported `completed` (or isn't covered by
the policy) and the librarian pass has finished or isn't allowed. From then
on spending counts as maintenance.

Archived Libraries are not prepared or listed (the scanner refuses them);
a restored one carries on where it stopped.

When the service couldn't start, `LibraryStore` scans index files
themselves (`setBackgroundIndexing(false)`), so keyword search keeps
working without it.

The worker does one unit of work per tick, round-robin across Libraries,
the selected Library first. While a chat streams (`setInteractiveBusy`) it
yields: no keyword step, no new embedding request, no librarian job starts.

## Persistence

`library_preparation` (migration 44) holds each stage's timestamp, the
assessment, `paused`, the origin and the folder walk's last error.
Migration 46 adds `keyword_error` (keyword indexing stopped), and
`cloud_embeddings_destination` and `cloud_librarian`: what preparation
turned on because the cloud approval covered the Library. `librarian_initial_passes`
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

### Withdrawing or narrowing the approval

`saveSettings` calls `withdrawUncovered` in the same transaction that saves
the settings. For every Library whose recorded grant the new settings no
longer cover, it revokes the file and Wiki consent for that destination,
turns its semantic index off (the running job is cancelled), revokes
librarian consent, cancels the pass's run and any other running librarian
run, and leaves the pass waiting with reason `approval`. The indexer and
`LibrarianPolicy::admitModelCall` check consent before every request, so
nothing queued, in flight or resumed after a restart is sent afterwards.
Consent a person gave a Library themselves is never recorded as a grant and
is kept. Migration 46 records grants made before it existed; a librarian
consent from that time is treated as the approval's and taken back too.

Migration 46 recorded grants only while the approval was on, so consent
preparation gave under an approval withdrawn or narrowed before the upgrade
looked like a person's. Migration 47 decides by time. Files consent given
from a minute before to an hour after `policy_applied_at`, and librarian
consent given within a minute of the initial pass, is the approval's;
consent from before the Library's preparation row existed, or well apart
from it, is a person's and is kept (and no longer recorded as a grant).
It then takes back, as withdrawing does, whatever the current approval
doesn't cover. Local destinations are untouched.

### Granting

Automatic grants are decided inside the transaction that writes them, from
the stored settings, never from a worker's copy
(`grantEmbeddingsIfCovered`, `grantLibrariansIfCovered`). The semantic
index's enable runs later on its own thread, so preparation passes an
authorizer (`semanticGrantAllowed`) that `EmbeddingIndexer::enable` calls in
its consent transaction; a withdrawal saved in between makes it refuse.

Approving again re-stamps `cloudApprovedAt`. With scope `new`, a Library
added before the new approval stays off; choose "Every Library" to resume
it.

Every paid request reserves its estimated cost in `spending_ledger` first
(`SpendingLedger::reserve`, a single `BEGIN IMMEDIATE` transaction, so two
threads can never both take the last of an allowance), then commits the
provider's reported usage, or the estimate when the provider reported none,
or releases the reservation when nothing was sent. Interrupted reservations
are settled at start-up, by the semantic index and the Wiki runner alike. "Approve $0.50 more" adds a grant
(`spending_grants`) to the Library's phase.

Librarian calls in a `preparation` run skip the per-run and per-day call
and token caps and are limited by the ledger instead
(`LibrarianPolicy::reserveModelCall`).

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

Each stage has its own status too. Keyword search is `partial` when some
text files couldn't be read (the rest are searchable; the stage says how
many) and `failed` when indexing stopped (`keyword_error`): the Library is
then not `searchable` and its headline never says "Ready". Retry clears it.

The librarian pass counts a step done only when its run completed with no
failed job (a topic with no evidence in the Library is an answer, not a
failure). Otherwise the pass waits, with the stage's status:

| Wait reason | Stage status | Recovers |
| --- | --- | --- |
| `authorization` | `needs-authorization` | "Approve more" |
| `budget` | `waiting-budget` | the next day or month |
| `approval` | `needs-approval` | approval (see above) |
| `credential` | `needs-credential` | checked again every 10 minutes, or Retry |
| `retry` | `waiting-retry` | after 10 minutes; a failed step gets one automatic retry |
| `failed` | `failed` | Retry |

Passes an earlier version marked complete although a step's research failed
are reopened at start (`reopenMiscountedPasses`).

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
`settings-saved`, `cloud-withdrawn`, `librarian-waiting`,
`librarian-reopened`; spans `catalog` and `keyword-step`.

`npm run diagnose:preparation` reads the database read-only and writes a
report without Library names, paths, file names or text
(`runtime/logs/preparation-diagnostic.txt`). Pass `-- --db <file>` for a copy.

## Code and tests

| File | |
| --- | --- |
| `preparation_store.{h,cpp}` | rows, assessment, policy decision, the initial librarian plan |
| `preparation_service.{h,cpp}` | the worker, the QML singleton `Preparation`, hooks to the semantic index and Wiki |
| `../Spending/` | pricing, Background settings, the ledger |
| `frontend/tests/core_preparation_test.cpp` | the journeys: new Library, approval, withdrawal and narrowing, a person's choice, pause across restart, yielding to chat, incremental changes, bounded librarian pass, truthful step and keyword states, archived Libraries, reservations, concurrency, a 2,000-file Library |
| `frontend/tests/core_library_files_test.cpp` | catalog first, then keyword steps |
| `frontend/tests/core_database_test.cpp` | a populated v43 profile through migrations 44 and 45, a populated v45 profile through 46, v45 and v46 profiles through 47 (approved, withdrawn, narrowed, librarians off, local) |
| `scripts/test-diagnose-preparation.mjs` | the report leaks no names, paths or text |
