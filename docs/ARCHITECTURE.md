# Archivist architecture

How the desktop app is put together, where each behaviour lives and what owns each piece of data. For commands, see [development.md](development.md); for the rules a change follows, [CONTRIBUTING.md](../CONTRIBUTING.md).

## Layers

```text
QML presentation        frontend/qml/App/        what people see and touch
  │  talks only to stores and services registered under Archivist.Services
App stores              frontend/src/App/        QML-facing state; turns QML calls into Core calls
  │  and posts results back on the UI thread
Core domains            frontend/src/Core/       plain Qt, no QML: Libraries, Chats, AI, Workspace, …
  │  SQLite through CoreRuntime (one reader, one writer thread, a task pool)
the filesystem, archivist.db, AI providers
```

Dependencies point down only. `scripts/test-layer-imports.mjs` (in `npm run check:fast`) fails if a Core file includes an `App/` header or a Qt Quick/QML header, if a new include loop appears between Core domains, or if a path named in this file stops existing.

The editor and terminal are a small web app (Monaco and xterm) shown in a WebEngine view. They talk to the IDE host, a local HTTP and WebSocket server inside the app process. Node is only a development tool: nothing runs on Node when the app runs.

## Startup

`frontend/src/main.cpp` composes the app. In order:

```text
Qt application, WebEngine setup
→ test profile (ARCHIVIST_PROFILE_DIR) and settings isolation, if asked
→ pick the database (DatabaseLocations) and start CoreRuntime: open archivist.db, check and apply migrations
→ AI runtime thread, semantic index thread, Living Wiki thread       (each can fail without stopping the app)
→ IDE host (HTTP + WebSocket on 127.0.0.1)
→ App stores: Libraries, Chats, Documents, Workspace (Docking), Shell, Home, …
→ wiring: LibraryUpdates (scans, saves, AI edits → file list, semantic index, Wiki), worktrees, drafts
→ unsaved-edit recovery
→ register the QML services (QmlServices), load the App QML module
```

The service starts (AI runtime, semantic index, Wiki, IDE host, QML load) are timed as `startup` live events for the Observatory, and a failed start logs which service is unavailable. Objects are declared in this order, so they are destroyed in reverse: wiring first, then stores, then the Core services.

## Five behaviour paths

The flows that change most often, from the QML a person touches to the tests that cover them.

### Chat

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/Workspace/ChatSurface/ChatSurface.qml` (transcript), `frontend/qml/App/Workbench/ChatDock/ChatComposer/ChatComposer.qml` (composer), `frontend/qml/App/Workbench/CompactChat/CompactChatComposer.qml` |
| App | `frontend/src/App/Domains/Chat/chat_store.h` (`ChatStore`: chats, sending, streaming, proposals), `frontend/src/App/Domains/Chat/chat_message_model.h`, `frontend/src/App/Domains/Chat/chat_draft_store.h` |
| Core | `frontend/src/Core/Domains/Chats/chat_repository.h` (storage), `frontend/src/Core/Domains/AI/ai_runtime.h` (runs a reply on its own thread), `frontend/src/Core/Domains/AI/edit_proposals.h` (proposed edits, approve and undo) |
| Tests | `frontend/tests/chat_store_runs_test.cpp`, `frontend/tests/core_ai_runtime_test.cpp`, `frontend/tests/core_chats_test.cpp`, `frontend/tests/chat_message_model_test.cpp`, `scripts/test-chat-workspace.mjs`, UI Lab `scripts/observatory/ui-scenarios/workspace-chat.json` |

### File saves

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

### Workspace layout

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/Dock/DockWorkspace.qml` and the other `Dock*.qml` files beside it |
| App | `frontend/src/App/Domains/Workspace/workspace_store.h` (`Docking`: the model QML binds to, commands, saved layouts; saves a snapshot per Collection to QSettings) |
| Core | `frontend/src/Core/Domains/Workspace/` (see its `frontend/src/Core/Domains/Workspace/README.md`): `workspace_model.h`, `workspace_commands.h`, `workspace_codec.h` (snapshots), `workspace_wells.h`, `workspace_magnets.h` |
| Tests | `frontend/tests/core_workspace_test.cpp`, `frontend/tests/workspace_store_test.cpp`, `frontend/tests/core_wells_test.cpp`, `frontend/tests/core_magnets_test.cpp`, UI Lab `scripts/observatory/ui-scenarios/workspace.json` |

