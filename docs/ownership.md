# Who owns what

Where to start for the five flows that change most often, from the QML a user
touches down to the Core code and the tests that cover it. The native code has
three layers:

- **UI**: QML under `frontend/qml/App/`. It talks only to the stores and
  services registered in `frontend/src/main.cpp` under `Archivist.Services`.
- **App**: QObject stores under `frontend/src/App/`. They hold UI state, turn
  QML calls into Core calls and post results back on the UI thread.
- **Core**: plain Qt code under `frontend/src/Core/`, with no QML. Domains live
  in `frontend/src/Core/Domains/<Domain>/`. Database access goes through
  `frontend/src/Core/core_runtime.h`.

Dependencies point down only: UI → App → Core. `scripts/test-layer-imports.mjs`
(part of `npm run check:fast`) fails if a Core file includes an `App/` header or
a Qt Quick/QML header.

Paths in backticks below are checked by the same script, so a rename that
breaks this map fails the check.

## Chat

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/Workspace/ChatSurface/ChatSurface.qml` (transcript), `frontend/qml/App/Workbench/ChatDock/ChatComposer/ChatComposer.qml` (composer), `frontend/qml/App/Workbench/CompactChat/CompactChatComposer.qml` |
| App | `frontend/src/App/Domains/Chat/chat_store.h` (`ChatStore`: chats, sending, streaming, proposals), `frontend/src/App/Domains/Chat/chat_message_model.h`, `frontend/src/App/Domains/Chat/chat_draft_store.h` |
| Core | `frontend/src/Core/Domains/Chats/chat_repository.h` (storage), `frontend/src/Core/Domains/AI/ai_runtime.h` (runs a reply on its own thread), `frontend/src/Core/Domains/AI/edit_proposals.h` (proposed edits, approve and undo) |
| Tests | `frontend/tests/chat_store_runs_test.cpp`, `frontend/tests/core_ai_runtime_test.cpp`, `frontend/tests/core_chats_test.cpp`, `frontend/tests/chat_message_model_test.cpp`, `scripts/test-chat-workspace.mjs`, UI Lab `scripts/observatory/ui-scenarios/workspace-chat.json` |

## File saves

A save starts in the editor, goes through the shared text buffer and is written
by the Library store, which checks the file on disk hasn't changed.

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/Dock/DockEditorHost.qml` → `frontend/qml/App/Workbench/IdeHost/IdeHost.qml` (Monaco in `frontend/qml/App/Workbench/IdeHost/Web/`) |
| App | `frontend/src/App/Domains/Documents/document_store.h` (`Documents`: one buffer per file, dirty state, save requests), `frontend/src/App/Domains/Library/library_store.h` (`saveDocumentContent` writes), `frontend/src/App/Domains/Documents/unsaved_recovery.h` |
| Core | `frontend/src/Core/Domains/Documents/document_buffers.h` (buffers and conflict rules), `frontend/src/Core/Domains/Libraries/library_file_operations.h` (`writeText`) |
| Tests | `frontend/tests/document_saves_test.cpp`, `frontend/tests/core_document_buffers_test.cpp`, `frontend/tests/core_library_file_operations_test.cpp`, UI Lab `scripts/observatory/ui-scenarios/workspace-files.json` |

The two App stores are wired together in `frontend/src/main.cpp`
(`documentStore.setSaver(...)`).

## Workspace layout

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/Dock/DockWorkspace.qml` and the other `Dock*.qml` files beside it |
| App | `frontend/src/App/Domains/Workspace/workspace_store.h` (`Docking`: the model QML binds to, commands, saved layouts; saves a snapshot per Collection to QSettings) |
| Core | `frontend/src/Core/Domains/Workspace/` (see its `frontend/src/Core/Domains/Workspace/README.md`): `workspace_model.h`, `workspace_commands.h`, `workspace_codec.h` (snapshots), `workspace_wells.h`, `workspace_magnets.h` |
| Tests | `frontend/tests/core_workspace_test.cpp`, `frontend/tests/workspace_store_test.cpp`, `frontend/tests/core_wells_test.cpp`, `frontend/tests/core_magnets_test.cpp`, UI Lab `scripts/observatory/ui-scenarios/workspace.json` |

The old single-pane workspace (`ARCHIVIST_LEGACY_WORKSPACE`) is described in
`docs/legacy-workspace.md`.

## IDE

The editor and terminal run in a web view. The page talks to a local HTTP and
WebSocket server in the app.

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/IdeHost/IdeHost.qml`, the page in `frontend/qml/App/Workbench/IdeHost/Web/IdeHost.ts` |
| App | Registered directly in `frontend/src/main.cpp` as `IdeServer`; no store in between |
| Core | `frontend/src/Core/Domains/Ide/ide_server.h` (HTTP, `/api/health`, language servers, terminals), `frontend/src/Core/Domains/Ide/language_support.h`, `frontend/src/Core/Domains/Ide/terminal_sessions.h` |
| Tests | `frontend/tests/core_ide_test.cpp`, `scripts/test-ide-instance.mjs`, `scripts/diagnose-language-support.mjs` |

## Background jobs

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/SemanticIndexStrip/SemanticIndexStrip.qml`, `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/WikiStrip/WikiStrip.qml` |
| App | Stores call `CoreRuntime::write`, `read` and `run`; `frontend/src/App/Domains/Workspace/workspace_agent_bridge.h` carries agent tool calls back to the UI thread |
| Core | `frontend/src/Core/core_runtime.h` (writer thread and task pool), `frontend/src/Core/Domains/Retrieval/semantic_index_service.h` (embeddings), `frontend/src/Core/Domains/Knowledge/knowledge_service.h` (Librarian/wiki), `frontend/src/Core/Domains/AI/ai_runtime.h` |
| Tests | `frontend/tests/core_database_test.cpp`, `frontend/tests/core_retrieval_test.cpp`, `frontend/tests/core_knowledge_test.cpp`, `frontend/tests/core_librarian_test.cpp`, `frontend/tests/core_workspace_agent_test.cpp` |

## Includes between Core domains

Recorded when the check was added (M1 10a). Each line is "domain → domains it
includes (number of include lines)".

- AI → Agents (3), Chats (2), Context (2), Libraries (14), Models (2), Observatory (5), Retrieval (2), Workspace (3), Worktrees (2)
- Agents → Models (1)
- AppState → Collections (1)
- Chats → Agents (2), Libraries (2)
- Context → AI (2), Chats (1), Knowledge (1), Libraries (2), Retrieval (1)
- Ide → Libraries (4), Observatory (3)
- Knowledge → AI (2), Context (1), Libraries (1), Observatory (3), Retrieval (11)
- Libraries → Worktrees (1)
- Retrieval → AI (3), Observatory (2)
- Worktrees → Libraries (1)

Two groups include each other:

- **AI, Context, Knowledge, Retrieval.** AI ↔ Context and AI ↔ Retrieval
  directly; Knowledge joins through Context and Retrieval.
- **Libraries ↔ Worktrees.**

These are follow-up candidates, not bugs. `scripts/test-layer-imports.mjs`
records them in `knownLoops`. A new loop fails the check; when a loop is
broken the check prints a note asking for both lists to be trimmed.
