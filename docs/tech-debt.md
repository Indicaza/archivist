# Known gaps and technical debt

Where Archivist stands after M1 (architecture and contributor readiness, closed December 2026), and what was knowingly left for later. Each item names why it waits and what would change that. Add to this page when you defer something on purpose; remove an item in the PR that fixes it.

## Decisions for the owner

These need Zach, not code.

| Decision | Why it matters | Options |
| --- | --- | --- |
| License | The repository is public with no `LICENSE`, so nobody has a clear right to use or contribute to it ([CONTRIBUTING](../CONTRIBUTING.md) says to ask first) | MIT or Apache-2.0 to make it open source; a "source-available, all rights reserved" notice; or make the repository private and invite contributors |
| Branch protection on `main` | `main` is unprotected, so a red check doesn't block a merge | Apply the rule in [Platforms › Branch protection](platforms.md#branch-protection) once the six required checks are green on a PR |
| Stale branches | `feature/magnets-resize-tab-accuracy`, `feature/observatory-baselines` and `feature/observatory-build-capture` are merged. `feature/magnets-tab-dock-priority` (PR 64, closed unmerged) has 4 commits that exist nowhere else | Delete the three merged branches; tag or review the fourth before deleting it |
| GitHub wiki | Enabled but unused, so docs could split across two places | Turn it off in Settings › General |

## Manual acceptance checks

CI builds, tests and smoke-tests the app on all three systems, but it can't use it. A person checks these, and records the result in the PR or in [Platforms › Recorded runs](platforms.md#recorded-runs).

| Check | Where | Why CI can't |
| --- | --- | --- |
| Type in the editor, open a file, open and switch chats, stream a reply | each system | the smoke stops at a ready window, the IDE bundle and a terminal command |
| AI chat with a real key; save, replace and remove the key in Settings, then restart and rebuild without a prompt | the encrypted credential vault on each system | CI has no provider key; the vault itself is covered by `core-credential-vault-test` |
| Drag tabs and anchors, minimize to a Gravity Well, float a window | macOS and Windows desktops | needs real input and a compositor |
| `npm run observatory:ui`, then cancel the job from the dashboard | Windows desktop | the new Windows cancel path (PR 201) is covered by tests on the runner only |
| `npm run dev` on a physical Ubuntu desktop | Ubuntu 24.04 | only Xvfb and containers have run it |
| A warm `npm run build` with nothing changed | macOS | timing not yet recorded |

## Audit findings (16 December 2026)

Status of every finding in the contributor-readiness audit and its two follow-up passes.

| Finding | Status |
| --- | --- |
| Docs described the retired Express backend; `devHandoff.md` was the agent prompt | Resolved: short README, `AGENTS.md`, `CONTRIBUTING.md`, `docs/ARCHITECTURE.md`, `docs/development.md`; `devHandoff.md` retired and guarded by `scripts/test-contributor-guides.mjs` |
| `backend/` was dead but still held the dev database, `.env` and 10 npm scripts | Resolved: source removed, data and logs moved ([legacy backend](legacy-backend.md)) |
| Pre-PR gate red on `main` (typography) | Resolved: `check:typography` passes and runs in `check:fast` |
| No CI, `main` unprotected | CI resolved: six required jobs on macOS, Ubuntu and Windows, none allowed to fail quietly. Protection awaits the owner (above) |
| No LICENSE | Awaiting the owner (above) |
| No `AGENTS.md`, `CLAUDE.md` or `CONTRIBUTING.md` | Resolved |
| `icons:vendor` deleted assets without VS Code | Resolved: the Seti theme is fetched and the generator checks before writing |
| Two workspace implementations | Resolved: the full-window workspace was retired ([legacy workspace](legacy-workspace.md)) |
| Dead QML (`CollectionBand`, `ChatBand`, `ChatAgentRow`) | Resolved: removed |
| Files over 2,500 lines | Deferred, see below |
| App layer mostly untested | Partly resolved: the chat and library stores now have native tests, alongside the workspace, home, shell and document stores. The agent, collection and worktree stores still have none, and QML has only UI Lab scenarios. Deferred, see below |
| `npm run clean` deleted `package-lock.json` | Resolved |
| Toolchain macOS-only | Resolved: Linux and Windows build, test and smoke in CI; `npm run doctor` on every system |
| Core domain include loops (A08) | Two remain, recorded and guarded, see below |
| `plugins.qmltypes` drift (A07) | Resolved: `qml-types --check` runs in every native CI job |
| P2 naming: `frontend/` holds the whole app; "Dock" means two things; `Chat` vs `Chats` domain names; duplicate npm aliases | Deferred, see below |
| `assets/Mnemosyne.png` is 3.2 MB | Deferred, see below |

