# The full-window workspace (M1 8f audit)

Archivist starts in the docking workspace (`DockWorkspace`). The older full-window workspace, one chat or file filling the window with its own editor tab strip and no docking, is still in the tree behind a developer flag. This page records who still uses it and which files under `frontend/qml/App/Workbench/Workspace/` belong to it, so it can be retired in one step when that is decided.

## How it is turned on

`ARCHIVIST_LEGACY_WORKSPACE` set to anything (a presence check). `main.cpp` passes it to QML as `ArchivistDiagnostics.legacyWorkspace`. There is no setting or menu for it.

## Who still reads the flag

| Consumer | What it does with it |
|---|---|
| `WorkbenchShell.qml` (`legacyWorkspace`, `workspaceLoader`, `legacyWorkspaceComponent`) | Loads `Workspace` instead of `DockWorkspace`, and gives the command dock no slot zones. |
| `Topbar.qml` (`dockingEnabled`) | Hides and disables the layout switcher. |
| `UiLabDriver.qml` (`legacyWorkspace`) | Skips the docking readiness checks and closes previews the legacy way. |
| UI Lab scenarios `workspace-chat-legacy`, `workspace-stream-legacy`, `workspace-files-legacy` | Regression checks from M1 8a, run with `"workspaceMode": "legacy"`; `scripts/observatory/ui-lab.mjs` sets the flag for them. |
| `scripts/test-smoke.mjs` | Only checks the smoke run strips the variable; it does not need the mode. |

Nothing in the default app path reads it.

## Files under `Workbench/Workspace/` and their consumers

Kept in `scripts/test-workspace-assets.mjs`, which fails when a file is added here without a row.

| File | Used by | Default app? |
|---|---|---|
| `ChatSurface/ChatSurface.qml` | `DockWorkspace` (live chat view), `Workspace` | yes |
| `ChatViewportPolicy.js` | `ChatSurface`, `ChatMessage` | yes |
| `ChatMessage/ChatMessage.qml` | `ChatSurface` (transcript delegate) | yes |
| `ChatMessage/AIEditProposalCard.qml` | `ChatMessage` | yes |
| `ChatMessage/ChatLaunchRegistry.js` | `ChatMessage` | yes |
| `ChatMessage/CodeBlock.qml` | `RichMessageContent` | yes |
| `ChatMessage/CodeFoldState.js` | `CodeBlock` | yes |
| `ChatMessage/CometGlyph.qml` | `RichMessageContent`, `CodeBlock` | yes |
| `ChatMessage/RichMessageCache.js` | `RichMessageContent` | yes |
| `ChatMessage/RichMessageContent.qml` | `ChatMessage` | yes |
| `ChatMessage/RunActivityCard.qml` | `ChatMessage` | yes |
| `ChatMessage/RunActivityRow.qml` | `RunActivityCard` | yes |
| `ChatMessage/TimeDivider.qml` | `ChatMessage`, `ChatSurface` (pinned time label) | yes |
| `JumpToLatestButton/JumpToLatestButton.qml` | `ChatSurface` | yes |
| `Workspace.qml` | `WorkbenchShell` (`legacyWorkspaceComponent`) only | no, legacy only |
| `EditorTabs/EditorTabStrip.qml` | `Workspace` only | no, legacy only |
| `CodeEditor/CodeEditor.qml` | `Workspace` only | no, legacy only |

Since M1 8e the dock no longer instantiates `Workspace` at all, so the last three files (about 3,600 lines) run only with the flag set.

## What retiring it would remove

`Workspace.qml`, `EditorTabs/EditorTabStrip.qml`, `CodeEditor/CodeEditor.qml` and their CMake lines; `legacyWorkspaceComponent` and the flag branch in `WorkbenchShell`; `dockingEnabled` in `Topbar`; the flag in `main.cpp`; the legacy branches in `UiLabDriver`; the three `-legacy` scenarios and their entries in `test/control.test.mjs`; the legacy column in `docs/workspace-behaviour.md`. The chat files stay where they are: they are shared and the dock uses them.

`EditorTabStrip` also keeps its own tab state in `WorkspaceState` (per-Collection keys under `workspace/collections/<id>/`, plus the older `workspace/editorTabs`, `workspace/activeTabKey` and `workspace/collectionTabsMigrated`). Retiring it leaves those keys unused in existing profiles; they are harmless and can be cleared later.
