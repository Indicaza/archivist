# Automatic knowledge pipeline: sprint record

Branch `claude/knowledge-pipeline`, December 31 2026, off `main` at 54f10a2. Design and rules: [Preparation](../../frontend/src/Core/Domains/Preparation/PREPARATION.md); embedding changes: [Retrieval](../../frontend/src/Core/Domains/Retrieval/RETRIEVAL.md#indexing).

## What was wrong on main

Reproduced before any change, with a fake provider:

- Resuming a job paused for its token budget paused it again at once, because the job kept its `tokens_used`.
- One oversized input (a long single line, such as a minified or data file) failed its whole batch and then the job. Nothing after it was embedded and every retry repeated it. A local llama-server answered 500 "input too large", which retried and then failed; OpenAI's 400 failed at once.
- The cost shown was a hardcoded $0.02 per million tokens; budgets were hardcoded token counts; a catalog scan also read and indexed every text file before the tree could show it.

## What changed

- Migration 44: `background_settings`, `spending_grants`, `spending_ledger`, `spending_phases`, `library_preparation`, `embedding_input_failures`, `librarian_initial_passes`, and trigger `preparation` for librarian runs. Existing Libraries get origin `existing`, keep all their work, and get no new cloud work without approval for "all Libraries".
- Spending domain: list prices, Background settings, and a ledger that reserves before every paid request and commits reported usage afterwards.
- Embeddings: no hardcoded budgets; money limits through the ledger; refused inputs isolated and quarantined instead of failing the job; offline, rate limits and server errors wait instead of failing; a changed key resumes a job paused for credentials; inputs shortened to the model's limit.
- Preparation domain: catalog first, keyword index in steps, assessment, policy, a bounded first librarian pass, maintenance; persisted and resumable; yields to chat.
- UI: Background Activity (activity, review, settings), a status bar indicator and a readiness line in the Explorer.
- `npm run diagnose:preparation`: redacted, read-only report.

## Evidence (Linux container, Qt 6.12, Debug)

- `ctest -j6 --timeout 300`: 79 of 79 passed, no skips.
- New or changed suites: core-preparation-test 12 passed, core-retrieval-test 24, core-library-files-test 7, core-database-test 29, core-knowledge-test 18, core-librarian-test 16, library-updates-test 8.
- `npm run check:fast`: passed (includes the migration baseline, layer imports, QML services and the diagnostic's own test).
- The budget-resume and oversized-input failures were reproduced on main before the fix (evidence kept with the sprint files); the test for preparation being marked complete before semantic indexing reported failed with its fix reverted.
- Performance (core-preparation-test `largeLibrariesStayResponsive`, 2,000 files): catalog 66 ms, keyword index in 20 steps, slowest step 52 ms, assessment 26 ms.
- The real app ran in the container on temporary profiles with a local embedding mock; screenshots are attached to the pull request.

## Limits

- Paid paths (OpenAI embeddings and librarian calls) are verified only with fake providers; no paid request was made.
- The librarian's first pass was not run against a real model in the app.
- macOS and Windows: awaiting OS verification.
- Amounts are estimates from list prices, not bills.

## Crash on a large Library, December 31 evening

Zach's build aborted with "database is locked · BEGIN IMMEDIATE" after opening the Library dropdown on a Library rooted at a large folder.

- Cause: a scan wrote every file in one transaction, so with tens of thousands of files it held the write lock long enough for other connections to give up after 5 s. The error then escaped an event handler and ended the app. Lock errors during keyword indexing also marked files "failed" for good, and a crash mid-scan left the scan "running" so later scans were refused.
- Fixes: a scan writes only new and changed files, in batches of 1,000 with a short pause between them (a rescan of an unchanged Library writes no file rows; another writer's longest wait during a first scan of 30,000 files was 18 ms idle on Linux and 1.4 s on a heavily loaded Mac, never a refusal). Background connections wait up to 30 s for the lock. `GuardedApplication` catches an exception that escapes any event handler, logs it as "[Crash guard]" and keeps running. A lock error never marks a file failed, and files an earlier build marked failed that way are indexed again. Scans left running are closed at start-up and after 30 minutes.
- Tests: `guarded-application-test` (aborts without the guard), `core-library-files-test` `aLockedDatabaseNeverMarksFilesFailed`, `aScanCutOffByACrashDoesNotBlockTheNext` and `aLargeScanLetsOtherWritersIn`. Each failed with its fix reverted. In the real app a 150,000-file Library under repeated 7-second external locks kept running.

## Adding Libraries stopped working, December 31 night

On a copy of Zach's 1.2 GB profile (64,817 files, 119,688 chunks, 14 Libraries), run headless on his Mac with the new lock log, Preparation's keyword indexing held the write lock for 246 of 300 seconds; one transaction held it for 79 s. Every other writer timed out, adding a Library included.

- Cause: `library_chunk_search` (FTS5) has `chunk_id UNINDEXED`, and the chunk triggers deleted `WHERE chunk_id = old.id`, which reads the whole index once per deleted chunk. Re-indexing a file with many chunks was quadratic. The bug predates this branch; background preparation re-indexing every Library made it constant.
- Fix: migration 45 records each chunk's search rowid (`search_rowid`) and the triggers delete by rowid. Deleting 2,000 of 42,000 chunks: 12,188 ms before, 9 ms after (`replacingAFilesChunksDoesNotReadTheWholeIndex`). The assessment, which reads every chunk, no longer runs inside a transaction.
- `[Core] Held the write lock for N ms` in frontend.log names any transaction over 1 s.
- Rerun of 31b5d90 on a fresh copy of the same profile (Mac, headless, 300 s): migration 45 took one 26.5 s transaction at first launch; after it, no transaction held the lock for over 1 s, and every chunk had its search row (124,492 of 124,492).

Walking the add-Library and project flow in the app then found three more faults, each fixed with a check that fails without the fix:

- The project picker showed the first project while none was open (a ComboBox moves to its first entry when its model changes, and the Binding on `currentIndex` doesn't undo that). With no project open, a Library selected earlier still filled the sidebar, so neither the add-Library button nor "Open a folder" was reachable. The pickers now re-sync, and a Library shows only inside an open project (`scripts/test-explorer-open-folder.mjs`).
- A newly added Library showed "No cataloged files yet" until restart: the project reloaded the file list while the new Library's first scan ran, and that reload replaced the scan's result with the empty catalog. A reload during a scan of the same Library now waits for the scan (`aRefreshDuringAScanKeepsTheScannedFiles`).
- The New Project dialog's folder and Agent checkboxes used the Basic style (white boxes, dark labels on the dark Theme). They now use Theme colours.

## Audit of 83c845b, January 1

Each finding was reproduced or confirmed in the code before it was fixed, and each fix has a test that fails with the fix reverted.

- Withdrawing the cloud approval (critical): consent that preparation had given under the approval stayed, so queued and resumed embedding and librarian work kept going. Migration 46 records what the approval turned on (`cloud_embeddings_destination`, `cloud_librarian`); withdrawing or narrowing it takes exactly that back in the same transaction, cancels the running work, and leaves a person's own choices alone (`withdrawingApprovalTakesBackWhatItGranted`, `narrowingTheApprovalWithdrawsOnlyWhatItNoLongerCovers`).
- Keyword failures: a failed index was stored as the folder walk's error, and a Library still read "Ready · keyword search". Keyword errors have their own column; the stage is `partial` or `failed`, and a failed Library is not `searchable` (`failedKeywordIndexingIsNeverReportedReady`).
- Librarian steps: a run counts as completed when any job did, so a research run whose investigations all failed counted as a done step. On a real profile every pass read "3 of 3" with no key and no calls. A step is done only when its run completed with no failed job; a missing key waits as `needs-credential`; a failed step gets one automatic retry, then waits for Retry; passes an earlier version miscounted are reopened at start (`aFailedOrSkippedResearchStepIsNotCountedDone`). Checking this in the app also found that a pass that started waiting was never published, so it showed "Running" (`aPassThatStartsWaitingIsShownWaiting`).
- Scans without preparation: scans never indexed, even when preparation failed to start. `LibraryStore` indexes itself unless preparation runs (`withoutPreparationAScanIndexesItself`).
- Catalog reads: every keyword step and idle check read the whole catalog into C++. The supported text files are now selected in SQL. 4 steps and 20 idle checks over 60,000 catalogued files: 16,333 ms before, 1,174 ms after (`keywordIndexingFiltersTheCatalogInSql`).
- Archived Libraries were listed and shown as failed folder walks. They are left out until restored (`archivedLibrariesAreLeftOutUntilRestored`).
- Escaped exceptions: an exception from a Wiki or librarian job step reached the crash guard and left the runner holding the job, so no job ran again until restart. Job steps now contain it and retry or fail the job (`anEscapedExceptionRetriesTheJobAndFreesTheRunner`); the smoke test fails on any "[Crash guard]" line.
- Scan notifications named the Library shown when the scan finished, not the one scanned (`aScanReportsTheLibraryItScanned`).
- Spending: the daily librarian token cap applied to preparation runs through an operator-precedence slip; reservations a previous process left open were settled only when the semantic index started. Both fixed (`budgetsAndProviderFailuresStopModelWork`, `interruptedRunsRecoverAfterARestart`). Concurrent reservations, pause/resume and interrupted requests were reviewed; the existing tests cover them.
- Migration 46 on a populated v45 profile: `aPopulatedV45DatabaseRecordsWhatTheApprovalGranted`; also applied to a container profile with 14 Libraries.

## Audit of 4f165f2, January 1

Both findings were confirmed in the code first, and each fix has a test that fails with it reverted.

- Consent from an approval withdrawn before migration 46: 46 recorded grants only where the approval was on, so consent preparation had given under an approval later withdrawn or narrowed survived as if a person had given it. Migration 47 attributes consent by when it was given (preparation's is within minutes of applying its policy or planning the pass; a person's predates preparation or comes well apart from it, and ambiguous consent counts as preparation's), then takes back what the current approval doesn't cover. Local destinations are left alone. `migration47TakesBackConsentTheCurrentApprovalDoesNotCover` runs approved, withdrawn, narrowed, librarians-off and local-only profiles from v45 and from v46, and checks that other tables are unchanged.
- A stale approval restoring consent: the preparation worker granted from its own copy of the settings, and the semantic index enabled later on its own thread, so a withdrawal saved in between was undone. Grants are now decided from the stored settings in the transaction that writes them, and the index's enable checks an authorizer in its consent transaction (`aWithdrawalWhileAGrantIsQueuedIsNeverUndone`, `automaticGrantsUseTheStoredApproval`, `anAutomaticEnableIsAuthorizedWhereConsentIsWritten`). Each request after that is still checked against consent, so retries, queued jobs and restarts send nothing.
