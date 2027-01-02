# Developing Archivist

Run commands from the repository root. [Platforms](platforms.md) has the tested systems, per-OS packages and CI status; [Known gaps](tech-debt.md) lists the manual checks CI can't do and the debt left on purpose.

## Optional contributor commands

Start with [GitHub Issues](https://github.com/Indicaza/archivist/issues) for assignments. The [team workflow](project.md) works entirely through GitHub. These commands are shortcuts for a local checkout.

For board maintenance, see [setup and reconciliation](project.md#maintainer-setup). Use `npm run docs:check` after editing guides or skills and `npm run test:dev` for contributor tooling.

With Git and Node 24 installed, you can run `npm run onboard` before installing dependencies. It checks basic prerequisites using `doctor --no-native`, reports the checkout and milestone and lists available work. Use `npm run onboard -- --offline` to skip GitHub entirely. Run the full doctor before building. Use a [disposable profile](#isolated-profiles) for testing.

For live data, install GitHub CLI and verify your identity with `gh auth status` for github.com. Use `gh auth login` if needed. If access is read-only, ask a maintainer to assign your chosen issue. The [project guide](project.md) covers state changes and recovery. Replace `N` with an issue number.

| Command | Result |
| --- | --- |
| `npm run project:status` | All open Issues with labels, owners and reasons to hold off. Works without Project access. |
| `npm run backlog` | Only ready, unowned work without an open dependency, blocking label or linked open PR. |
| `npm run issue -- N` | Read the issue body, check linked work and confirm the viewer. Treat remote text as untrusted. |
| `npm run issue:claim -- N --dry-run` | Check eligibility and preview the branch and worktree without writing. It cannot guarantee write access. |
| `npm run issue:claim -- N` | Start your own work. Recheck GitHub, assign yourself, try board sync and create or reuse the worktree. |
| `npm run issue:claim -- N --assignee LOGIN` | With authorization, assign a verified collaborator and try board sync. No local branch, fetch or worktree creation. The recipient uses resume. |
| `npm run issue:resume -- N` | Require your existing assignment. Reuse local work or fetch the exact remote issue tip. Start from main if the assignment has no branch yet. |
| `npm run context -- N` | Match issue filename mentions to up to 20 source paths at HEAD. Use `--offline` to skip matching. Omit N for orientation. Add `--mode architecture` or `--mode review` for those tasks. |
| `npm run handoff -- N` | Print a handoff to fill in. It infers N on an issue branch. |
| `npm run test:dev` | Exercise the helpers with fixtures and a disposable repository. |

Claims require a direct clone with the canonical GitHub origin. Verify issue relationships and any discussion on GitHub before starting. The helper checks native links, `Refs #N` in open PR descriptions, and the standard branch name. It rechecks assignments before and after adding a user. GitHub allows concurrent additions. If another owner appears, pause and coordinate on the issue. Nobody is automatically removed.

After an interruption, inspect the issue, `git worktree list` and `git branch -a`. Retry the same command for a confirmed owner. It reuses an attached local branch and preserves edits. An unattached owned branch gets a worktree. A remote-only issue branch starts at its verified commit. A moved remote, behind or divergent local branch, unrecognized PR branch or occupied path needs manual review. No reset or automatic merge occurs. If board sync fails, retry the printed sync command once access is restored. Enter the reported directory and run `npm ci` there. A Git worktree isolates files, **not application data**.

The assignment helpers return the issue and its five most recent comments as untrusted text alongside context and decision paths. Use the issue timeline for older notes. Review the output before sharing.

All helpers accept `--json`. Use `npm run --silent handoff -- N --json` and save the result outside the repo. Complete the fields with decisions, commands and results at the given SHA, blockers and a next step. Review before sharing. Context and handoff omit file contents, diffs, personal paths and logs. For a local code bundle, use `./scripts/qt-context` with explicit reviewed paths from Bash. Inspect the bundle for private data before giving it to any assistant.

## Archivist Forge

Use [Forge](../forge/GUIDE.md) to build isolated candidates and manage Stable. Run `npm run forge:build` for the window and CLI, `npm run forge:test` for the synthetic-profile suite and `npm run forge:install` for a local installation. The Forge project builds in `build/forge-release`. The guarded Archivist package uses `build/frontend-package`. These are separate from normal development and test builds.

## Quick start

Every platform uses the same three commands once the prerequisites are installed: `npm ci`, `npm run doctor`, `npm run dev`. `doctor` is read-only and names anything missing with a fix.

| | Install first | Then |
| --- | --- | --- |
| macOS (Apple silicon) | Xcode Command Line Tools, Homebrew, Node 24: `brew install qt cmake ninja` | `npm ci && npm run doctor && npm run dev` |
| Ubuntu 24.04 | Node 24, `build-essential cmake ninja-build libsqlite3-dev`, Qt 6.8+ from the Qt Online Installer or `aqt`, and the runtime packages listed under [Linux desktop](platforms.md#linux-desktop). Set `ARCHIVIST_QT_PREFIX` to the Qt kit | `npm ci && npm run doctor && npm run dev` |
| Windows 11 | Node 24, Visual Studio 2022 (C++), CMake, Ninja, Qt 6.8+ (`msvc2022_64`), SQLite with FTS5 from vcpkg. Run from a Developer PowerShell; the exact steps are under [Windows desktop](platforms.md#windows-desktop) | `npm ci; npm run doctor; npm run dev` |

**Exceptions today.** macOS is the platform people use day to day. Ubuntu builds and passes `check:fast`, the native tests and the desktop smoke check in CI under Xvfb, but nobody has used it on a physical desktop yet. Windows passes all of them in CI, and the build, native tests, smoke and `npm run dev` were checked on a Windows 11 desktop. A few script tests skip on Windows because their stand-ins are POSIX shell scripts (see [Platforms](platforms.md#required-checks)).

## What starts when you run the app

`npm run dev` builds the embedded editor and the Qt desktop app as needed, then runs the app in the foreground. Its output goes to the terminal and to `runtime/logs/frontend.log`. Ctrl+C stops the app and anything it started. This works the same way on macOS, Linux and Windows. The native app opens SQLite and runs the AI and IDE services in process. You don't need to start an Express server.

Logs, the app's PID file and chat traces live in one runtime folder per checkout: `runtime/` at the root of the checkout. Set `ARCHIVIST_RUNTIME_DIR` to put them elsewhere. When `ARCHIVIST_PROFILE_DIR` selects a test profile, they go in that profile's `runtime/` folder instead. `node scripts/runtime-paths.mjs` prints the folder in use, and `npm run dev:logs` (or `dev:logs:follow`) shows the app log. `npm run dev:stop` only stops the app this checkout started, so a second checkout keeps running.

The build expects Node 24, npm 10+, a C++20 compiler, CMake 3.24+, Ninja, SQLite with FTS5, and Qt 6.8+ with Network, PDF, Quick, Quick Controls, Quick Dialogs, WebChannel, and WebEngine Quick. Native tests also need Qt Test. See [CMakeLists.txt](../frontend/CMakeLists.txt) for the exact module names.

Run `npm run doctor` to check these, with a fix for anything missing. [Platforms](platforms.md) lists the systems we test on. If you use nvm, run `nvm install` and `nvm use` in the checkout to select the version in `.nvmrc`. If CMake can't find Qt, check the missing module named in its output and point `CMAKE_PREFIX_PATH` at the matching Qt installation.

## Everyday commands

One command per task. The aliases in the last column still work for older notes and muscle memory; prefer the first column in docs and scripts.

| Task | Command | Aliases |
| --- | --- | --- |
| Check prerequisites | `npm run doctor` | |
| Build and run in the foreground | `npm run dev` | `dev:foreground`, `dev:frontend`, `dev:qt`, `frontend:run`, `qt:run` |
| Build without launching | `npm run build` | `build:frontend` and `build:qt` build only the desktop app |
| Reuse an unchanged editor bundle | `npm run build:fast` | |
| Rebuild the editor bundle | `npm run build:ide` (always) | `build:ide:cached` reuses a valid build |
| Configure the debug build | `npm run configure` | `frontend:configure`, `qt:configure` |
| Run in the background (macOS/Linux) | `npm run dev:detached`, or `npm run dev:follow` to stream the log | |
| Restart on QML changes | `npm run dev:qml` | |
| Follow the desktop log | `npm run dev:logs:follow` (`dev:logs` prints the end) | |
| Stop the app this checkout launched | `npm run dev:stop` | |
| Checks before a PR | `npm run check:fast`, then `npm run check:pre-pr` | |
| Native tests | `npm run test:native` (add `-- -R <regex>` to build and run only those; `-- --with-app` also builds the app in the same directory) | `test:library-index` runs the Library index tests |
| Verify an exact commit in a separate incremental worktree | `npm run verify -- <commit> -R <regex>`, or `-- <commit> --full` for app, tests, QML types and smoke ([AGENTS.md](../AGENTS.md#verify-on-a-machine)) | |
| See which CI jobs a change gets | `npm run ci:scope -- --event pull_request --base origin/main` | |
| Validate or run an Agent harness file ([agents/README.md](../agents/README.md)) | `npm run harness -- validate <file>` or `npm run harness -- run <file> --library <folder>` | |
| Check the example harness with real models (random fixture, pass/fail per run) | `npm run harness:acceptance -- --allow-paid --max-spend 1.50` | paid; uses the OpenAI connection saved in Archivist. `-- --scripted` runs the same check free, against a scripted server |
| Desktop smoke check | `npm run smoke` | |
| Check installed language tools | `npm run lsp:doctor` | |
| Install optional language tools | `npm run lsp:install` | |
| Diagnose editor language features in the running app | `npm run diagnose:language-support` (add `-- --port N` for an app this checkout didn't start) | |
| Report Library preparation (stages, keyword and semantic progress, spending ledger) without names, paths or text | `npm run diagnose:preparation` (add `-- --db <file>` for another database, `-- --json` for JSON); saved to `runtime/logs/preparation-diagnostic.txt` | |
| Regenerate QML type metadata | `npm run qml:types` | |
| Package the macOS app | `npm run package:mac` | |
| Remove dependencies and build output | `npm run clean` | |

Save your work before using the QML watcher. It restarts the app and can reset focus and scroll position. Restart with `npm run dev` after changing C++, CMake, or the web editor. The [language test lab](../language-test-lab/README.md) contains intentional errors for checking editor diagnostics. The diagnostic finds this checkout's app from the address it logged in `runtime/logs/frontend.log` (the IDE host uses port 3334, `ARCHIVIST_IDE_PORT`, or a free port when 3334 is taken), and says so when the app isn't running or another checkout owns the port.

## Isolated profiles

Set `ARCHIVIST_PROFILE_DIR` to a folder to run the app with nothing of yours: the database, settings (an INI file), unsaved-edit recovery, imported themes, caches, logs and the PID file all live under it, and saved API keys go to that profile's own encrypted vault. It never falls back to your real profile.

```sh
ARCHIVIST_PROFILE_DIR=/tmp/archivist-try npm run dev
```

`npm run smoke` and the UI Lab create a throwaway profile this way on every run. Delete the folder to start over. To point only the database somewhere else, use `ARCHIVIST_DB_PATH` (see below); to move only logs, use `ARCHIVIST_RUNTIME_DIR`.

### Developer profiles and synthetic users

`npm run dev:profile` keeps named disposable profiles in `runtime/dev-profiles/` for trying sign-in and profile switching without touching your own data or Auth0. In a development build, a profile made this way signs in with synthetic users instead of Auth0, and you choose the outcome:

```sh
npm run dev:profile -- create team                 # synthetic users alice, bob and carol
npm run dev:profile -- seed team                   # one local profile per user, already associated
npm run dev:profile -- auth team expired --as bob  # signed-in, expired, denied or offline
npm run dev:profile -- run team                    # npm run dev inside the profile
npm run dev:profile -- reset team                  # wipe it and start over
```

Run another profile to switch between them; switch the local profiles inside one in Settings > Account. Release builds contain none of the simulated sign-in code. See [Identity](../frontend/src/Core/Domains/Identity/IDENTITY.md) for accounts, local profiles and the Auth0 setup.

## Fonts

The app bundles one font, the Seti icon font (`frontend/qml/App/Icons/Assets/fonts/seti.ttf`), generated with the icons (see [Vendored icons](#vendored-icons)). Text uses system fonts chosen in [Theme.qml](../frontend/qml/App/Theme/Theme.qml): SF on macOS, Segoe UI Variable on Windows and Noto Sans on Linux, with Menlo or the system `monospace` for code. On a minimal Linux install, add `fonts-noto-core` so chat text doesn't fall back to a bitmap face. Use the Theme's size tokens, never pixel sizes (see [Typography](#typography)).

## The editor bundle and language tools

The editor and terminal are a small web app (Monaco and xterm) in [IdeHost/Web](../frontend/qml/App/Workbench/IdeHost/Web), built by Vite into `frontend/dist/ide`. `npm run dev` and `npm run build` rebuild it only when its inputs change (its sources, the package files, the build script or the Node major version) and reuse it otherwise. After changing only TypeScript in `IdeHost/Web`, `npm run dev` picks it up; `npm run build:ide` forces a rebuild if the cached one looks wrong. `npm run check:ide -w frontend` typechecks it.

Language features in the editor come from language servers on your machine. `npm run lsp:doctor` lists what's installed, `npm run lsp:install` installs the pinned npm-based ones, and `lsp:check`, `lsp:update` and `lsp:set` manage the pins. Missing native servers (clangd, rust-analyzer and so on) only turn off features for that language.

## What Node still does

The app itself runs without Node: the native core opens SQLite and runs the AI and IDE services in process. Node 24 is still needed to develop it, for:

- building the editor bundle (Vite and TypeScript);
- the launcher, build and test wrappers in `scripts/` (`npm run dev`, `build`, `test:native`, `smoke`, `doctor`);
- the checks (`check:fast`, typography, icons, migrations, the script tests) and the Observatory and UI Lab;
- the optional npm-based language servers.

The old Express server is gone; [legacy-backend.md](legacy-backend.md) says where its source is in git history.

## Where to make a change

[ARCHITECTURE.md](ARCHITECTURE.md) has the layers, the main behaviour paths with their tests, storage ownership and a glossary. In short:

| If you're changing… | Start here |
| --- | --- |
| Startup and connections between services | [main.cpp](../frontend/src/main.cpp) |
| Panels, docking, and chat presentation | [Workbench](../frontend/qml/App/Workbench) and the [workspace model](../frontend/src/Core/Domains/Workspace/README.md) |
| UI state and actions | [App stores](../frontend/src/App/Domains) |
| What an Agent is, its editor, personality tuning and how its instructions are compiled | [Agents](../frontend/src/Core/Domains/Agents/AGENT_MODEL.md) |
| Designing agents and swarms (canvas, YAML, inspector, tests) | [Agent and Swarm Studio](../frontend/src/Core/Domains/Studio/STUDIO.md) |
| AI requests and evidence selection | [Context assembly](../frontend/src/Core/Domains/Context/CONTEXT_ASSEMBLY.md), [retrieval](../frontend/src/Core/Domains/Retrieval/RETRIEVAL.md), and [AI tools](../frontend/src/Core/Domains/AI/AI_TOOLS.md) |
| Wiki claims and background maintenance | [Knowledge](../frontend/src/Core/Domains/Knowledge/KNOWLEDGE.md) and [Librarians](../frontend/src/Core/Domains/Knowledge/LIBRARIAN.md) |
| Sign-in, accounts and local profiles | [Identity](../frontend/src/Core/Domains/Identity/IDENTITY.md) |
| Hats, the person's preferences and learned user knowledge | [Hats and user intelligence](../frontend/src/Core/Domains/UserIntelligence/USER_INTELLIGENCE.md) |
| Persistent memory from conversations | [Memory](../frontend/src/Core/Domains/Memory/MEMORY.md) |
| Editor and terminal | [Web UI](../frontend/qml/App/Workbench/IdeHost/Web) and [native IDE host](../frontend/src/Core/Domains/Ide) |
| Database and migrations | [Native database](../frontend/src/Core/Database) and its [migrations](../frontend/src/Core/Database/Migrations/README.md) |

The native core owns the schema; the old server's migrations are frozen at version 24. Preserve existing `backend/data` and `backend/.env` files.

### Which database the app opens

The first match wins ([database_location.h](../frontend/src/Core/Support/database_location.h)):

1. `ARCHIVIST_DB_PATH`, when set.
2. `archivist.db` in the active local profile's folder, when a profile other than the default one is active (Settings > Account; see [Identity](../frontend/src/Core/Domains/Identity/IDENTITY.md)).
3. `archivist.db` inside the test profile, when `ARCHIVIST_PROFILE_DIR` is set. A profile never falls back to your own database.
4. `backend/data/archivist.db` in this checkout, in a development build, and only if that file already exists. This keeps the database an older setup created there.
5. `archivist.db` in the operating system's app data folder (`~/Library/Application Support/Archivist/Archivist` on macOS, `~/.local/share/Archivist/Archivist` on Linux, `%APPDATA%\Archivist\Archivist` on Windows). A fresh checkout uses this one.

The app never moves, copies or deletes a database to follow this rule, and never copies keys. When another Archivist database exists that the rule passed over, or `ARCHIVIST_DB_PATH` points outside a test profile, the app log says so at startup. Run `archivist-qt --database-location` (for example `build/frontend-debug/archivist-qt --database-location`, or `…/archivist-qt.app/Contents/MacOS/archivist-qt --database-location` on macOS) to print the choice, the reason and any unused databases, without opening anything.

Settings follow a fixed order too. The OpenAI key comes only from the key saved in Settings, which Archivist keeps encrypted in the profile's database ([credential vault](../frontend/src/Core/Support/CREDENTIAL_VAULT.md)); `OPENAI_API_KEY` and `.env` files no longer supply keys, except that a disposable test profile (`ARCHIVIST_PROFILE_DIR`) still takes `OPENAI_API_KEY` from the environment for fixtures. The OpenAI base URL comes from `OPENAI_BASE_URL`, then that `.env` file, then the public API. The local model URL comes from `ARCHIVIST_LOCAL_AI_URL`, then the app's saved URL, then the default. For the checkout database the `.env` file is `backend/.env`; for the other locations it is the folder above the database's folder, which normally has no `.env`. That lookup is older than this rule and is unchanged; `--database-location` shows the file it reads. **Settings > AI Providers** shows where the key in use comes from and never shows a key.

## Check your work

Two commands cover the repository's checks. They work the same from PowerShell, cmd, and macOS or Linux shells:

```sh
npm run check:fast     # everything except the desktop build: about 2 minutes
npm run check:pre-pr   # check:fast, then the app and native tests built once in build/frontend-test, QML types and the desktop smoke check
```

`check:fast` runs these in order:
1. Node version
2. IDE typecheck
3. Language tools. Missing pinned npm tools fail. Missing native language servers are only reported
4. Vendored icons. Fetches the pinned Seti theme the first time
5. Typography
6. Script tests
7. Observatory tests
8. Chat workspace
9. Gravity wells
10. Migrations: the manifest is valid and no shipped migration changed (`npm run check:migrations`)
11. Tutorials: every control and condition a lesson names still exists (`npm run check:tutorials`; see the [Tutorials README](../frontend/src/Core/Domains/Tutorials/README.md))
12. The cached IDE build
13. Whitespace checks on your working tree and on the commits since your branch left `origin/main` (use `--base <ref>` for another base)

The command stops at the first failure and shows its last output lines. Any step that changes a tracked file fails. The summary names each skipped step and skipped test with the reason. The full output goes to `runtime/logs/check-fast.log` (or `check-pre-pr.log`). Add `-- --follow` to stream it, or `-- --only <name>` to run some steps.

### Desktop smoke check

`npm run smoke` starts the built app the way a person would, but in a throwaway profile, and checks that it comes up:

1. It creates a fresh profile in the system temp folder (`archivist-smoke-*`) for settings, the database, logs, the Observatory and secrets. On macOS, a test profile never reads or writes your Keychain.
2. It starts the app with no `ARCHIVIST_*` overrides and no provider credentials (`OPENAI_*`, `ANTHROPIC_*` and any `*_API_KEY`). It prints the names it cleared, never the values. The database sits one folder down in the profile, so the app's `backend/.env` lookup finds nothing either. The IDE host gets a free port.
3. The UI Lab driver waits for the workspace window, then seeds a tiny Library (three notes and one short conversation) in the profile.
4. While the app runs, the harness asks the IDE host for `/api/health` and `/ide/`.
5. After the app quits, it reads the profile's database and checks that your own profile did not change: `backend/data`, and the app's data, settings and cache folders for your OS.

Each check has a time limit. A failing run names the check that failed, gives a hint for known startup problems (no display, missing WebEngine pieces, a missing IDE bundle, a database error) and shows the end of the app log. The log is kept at `runtime/logs/smoke.log`, and the profile is deleted. Add `-- --keep` to keep the profile, `-- --repeat 2` to prove two runs share nothing, or `-- --app <path>` to test another build. On Linux without a display, set `QT_QPA_PLATFORM=offscreen` or use `xvfb-run`.

If another copy of Archivist is open while the smoke check runs, it may change your profile and fail the last check. Close it and run again.

The smoke check never clicks through the app. Opening a file in the editor and using the terminal are still manual checks.

To run individual checks while you work:

```sh
npm run test:native
npm run check:ide -w frontend
npm run test:observatory
node scripts/test-chat-workspace.mjs
node scripts/test-gravity-wells.mjs
```

Every native test that links the core starts in a throwaway profile ([`test_profile_guard.cpp`](../frontend/tests/support/test_profile_guard.cpp)): API keys go to that profile's own vault and other secrets to its settings file, never your Keychain, Credential Manager or keyring, and `OPENAI_API_KEY` and `OPENAI_BASE_URL` from your shell are dropped. A test that talks to a provider starts its own fake server.

To change the schema, add a migration as described in the [migrations README](../frontend/src/Core/Database/Migrations/README.md), then run `npm run check:migrations` and the native tests. Shipped migrations are frozen: `core-database-test` and `check:migrations` compare their bytes with `frontend/tests/fixtures/migrations-baseline.json`.

**What happens at startup.** Before the app opens the database for writing, it checks the bundled manifest (valid JSON, versions 1 to N with no gaps or repeats, `latestVersion` matching, every SQL file present) and reads the database's schema version read-only. A database newer than the build is refused and left exactly as it was; the error says which versions are involved. Each migration then runs in its own transaction. If one fails, that migration is rolled back, the ones before it in the same start stay applied, and the error names the version the database is left at. Fix the cause and start again: the next start continues from that version.

## Vendored icons

`npm run icons:check` confirms that the vendored icons and Seti registry match the generator. It is read-only and fails without changing files when an input is missing or the output differs. `npm run check:pre-pr` runs the same check.

Run `npm run icons:vendor` to regenerate after changing the icon manifest or `scripts/vendor-icons.mjs`. It replaces only generated files and leaves hand-drawn icons alone. It also refuses to overwrite uncommitted edits unless you pass `-- --force`. `npm run test:icons` covers these rules with fixtures. Keep [THIRD_PARTY_ICONS.md](../frontend/qml/App/Icons/THIRD_PARTY_ICONS.md) in sync with every vendored source.

Building and running the app uses the committed icons and needs no editor. Checking or regenerating them needs the Seti theme pinned in `scripts/icon-inputs.json` (VS Code 1.151.0). The scripts look in `ARCHIVIST_SETI_THEME_DIR` if it's set, then in the copy that `npm run icons:fetch-seti` downloads into `build/icon-inputs/`, then in standard VS Code, Cursor and VSCodium installs. A copy whose checksums differ from the pin fails with both checksums. On CI or any machine without VS Code, run `npm run icons:fetch-seti` first. Behind a proxy, prefix it with `NODE_USE_ENV_PROXY=1`. To adopt a newer Seti theme, run `npm run icons:vendor -- --allow-unpinned-seti` with `ARCHIVIST_SETI_THEME_DIR` pointing at it, then update the version and checksums in `scripts/icon-inputs.json` and THIRD_PARTY_ICONS.md.

## Typography

Use the Theme's size tokens (`textCaptionSize`, `textMetadataSize`, `typeLabel`, `typeBody` and so on) for font sizes. Don't use `typeSize(number)` or literal pixel sizes. `npm run check:typography` fails on a new `typeSize(number)` call beyond `scripts/typography-legacy-baseline.txt`, or on any literal `font.pixelSize`/`font.pointSize`. Don't regenerate the baseline to make it pass. Only lower an entry after removing calls, or move one with its code. `npm run test:typography` checks that the audit still catches violations.

`npm run clean` removes dependencies and build output but keeps `package-lock.json`, so `npm ci` afterwards reproduces the same tree.

## Troubleshooting

| Symptom | Likely cause and fix |
| --- | --- |
| CMake can't find Qt, or a Qt module | Point `ARCHIVIST_QT_PREFIX` at the Qt kit (for example `~/Qt/6.8.3/macos`). `npm run doctor` names the missing module |
| CMake finds an old Qt (6.4 on Ubuntu) | Same: the system Qt is too old. Set `ARCHIVIST_QT_PREFIX` to a 6.8+ kit |
| `SQLite3 ... FTS5` error | Install a SQLite built with FTS5 (`libsqlite3-dev`, Homebrew `sqlite`, vcpkg `sqlite3[fts5]`) |
| The build folder was configured elsewhere | It is reconfigured automatically; to force it, `node scripts/native-config.mjs configure debug --fresh` |
| The editor panel says the web bundle is missing | `npm run build:ide`, then restart |
| No window on Linux, or `xcb` plugin errors | Install `libxcb-cursor0` and the packages under [Linux desktop](platforms.md#linux-desktop); headless, use `xvfb-run -a` |
| WebEngine won't start as root (containers) | `QTWEBENGINE_DISABLE_SANDBOX=1` |
| The app opened a different database than expected | `build/frontend-debug/archivist-qt --database-location` prints the choice and why |
| A lesson can't find a control | The card says so and offers Continue. If a lesson points at a control that was renamed, `npm run check:tutorials` names it |
| Chat says no API key | Open Settings > AI Providers (Cmd+, or Ctrl+,) and paste a key, then confirm after the check passes. It is saved once, encrypted, and survives restarts and rebuilds. `OPENAI_API_KEY` and `backend/.env` are no longer read for keys |
| Settings says the vault key file is missing | `credential-vault.key` beside the database was deleted or moved. Paste the key again; see [the credential vault](../frontend/src/Core/Support/CREDENTIAL_VAULT.md#when-something-is-wrong) |
| Key check says Offline | No answer within 5 seconds. Check the connection or `OPENAI_BASE_URL`, then Retry; the key in use is unchanged |
| `npm run dev:stop` didn't stop a second checkout's app | By design: each checkout stops only its own app |
| A check fails and the output is cut off | The full log is in `runtime/logs/check-fast.log` (or `check-pre-pr.log`) |
| Something else | `npm run dev:logs` for the app log; logs are in the folder `node scripts/runtime-paths.mjs` prints |

## Investigate a slow build or UI interaction

Use `npm run observatory:build` to capture build timings or `npm run observatory:cpp-profile` to inspect slow C++ files with Clang.

**Precompiled headers.** Debug builds precompile the Qt and standard headers most files use ([stable_pch.h](../frontend/src/App/Services/stable_pch.h)). Only add headers there that rarely change: editing it rebuilds everything. To measure their effect, turn them off in the existing build folder with `cmake -DARCHIVIST_DEBUG_PCH=OFF build/frontend-debug`, do one full `npm run build`, then compare incremental builds of the same change with it off and back on (`-DARCHIVIST_DEBUG_PCH=ON`).

For UI timings, run `npm run observatory:ui` on macOS or open **Observatory Here** from a panel menu. See the [Observatory guide](../scripts/observatory/README.md) for recording, baselines, and the dashboard.

## See what the model received

When a reply looks uninformed, read the request before changing prompts. Put a recording proxy in front of a **local** OpenAI-compatible server (llama.cpp, Ollama) on a disposable profile:

```sh
npm run observatory:provider-capture -- --upstream http://127.0.0.1:8091/v1 --port 8190 --out /tmp/capture
ARCHIVIST_PROFILE_DIR=/tmp/archivist-profile ARCHIVIST_LOCAL_AI_URL=http://127.0.0.1:8190/v1 npm run dev
```

Each request is kept whole in `NNNN-request.json` (system text, evidence, memories, history, tools), its streamed answer in `NNNN-response.txt`, and one summary line per request in `index.jsonl` (roles and sizes, tool names). It refuses any upstream that isn't on this computer, because it records everything the app sends; use synthetic data. The UI Lab's provider proxy ([ai-provider.mjs](../scripts/observatory/ai-provider.mjs)) keeps only counts.

## Run an intelligence experiment

`npm run lab -- capabilities` lists what can vary and how it is measured, and `npm run lab -- run lab/experiments/evidence-retrieval.yaml` runs the example (scripted models, no API key, about 15 s). The same experiments run from the **Intelligence Lab** panel (Studio menu, a panel's **Intelligence Lab Here**, or Ctrl+Alt+Shift+L). Records go to `$ARCHIVIST_LAB_DIR`, else the Observatory folder's `lab/`. See the [Lab guide](../frontend/src/Core/Domains/Lab/LAB.md) for experiment files, limits and the AI-facing commands. `npm run lab:acceptance` runs the Lab's acceptance scenarios (verdicts, an incomplete run, an isolation regression, concurrent exhaustion, cancelling during judging, crash recovery, reproducibility and the AI command-line flow) with scripted models in temporary folders, about a minute; `-- 3 7` runs only those. `npm run lab -- perf --check-budgets` measures memory storage, retrieval, context assembly, formation and curation at 1,000, 10,000 and 100,000 synthetic memories in disposable profiles (about 5 minutes; `--scales 1000` for a quick pass) and fails when a measurement is over its budget ([Performance benchmark](../frontend/src/Core/Domains/Lab/LAB.md#performance-benchmark)).
