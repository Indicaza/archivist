---
name: explore-codebase
description: Map an unfamiliar codebase or folder before changing it - where things live, how it builds and tests, which files matter for the question. Use when asked how a project is organised or before a first change in an unknown project.
metadata:
  archivist-family: read
---

Goal: a short, sourced map of the project, built with as few reads as possible.

1. Start wide and cheap: `list_directory` on the root (limit 50), then `project_commands` if commands are available. Read the README or AGENTS.md/CONTRIBUTING.md if present (first 80 lines with `read_file_range`).
2. Find the slice that matters with `search_library` or `search_filenames` for the names in the question. Prefer two searches with different words over listing every folder.
3. Read only the lines you need: `read_file_ranges` for several files at once, 40-120 lines each, around the search hits.
4. Stop when you can answer. Don't read whole folders "to be thorough".

Report:
- what the project is and its main parts (one line each, with the folder);
- how to build and test it (the exact commands found, not guesses);
- the files that answer the question, with line ranges;
- what you didn't check.

Never claim a file contains something you didn't read.