The docking workspace is the only one. The old full-window workspace was
retired in M1 8f; [legacy-workspace.md](legacy-workspace.md) records what
was removed and which files under `Workbench/Workspace/` remain.

### IDE

The editor and terminal run in a web view. The page talks to a local HTTP and
WebSocket server in the app.

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/IdeHost/IdeHost.qml`, the page in `frontend/qml/App/Workbench/IdeHost/Web/IdeHost.ts` |
| App | Registered directly in `frontend/src/main.cpp` as `IdeServer`; no store in between |
| Core | `frontend/src/Core/Domains/Ide/ide_server.h` (HTTP, `/api/health`, language servers, terminals), `frontend/src/Core/Domains/Ide/language_support.h`, `frontend/src/Core/Domains/Ide/terminal_sessions.h` |
| Tests | `frontend/tests/core_ide_test.cpp`, `scripts/test-ide-instance.mjs`, `scripts/diagnose-language-support.mjs` |

### Background jobs

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/SemanticIndexStrip/SemanticIndexStrip.qml`, `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/WikiStrip/WikiStrip.qml` |
| App | Stores call `CoreRuntime::write`, `read` and `run`; `frontend/src/App/Services/library_updates.h` (`LibraryUpdates`) tells the semantic index and Wiki what changed; `frontend/src/App/Domains/Workspace/workspace_agent_bridge.h` carries agent tool calls back to the UI thread |
| Core | `frontend/src/Core/core_runtime.h` (writer thread and task pool), `frontend/src/Core/Domains/Retrieval/semantic_index_service.h` (embeddings), `frontend/src/Core/Domains/Knowledge/knowledge_service.h` (Librarian/wiki), `frontend/src/Core/Domains/AI/ai_runtime.h` |
| Tests | `frontend/tests/core_database_test.cpp`, `frontend/tests/core_retrieval_test.cpp`, `frontend/tests/core_knowledge_test.cpp`, `frontend/tests/core_librarian_test.cpp`, `frontend/tests/core_workspace_agent_test.cpp` |

### The Explorer tree

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml` (selection, expansion, scrolling) |
| Projection | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerTree/ExplorerTree.js` (rows from the catalog and Git status) |
| App | `frontend/src/App/Domains/Library/library_store.h` (files, directories, Git status) |
| Tests | `scripts/test-explorer-tree.mjs` with `scripts/fixtures/explorer-tree/` |

## Storage

