# Archivist architecture

This guide traces desktop behaviour and data ownership. See [development.md](development.md) for commands and [CONTRIBUTING.md](../CONTRIBUTING.md) for change procedures.

See the [glossary](GLOSSARY.md), [decisions](decisions/README.md) and [capability inventory](FEATURES.md) for terminology, constraints and verification routes.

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

The editor and terminal are a small web app (Monaco and xterm) shown in a WebEngine view. They talk to the IDE host, a local HTTP and WebSocket server inside the app process. Node builds the bundle. The app needs no Node application server. Optional tools such as language servers can have their own runtime dependencies.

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

## Behaviour paths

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
| UI | `frontend/qml/App/BackgroundActivity/BackgroundActivityDialog.qml`, `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/SemanticIndexStrip/SemanticIndexStrip.qml`, `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/WikiStrip/WikiStrip.qml` |
| App | Stores call `CoreRuntime::write`, `read` and `run`; `frontend/src/App/Services/library_updates.h` (`LibraryUpdates`) tells the semantic index and Wiki what changed; `frontend/src/App/Domains/Workspace/workspace_agent_bridge.h` carries agent tool calls back to the UI thread |
| Core | `frontend/src/Core/core_runtime.h` (writer thread and task pool), `frontend/src/Core/Domains/Preparation/preparation_service.h` (automatic Library preparation: catalog, keyword index, policy, initial librarian pass), `frontend/src/Core/Domains/Spending/spending_ledger.h` (reservations and limits), `frontend/src/Core/Domains/Retrieval/semantic_index_service.h` (embeddings), `frontend/src/Core/Domains/Knowledge/knowledge_service.h` (Librarian/wiki), `frontend/src/Core/Domains/AI/ai_runtime.h` |
| Tests | `frontend/tests/core_preparation_test.cpp`, `frontend/tests/core_database_test.cpp`, `frontend/tests/core_retrieval_test.cpp`, `frontend/tests/core_knowledge_test.cpp`, `frontend/tests/core_librarian_test.cpp`, `frontend/tests/core_workspace_agent_test.cpp` |

### The Explorer tree

| Layer | Where |
| --- | --- |
| UI | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml` (selection, expansion, scrolling) |
| Projection | `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerTree/ExplorerTree.js` (rows from the catalog and Git status) |
| App | `frontend/src/App/Domains/Library/library_store.h` (files, directories, Git status) |
| Tests | `scripts/test-explorer-tree.mjs` with `scripts/fixtures/explorer-tree/` |

## Tracing a request

```text
composer → ChatStore → ChatRepository → AI runtime
                         ↑                 │
                  messages and runs        ├─ compiler ← scoped sources, memory, retrieval
                                           ├─ provider → streamed deltas → ChatStore
                                           └─ tool request → authorize → record result
                                                                    ↘ edit proposal → review
