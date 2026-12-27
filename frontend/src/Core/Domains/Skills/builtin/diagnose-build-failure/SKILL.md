---
name: diagnose-build-failure
description: Diagnose a failed build or test run from its real output - read the first error, not the last, and fix the cause without rebuilding blindly. Use when a compile, link, CMake, npm or test command fails.
metadata:
  archivist-family: execute
---

1. Get the real result. If you only have someone's description, run the failing command once with `run_command` (kind build or test). Never rerun hoping it passes.
2. Read the job's `problems` first: the first error is usually the cause; later ones often follow from it. Ignore warnings unless they are the only problems.
3. If the summary isn't enough, use `job_output` with a pattern: the error text, the file name, or "error:" with context 5. Don't page through the whole log.
4. Open the source at the reported line (`read_file_range`, 20 lines around it).
5. Classify: syntax or type error in a changed file; missing include or symbol (find where it's declared with `search_library`); link error (a missing source in the build list); configuration (CMake/npm) error; a failing test (read the test and the code it checks).
6. Make the smallest fix (`edit_file`), then rerun only the failed step or test.

Report the cause with file and line, the fix, and the job id of the passing run. If it still fails, say so with the new first error.