| Data | Lives in | Owner |
| --- | --- | --- |
| The person's files | their folders on disk; never moved, never copied into the app | authoritative; `frontend/src/Core/Domains/Libraries/` catalogs them |
| Libraries, files, chunks and keyword index | `archivist.db`: `libraries`, `library_files`, `library_chunks`, `library_chunk_search`, `library_scans`, `library_worktrees` | Libraries, Worktrees |
| Collections | `collections`, `collection_items`, `collection_agents` | Collections |
| Chats and messages | `chats`, `messages`, `message_search`, `chat_agents`, `chat_file_attachments` | Chats |
| Agents | `agents`, `agent_versions` | Agents |
| Delegated tasks, their tool calls and harness runs | `agent_tasks`, `agent_task_events`, `agent_task_reservations`, `agent_task_dependencies`, `agent_task_tool_calls`, `agent_harness_runs`, `agent_harness_members` | Orchestration (see `frontend/src/Core/Domains/Orchestration/AGENT_FOUNDATION.md`) |
| Personality and harness files | `agents/` in the repository | edited by people; read by Orchestration |
| Studio drafts, their saved versions, private agent conversations and test runs | `studio_drafts`, `studio_versions`, `studio_conversations`, `studio_messages`, `studio_runs` | Studio (see `frontend/src/Core/Domains/Studio/STUDIO.md`) |
| AI runs, tools and edits | `ai_runs`, `ai_run_events`, `ai_tool_executions`, `context_runs`, `ai_edit_proposals`, `ai_edit_operations` | AI |
| Semantic index | `embedding_vectors`, `embedding_sources`, `embedding_jobs`, `embedding_usage`, `semantic_library_settings` | Retrieval |
| Living Wiki and Librarians | `knowledge_*` tables | Knowledge |
| Change journal | `workspace_change_events` | Worktrees |
| App settings in the database | `app_settings` | AppState |
| Workspace layouts, Explorer state, panel state, drafts, interface scale | QSettings (an INI file under a test profile) | App stores (`WorkspaceStore`, `ShellStore`, `ChatDraftStore`, …) |
| Unsaved editor text | `recovery/unsaved.json` beside the app data | `UnsavedRecovery` |
| API keys | Encrypted with XChaCha20-Poly1305 in the profile's `archivist.db` (`provider_credentials`), master key in an owner-only `credential-vault.key` beside it; no OS keyring, no prompts ([CREDENTIAL_VAULT.md](../frontend/src/Core/Support/CREDENTIAL_VAULT.md)) | `CredentialVault` through `SecretStore` |
| Account sign-in token | Keychain on macOS, Credential Manager on Windows, the Secret Service (libsecret) on Linux; session-only when no keyring exists | `SecretStore` |
| Logs, PID file, chat traces | `runtime/` in the checkout (or the profile's `runtime/`) | the launcher (`scripts/runtime-paths.mjs`) and `AppProfile` |
| Build timings and UI Lab runs | the Observatory folder | `scripts/observatory/` |

[development.md](development.md#which-database-the-app-opens) explains which `archivist.db` opens. The schema is defined by numbered migrations in `frontend/src/Core/Database/Migrations/`; shipped ones are frozen.

## Generated resources

| Output | Generated from | By | Committed |
| --- | --- | --- | --- |
| Vendored icons, `GeneratedSetiRegistry.js`, `seti.ttf` | `scripts/icon-inputs.json` and the pinned Seti theme | `npm run icons:vendor` | yes |
| `frontend/qml-tooling/Archivist/Services/plugins.qmltypes` | the QML service list in `frontend/src/App/Services/qml_services.cpp` | `npm run qml:types` | yes |
| `frontend/tests/fixtures/migrations-baseline.json` | the shipped migrations | see the migrations README | yes |
| `scripts/fixtures/explorer-tree/*.expected.json` | `ExplorerTree.js` | `node scripts/test-explorer-tree.mjs --update` | yes |
| The editor bundle, `frontend/dist/ide` | `frontend/qml/App/Workbench/IdeHost/Web` | `npm run build:ide` (also run by `npm run dev` and `build`) | no |
| Native builds | CMake | `npm run build`, under `build/` | no |

## Includes between Core domains

Each line is "domain → domains it includes (number of include lines)", measured at M1 10c.

- AI → Agents (3), Chats (2), Context (2), Libraries (14), Models (2), Observatory (4), Retrieval (4), Workspace (3), Worktrees (2)
- Agents → Models (1)
- AppState → Collections (1)
- Chats → Agents (2), Libraries (2)
- Context → AI (1), Chats (1), Knowledge (1), Libraries (2), Retrieval (2)
- Ide → Libraries (4), Observatory (3)
- Knowledge → AI (2), Context (1), Libraries (1), Observatory (3), Retrieval (11)
- Libraries → Worktrees (1)
- Retrieval → AI (2), Observatory (3)
- Worktrees → Libraries (1)

Two groups include each other. They are recorded in `knownLoops` in `scripts/test-layer-imports.mjs`; a new loop fails the check.

- **AI, Context, Knowledge, Retrieval.** What remains is the shared OpenAI configuration (Retrieval → AI) and the Context Compiler helpers (Context → AI). 10c moved Library keyword search out of AI; see "Boundaries" in [RETRIEVAL.md](../frontend/src/Core/Domains/Retrieval/RETRIEVAL.md) for why the rest stays for now.
- **Libraries ↔ Worktrees.** A worktree is a Library, and a Library scan skips nested worktrees.

Why both wait, and how to break them when the time comes, is in [Known gaps and technical debt](tech-debt.md).

## Domain guides

| Domain | Guide |
| --- | --- |
| Docking workspace: anchors, magnets, Gravity Wells, layouts | [Workspace README](../frontend/src/Core/Domains/Workspace/README.md) |
| Home and the shell around the workspace | [Shell](../frontend/src/Core/Domains/Shell/README.md), [Home](../frontend/src/Core/Domains/Home/README.md) |
| Help, lessons and the tutorial overlay | [Tutorials](../frontend/src/Core/Domains/Tutorials/README.md) |
| Sign-in, accounts and local profiles | [Identity](../frontend/src/Core/Domains/Identity/IDENTITY.md) |
| What the model sees on each turn | [Context Assembly](../frontend/src/Core/Domains/Context/CONTEXT_ASSEMBLY.md) |
| AI tools, edit proposals and transactions | [AI tools](../frontend/src/Core/Domains/AI/AI_TOOLS.md) |
| Keyword and semantic search | [Retrieval](../frontend/src/Core/Domains/Retrieval/RETRIEVAL.md) |
| What Archivist remembers from conversations: formation, scopes, supersession, the person's corrections | [Memory](../frontend/src/Core/Domains/Memory/MEMORY.md) |
| Living Wiki and Librarians | [Knowledge](../frontend/src/Core/Domains/Knowledge/KNOWLEDGE.md), [Librarian](../frontend/src/Core/Domains/Knowledge/LIBRARIAN.md) |
| Git worktrees and the change journal | [Worktrees](../frontend/src/Core/Domains/Worktrees/WORKTREES.md) |
| What an Agent is: definition format 2, identity and versions, the editor's draft and commands, the behaviour compiler, personality extensions (HEXACO), migration from format 1 | [Agents](../frontend/src/Core/Domains/Agents/AGENTS.md) |
| Agent policies and versions, delegated tasks, budgets, and the agent/swarm plan | [Orchestration](../frontend/src/Core/Domains/Orchestration/ORCHESTRATION.md) |
| Designing agents and swarms: the draft document, YAML, commands, tests | [Studio](../frontend/src/Core/Domains/Studio/STUDIO.md) |
| Experiments on context, prompts and models: datasets, limits, evaluators, verdicts | [Intelligence Lab](../frontend/src/Core/Domains/Lab/LAB.md) |
| Database and migrations | [Migrations README](../frontend/src/Core/Database/Migrations/README.md) |
| Build timing, UI Lab and the dashboard | [Observatory](../scripts/observatory/README.md) |
| Platforms and CI | [platforms.md](platforms.md) |

## Glossary

**Library.** A folder Archivist catalogs. A Git worktree opened in Archivist is a Library of its own.

**Collection.** A project: the Libraries, chats, agents and saved layout that belong together.

**Docking versus panels.** The *workspace* in the middle of the window is a docking area: a split tree of anchors that can also float or move to other windows. The *side panel* (Explorer, Wiki, search and the others, opened from the activity rail) and the bottom panel are fixed shell areas around it, owned by the Shell. Tabs and panels can be docked into the Navigator spot, but the side panel itself is not part of the docking tree.

**Anchor.** A dockable tab group in the workspace. It holds views (an editor, a chat, a terminal) and can be named, locked or bound to a worktree.

**Magnet.** The handle a person drags: one tab or a whole anchor. Dropping previews first, and nothing changes until it is released over a valid target.

**Gravity Well.** Where views go when minimized and where resources are pinned. It keeps work within reach without keeping it on screen; a minimized view keeps running.

**Shelf.** An anchor in switchable mode: it shows one view and a picker instead of tabs. Switching never closes or reloads anything.

**Living Wiki.** Per-Library pages an AI writes from the Library's files and a person reviews. Every sentence is a claim citing exact passages, and nothing reaches a page without approval.

**Librarian.** A background job that keeps a Library's Wiki current: it notices changed sources and proposes updates, flags conflicts and stale claims. It only ever proposes.

**Context Compiler.** The deterministic step that decides what a model sees on one turn (instructions, conversation, attachments, Library excerpts) within a budget. An Agent picks one; its runs are recorded for the Context Inspector.

**UI Lab.** Scripted UI scenarios run against a real app in a throwaway profile, timed and checked. Part of the Observatory.

**Observatory.** The local record of build timings, UI Lab runs and live app events, with baselines, regression checks and a dashboard.