```

1. **Create and send.** Check the caller's chosen Library first. [ChatStore](../frontend/src/App/Domains/Chat/chat_store.cpp) omits an empty Library ID in `createChatWithMessage`. [ChatRepository](../frontend/src/Core/Domains/Chats/chat_repository.cpp) persists a nullable relationship. The [folderless test](../frontend/tests/core_chats_test.cpp) covers storage. Trace the selected scope through the actual composer and [runtime](../frontend/src/Core/Domains/AI/ai_runtime.cpp) before attributing a selection problem to SQLite.
2. **Compile.** Inspect the saved Agent's compiler and current Hat. For Context Assembly, [sources](../frontend/src/Core/Domains/Context/context_sources.cpp) adapt permitted history, attachments, Library passages and recall. Retrieval can combine FTS and available semantic results. The [assembler](../frontend/src/Core/Domains/Context/context_assembler.cpp) budgets the request and explains omissions. Check citations against the original file, then inspect exclusions in [context tests](../frontend/tests/core_context_assembly_test.cpp). Different strategies may select different evidence.
3. **Send and stream.** The [provider adapter](../frontend/src/Core/Domains/AI/ai_provider.cpp) resolves the endpoint. A server configured as local can still be remote. Keep the actual destination in privacy checks. Follow the stored run and events through cancellation, failure and final persistence in [runtime tests](../frontend/tests/core_ai_runtime_test.cpp) and [store tests](../frontend/tests/chat_store_runs_test.cpp).
4. **Remember and correct.** After a reply, [formation](../frontend/src/Core/Domains/Memory/memory_formation.cpp) derives candidates from user messages. Admission and scope limit what can persist. [MemoryStore](../frontend/src/Core/Domains/Memory/memory_store.cpp) tracks revisions and supersession. Verify in [memory tests](../frontend/tests/core_memory_test.cpp) that a correction wins on later recall and that switching Hat or Library cannot bypass restrictions.

### From a tool request to a change

[Resolution](../frontend/src/Core/Domains/AI/ai_tools_resolve.cpp) decides which operations to offer, defer or withhold. [Invocation](../frontend/src/Core/Domains/AI/ai_tools.cpp) parses input, authorizes the caller, runs a handler and records results or errors. A skill supplies procedure. An MCP adapter supplies connected tools. Neither grants access. The [application action registry](../frontend/src/Core/Domains/Capabilities/README.md) separately describes UI operations and verifiable state.

For Library edits follow [proposal creation](../frontend/src/Core/Domains/AI/edit_proposals.cpp) into [transactions](../frontend/src/Core/Domains/AI/edit_transactions.cpp). Inspect the preview. Approve in a disposable folder and compare disk state. Repeat after changing the target outside the app. Verify stale approval and unsafe undo are refused in [transaction tests](../frontend/tests/core_ai_edit_transactions_test.cpp). Commands instead follow the [job and sandbox rules](../frontend/src/Core/Domains/Execution/EXECUTION.md).

### Delegation and harnesses

A [task tool](../frontend/src/Core/Domains/Orchestration/task_tools.cpp) hands off an assignment. The [runner](../frontend/src/Core/Domains/Orchestration/task_runner.cpp) works from task-specific context, grants and budgets. For a team, validate the [declarative specification](../frontend/src/Core/Domains/Orchestration/harness_spec.cpp), then follow [harness runs](../frontend/src/Core/Domains/Orchestration/harness_runs.cpp) through member creation, allowed connections and results. Inspect executor records separately from model claims. Test [denials](../frontend/tests/core_agent_security_test.cpp) and [handoffs](../frontend/tests/core_agent_harness_test.cpp).

### Worktree to candidate

```text
trusted revision ┬─ verify slot → focused tests or application + tests + metadata + smoke
                 └─ Forge worker → managed worktree → package → verify → launch Experimental
