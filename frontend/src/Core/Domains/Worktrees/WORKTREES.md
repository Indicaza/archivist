# Git worktrees

A worktree Archivist works in is a Library of its own. `library_worktrees` links it to the anchor Library it was opened from, so everything keyed by Library id (catalog, text index, Explorer state, terminals, language servers, Chats, AI runs, edit transactions) is separate per worktree without new plumbing.

| File | Owns |
| --- | --- |
| `git_worktrees.{h,cpp}` | `git worktree list/add/remove`, status, safety checks |
| `worktree_repository.{h,cpp}` | Library linking, overview, create/open/remove/forget |
| `workspace_change_journal.{h,cpp}` | the change journal: event contract and snapshots |
| `App/Domains/Worktree/worktree_store` | QML state for the selector, run checkpoints, observation |
| `qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar` | the selector at the bottom of the side panel |

## Safety rules

```text
git is the source of truth for which worktrees exist; nothing about them is cached in SQLite
every git call is git -C <dir> with GIT_DIR, GIT_WORK_TREE and GIT_INDEX_FILE cleared
removal never uses --force and never deletes branches
removal is refused for dirty, conflicted, locked, mid-operation, agent-running,
  unsaved-editor, main and anchor checkouts
removing a worktree archives its Library, so its Chats survive
document ids are collectionId:libraryId:fileId, and editors save to the document they opened,
  never to whichever worktree is on screen
each worktree keeps its own tab set; editor models stay alive across switches, so unsaved edits are kept
AI runs record the workspace root, repository key, branch and HEAD when they start
Library scans skip nested linked worktrees
```

## The change journal

`performed` means Archivist made the change and knows who did it (a person's saves and file operations, approved AI edits). `observed` means Git status saw a change and the actor is unknown (`details.activeRunIds` lists the runs that were active). `inferred` is reserved for later. Nothing reads the journal yet; Agent Theater playback will.