## Deferred technical debt

None of these threatens reliability today, and each has a guard or a reason it's cheap to leave.

**Include loops between Core domains.** Two groups include each other: AI ↔ Context ↔ Knowledge ↔ Retrieval (the shared OpenAI configuration and the Context Compiler helpers), and Libraries ↔ Worktrees (a worktree is a Library, and a Library scan skips nested worktrees). `scripts/test-layer-imports.mjs` fails on any new loop and on a known loop that disappears, so they can't grow unnoticed. Break them when one of those domains is next reworked: move the OpenAI configuration into its own small domain, and give the worktree check to the Libraries scanner as a callback. [ARCHITECTURE](ARCHITECTURE.md#includes-between-core-domains) has the full graph.

**Large files.** These are the biggest, all with tests or UI Lab scenarios around them:

| File | Lines |
| --- | ---: |
| `frontend/src/Core/Domains/Workspace/workspace_model.cpp` | 3,220 |
| `frontend/qml/App/Workbench/Dock/DockWorkspace.qml` | 3,120 |
| `frontend/src/App/Domains/Chat/chat_store.cpp` | 3,095 |
| `frontend/src/Core/Domains/AI/ai_runtime.cpp` | 2,848 |
| `frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml` | 2,820 |
| `frontend/qml/App/Files/Renderers/PdfRenderer.qml` | 2,659 |
| `frontend/src/App/Domains/Workspace/workspace_store.cpp` | 2,604 |

Split one when a feature already needs to change it, following the AI tools split (PRs 97–98): move one cohesive responsibility into its own file with its own test, and keep behaviour identical. Don't split them as a standalone refactor.

**Naming.** `frontend/` is the whole app (UI, database, AI runtime), `Workbench/Dock/` is the docking system while `ChatDock` and `ExplorerDock` are panels, and App domains are singular where Core domains are plural. A rename touches every CMake and script path and every open branch, so it waits for a quiet moment with no open PRs, as one mechanical PR.

**Duplicate npm aliases.** `dev:frontend`, `dev:qt`, `build:qt`, `qt:configure` and `qt:run` repeat other scripts. Removing them could break people's habits for no gain; drop them with the naming pass.

**App stores without tests.** `agent_store.cpp`, `collection_store.cpp` and `worktree_store.cpp` aren't linked into any native test. Their Core domains are tested, and the stores mostly forward to them. Add a store test with the next change to one of them, as `chat_store` and `library_store` got.

**Cancelling an Observatory job while its runner is still starting (macOS, Linux).** The cancel is recorded, but the `SIGINT` can reach the runner before it can be identified as that job's runner, and then nothing is sent, so the job runs on. Cancelling once the scenario is running works, which is what the dashboard offers. On Windows the cancel is a file the runner picks up whenever it starts. Fix by having the runner check `cancelRequestedAt` when it starts.

**README banner size.** `assets/Mnemosyne.png` is 3.2 MB in every clone. Re-encode it smaller when the artwork next changes.

**Windows test stand-ins.** Five script tests skip on Windows because their stand-ins are POSIX shell scripts, and the two Clang trace tests skip where Clang can't compile the standard library. The Windows code paths they cover run in the native job and the smoke. Port a stand-in to Node when its script next changes.
