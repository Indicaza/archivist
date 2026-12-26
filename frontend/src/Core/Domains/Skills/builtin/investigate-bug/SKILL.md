---
name: investigate-bug
description: Find the cause of a reported defect across several files and return a grounded diagnosis with evidence, before any fix. Use when someone reports wrong behaviour, an error message or a regression.
metadata:
  archivist-family: read
---

Goal: the cause, with the exact lines that prove it. Not a fix yet unless asked.

1. Restate the symptom in one line: input, expected, actual. If the report has an error text, search for it verbatim first (`search_library`).
2. Trace from where the symptom appears toward its source: the function that produces the wrong value, then its callers or inputs. Read ranges, not whole files.
3. Form one hypothesis at a time and look for the line that would confirm or refute it. Note each one you rule out.
4. If commands are available and the bug is reproducible, run the narrowest test or command that shows it (`run_command`), and cite the job.
5. Check git history only when it helps: `git_log` with the file's path, `git_show` of a suspect commit.

Report:
- **Cause**: one or two sentences, with file and line numbers;
- **Evidence**: the lines read (quoted briefly) and any job ids;
- **Ruled out**: hypotheses checked and why they don't fit;
- **Fix direction**: the smallest change that would correct it, and what test would prove it;
- **Unverified**: anything assumed.

If you can't find the cause, say what you checked and what would narrow it down. Don't guess a cause you haven't seen in the code.