```

- **Inside Archivist**, [WorktreeRepository](../frontend/src/Core/Domains/Worktrees/worktree_repository.cpp) uses Git and links each checkout as a separate Library. Test dirty buffers and mismatched roots in [worktree tests](../frontend/tests/core_worktrees_test.cpp).
- **For contributor verification**, commit the change and run `npm run verify -- <sha> -R core-chats-test` for a chat repository change. [The script](../scripts/verify.mjs) locks an independent slot and checks the revision. Inspect [script tests](../scripts/test-verify.mjs) for interrupted or competing operations. Record the final SHA, OS and result.
- **For a candidate**, configure [disposable Forge and Stable directories](../forge/GUIDE.md#test-promotion-safely) first. Select the trusted revision in New build. The [service](../forge/src/Core/forge_service.cpp) coordinates the worker and journals progress. Inspect identity, artifact and smoke results before launching Experimental. A skipped Lab stage proves nothing. Promotion is a separate human decision. Exercise failure paths with [fake installations](../forge/tests/forge_core_test.cpp).

### Add a provider or capability

- Start at [provider configuration](../frontend/src/Core/Domains/AI/ai_provider.h). Check whether a compatible endpoint suffices. A distinct protocol needs explicit identification, credential handling, settings, model discovery, request and stream translation, error and cancellation paths, pricing and privacy checks. Avoid falling through to the default provider. Test against a local fake in [AI tests](../frontend/tests/core_ai_test.cpp) before any authorized network trial.
- Find the domain operation and reuse its validation. For an AI operation follow [Adding a tool](../frontend/src/Core/Domains/AI/AI_TOOLS.md#adding-a-tool). Define its permission, execution mode, schema and side effects. Test refusal, malformed input, cancellation and observable success. Review [contract changes](../frontend/tests/core_ai_tool_contracts_test.cpp). For an existing operation needing only guidance, consider a [skill](../frontend/src/Core/Domains/Skills/SKILLS.md).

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
| Hats and preferences | `user_hats`, `user_profile`, `user_observations` | UserIntelligence |
| Conversation memory | `memories`, `memory_sources`, `memory_search` | Memory |
| Command jobs and improvement requests | `tool_jobs`, `capability_requests` | Execution and Improvement |
| Semantic index | `embedding_vectors`, `embedding_sources`, `embedding_jobs`, `embedding_usage`, `semantic_library_settings` | Retrieval |
| Living Wiki and Librarians | `knowledge_*` tables | Knowledge |
| Change journal | `workspace_change_events` | Worktrees |
| App settings in the database | `app_settings` | AppState |
| Workspace layouts, Explorer state, panel state, drafts, interface scale | QSettings (an INI file under a test profile) | App stores (`WorkspaceStore`, `ShellStore`, `ChatDraftStore`, …) |
| Unsaved editor text | `recovery/unsaved.json` beside the app data | `UnsavedRecovery` |
| OpenAI API key | Encrypted with XChaCha20-Poly1305 in the profile's `archivist.db` (`provider_credentials`), master key in an owner-only `credential-vault.key` beside it; no OS keyring, no prompts ([CREDENTIAL_VAULT.md](../frontend/src/Core/Support/CREDENTIAL_VAULT.md)) | `CredentialVault` through `SecretStore` |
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
- Preparation → Knowledge, Libraries, Observatory, Retrieval, Spending (added with automatic preparation; nothing includes Preparation)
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
| Automatic Library preparation, background spending and approval | [Preparation](../frontend/src/Core/Domains/Preparation/PREPARATION.md) |
| What Archivist remembers from conversations: formation, scopes, supersession, the person's corrections | [Memory](../frontend/src/Core/Domains/Memory/MEMORY.md) |
| Living Wiki and Librarians | [Knowledge](../frontend/src/Core/Domains/Knowledge/KNOWLEDGE.md), [Librarian](../frontend/src/Core/Domains/Knowledge/LIBRARIAN.md) |
| Git worktrees and the change journal | [Worktrees](../frontend/src/Core/Domains/Worktrees/WORKTREES.md) |
| What an Agent is: definition format 2, identity and versions, the editor's draft and commands, the behaviour compiler, personality extensions (HEXACO), migration from format 1 | [Agents](../frontend/src/Core/Domains/Agents/AGENT_MODEL.md) |
| Agent policies and versions, delegated tasks, budgets, and the agent/swarm plan | [Orchestration](../frontend/src/Core/Domains/Orchestration/ORCHESTRATION.md) |
| Designing agents and swarms: the draft document, YAML, commands, tests | [Studio](../frontend/src/Core/Domains/Studio/STUDIO.md) |
| Experiments on context, prompts and models: datasets, limits, evaluators, verdicts | [Intelligence Lab](../frontend/src/Core/Domains/Lab/LAB.md) |
| Database and migrations | [Migrations README](../frontend/src/Core/Database/Migrations/README.md) |
| Build timing, UI Lab and the dashboard | [Observatory](../scripts/observatory/README.md) |
| Platforms and CI | [platforms.md](platforms.md) |
| Hats, preferences and observations | [User intelligence](../frontend/src/Core/Domains/UserIntelligence/USER_INTELLIGENCE.md) |
| Procedures, integration tools and evaluations | [Skills](../frontend/src/Core/Domains/Skills/SKILLS.md), [MCP](../frontend/src/Core/Domains/Mcp/MCP.md), [Quartermaster and Toolsmith](../frontend/src/Core/Domains/Improvement/IMPROVEMENT.md) |
| Running commands and diagnosing failures | [Execution](../frontend/src/Core/Domains/Execution/EXECUTION.md) |
| Independent build and installation management | [Forge](../forge/FORGE.md) |

## Glossary

See the [shared glossary](GLOSSARY.md) for product names and their domain meanings. Frozen migration 0030 refers to the former filename of the Agent model guide. Its current location is [AGENT_MODEL.md](../frontend/src/Core/Domains/Agents/AGENT_MODEL.md).
