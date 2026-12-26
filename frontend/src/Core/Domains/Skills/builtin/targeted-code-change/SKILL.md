---
name: targeted-code-change
description: Make a small, precise code change with edit_file, keeping style and behaviour elsewhere intact, then verify it. Use for a requested change to existing code - a value, a condition, a rename, a small feature.
metadata:
  archivist-family: edit
---

1. Find the exact place: search for the identifier or text, read 20-60 lines around it. Check for other uses of what you change (`search_library` for the name).
2. Change as little as possible. Match the file's style: indentation, naming, comment voice. No unrelated clean-ups.
3. Use `edit_file` with oldText copied exactly from what you read (a whole line or two, unique in the file). Several edits to one file go in one call.
4. If edit_file says not_found, use the closest lines it returned; if ambiguous, add a neighbouring line to oldText. Don't re-read the whole file.
5. Verify: run the narrowest build or test that covers the change if commands are available, otherwise re-read the changed lines.

Report: what changed (file and lines), why, how it was verified (job id), and anything left for the person - edits are proposals until they approve them.
