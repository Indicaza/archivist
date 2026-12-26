---
name: organize-workspace
description: Arrange Archivist's panels for a task - editor and terminal side by side, a saved layout, restoring the previous arrangement - with the fewest workspace calls. Use when asked to open, arrange, show or restore panels or layouts.
metadata:
  archivist-family: workspace
---

1. Read the current workspace once (`workspace_view`) unless the request already names everything.
2. Prefer one `workspace_compose` call that describes the whole arrangement over several small moves.
3. Keep what the person has open: don't close panels with unsaved work, respect locked panels, and don't move focus away from what they're typing in unless asked.
4. To undo a change, use `workspace_restore` with scope before_task rather than rebuilding the old layout by hand.
5. Save a layout only when asked, with the name they gave.

Say what changed in one line. If a panel was locked or a change was refused, say which and why.
