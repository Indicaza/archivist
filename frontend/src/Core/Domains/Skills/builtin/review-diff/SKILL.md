---
name: review-diff
description: Review a local diff or a worker's changes for correctness and risk, from the actual patch and test evidence, not from the author's summary. Use when asked to review changes, a branch or an agent's result.
metadata:
  archivist-family: git
---

1. Get the real change: `git_diff` (statOnly first if large, then per path). Don't rely on a summary of what changed.
2. For each file, read enough surrounding code (`read_file_range`) to judge the change in context.
3. Check, in order: does it do what was asked; can it break callers (search for uses of changed names); error handling and edge cases (empty, missing, large, concurrent); tests - is there one that would fail without the change; leftovers (debug output, commented code, unrelated edits).
4. Check evidence: a claimed passing build or test needs a job id with status completed. Re-run if the evidence is missing or stale.

Report findings as a short list, most serious first, each with file:line and a concrete suggestion. Then a verdict: approve, approve with nits, or request changes. Say what you couldn't verify.
