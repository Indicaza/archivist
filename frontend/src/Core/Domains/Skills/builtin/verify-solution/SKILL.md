---
name: verify-solution
description: Check that a proposed solution really meets its acceptance criteria using executor evidence - builds, tests, file contents - rather than claims. Use before reporting work as done, or when asked whether something works.
metadata:
  archivist-family: verify
---

1. List the acceptance criteria. If none were given, write the two or three a person would check.
2. For each criterion pick the cheapest real check: a test or build job (`run_command`), a file's current lines (`read_file_range`), a diff (`git_diff`).
3. Run the checks. Record each result with its evidence: job id and status, or file and lines.
4. Anything you couldn't check is "unverified", never "passed".

Report a table: criterion, check, result (pass / fail / unverified), evidence. A single failing criterion means the solution isn't done.
