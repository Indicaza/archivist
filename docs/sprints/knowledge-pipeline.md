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
