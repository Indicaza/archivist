---
name: write-regression-test
description: Write a test that fails on the bug and passes with the fix, in the project's own test style. Use when fixing a bug or when asked to add a test for behaviour.
metadata:
  archivist-family: edit
---

1. Find where similar behaviour is already tested (`search_filenames` for "test", `search_library` for the function name). Copy that file's structure, helpers and naming.
2. Write the smallest test that states the expected behaviour in its name ("retryLimitComesFromConfig"), with one clear assertion of the bug's symptom.
3. Prove it catches the bug: run it before the fix (it must fail for the right reason - check the failure message in the job), then with the fix (it must pass). If you can't run tests, say the test is unverified.
4. Don't weaken, skip or delete an existing test to make anything pass.

Report the test's name and file, and the two job ids (failing before, passing after).
