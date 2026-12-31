# The retired full-window workspace (M1 8f)

Archivist has one workspace: the docking workspace (`DockWorkspace`). The older full-window workspace, one chat or file filling the window with its own editor tab strip and no docking, sat behind the developer flag `ARCHIVIST_LEGACY_WORKSPACE` until it was retired after the M1 8f audit.

## What was removed

`Workspace.qml`, `EditorTabs/EditorTabStrip.qml` and `CodeEditor/CodeEditor.qml` (about 3,600 lines) and their CMake lines; `legacyWorkspaceComponent` and the flag branch in `WorkbenchShell`; `dockingEnabled` in `Topbar` (the layout switcher is always shown); the flag in `main.cpp`; the legacy branches and the `closeFilePreview` step in `UiLabDriver`; the three `-legacy` UI Lab scenarios and the `"workspaceMode": "legacy"` option. Setting `ARCHIVIST_LEGACY_WORKSPACE` now does nothing; the UI Lab and the smoke run still strip it with every other `ARCHIVIST_*` switch.

`EditorTabStrip` kept its own tab state in `WorkspaceState` (per-Collection keys under `workspace/collections/<id>/`, plus the older `workspace/editorTabs`, `workspace/activeTabKey` and `workspace/collectionTabsMigrated`). Existing profiles keep those keys; nothing reads them now. They are harmless and can be cleared later.

## Files under `Workbench/Workspace/` and their consumers

Kept in `scripts/test-workspace-assets.mjs`, which fails when a file is added here without a row, or when anything still reads the retired flag.

| File | Used by | Default app? |
|---|---|---|
| `ChatSurface/ChatSurface.qml` | `DockWorkspace` (live chat view) | yes |
| `ChatViewportPolicy.js` | `ChatSurface`, `ChatMessage` | yes |
| `ChatMessage/ChatMessage.qml` | `ChatSurface` (transcript delegate) | yes |
| `ChatMessage/AIEditProposalCard.qml` | `ChatMessage` | yes |
| `ChatMessage/ChatActionCard.qml` | `ChatMessage` (organizing proposals) | yes |
| `ChatMessage/TurnSourceChips.qml` | `ChatMessage` (files sent with a user message) | yes |
| `ChatMessage/ChatLaunchRegistry.js` | `ChatMessage` | yes |
| `ChatMessage/CodeBlock.qml` | `RichMessageContent` | yes |
| `ChatMessage/CodeFoldState.js` | `CodeBlock` | yes |
| `ChatMessage/CometGlyph.qml` | `RichMessageContent`, `CodeBlock` | yes |
| `ChatMessage/RichMessageCache.js` | `RichMessageContent` | yes |
| `ChatMessage/RichMessageContent.qml` | `ChatMessage` | yes |
| `ChatMessage/RunActivityCard.qml` | `ChatMessage` | yes |
| `ChatMessage/RunActivityRow.qml` | `RunActivityCard` | yes |
| `ChatMessage/RunWork.js` | `ChatMessage` (the work line under a reply) | yes |
| `ChatMessage/TimeDivider.qml` | `ChatMessage`, `ChatSurface` (pinned time label) | yes |
| `JumpToLatestButton/JumpToLatestButton.qml` | `ChatSurface` | yes |
