# Platforms

Archivist is developed on macOS. CI checks Ubuntu on every pull request, and macOS and Windows on platform-sensitive pull requests, after every merge and nightly. [Development](development.md#quick-start) has the quick start for each. This page lists the systems we test on and what each one needs. Run `npm run doctor` to see what your machine has and how to fix anything that's missing. It's read-only: it installs nothing and writes only to a temporary directory.

These are initial test targets, not a list of supported systems. Other versions may work, but nobody has checked them yet.

## Forge

Forge uses the same compiler and SQLite setup plus Qt Core, Gui, Quick, Quick Controls, Quick Dialogs, Shapes, SVG and Test. Install the Qt runtime plugins including SVG and offscreen. Linux distribution builds with no existing plugin RUNPATH may need `patchelf` on PATH at configure time. Use the Qt SDK for portable deployment. System Qt builds can retain system library dependencies.

| Platform | Default Forge install | Verification |
| --- | --- | --- |
| Linux | `~/.local/opt/archivist-forge/bin` and an XDG application entry | Debian 13, Qt 6.8.2, offscreen window and CLI |
| macOS | `~/Applications/archivist-forge.app`, CLI in Contents/MacOS | Local ad hoc signature, awaiting OS verification |
| Windows | `%LOCALAPPDATA%/Programs/Archivist Forge` | Awaiting OS verification |

For a release check, run [the installation and rehearsal](../forge/GUIDE.md) with disposable profiles, verify both launchers and confirm the package opens away from the development checkout. Check a failed migration and a rollback. The POSIX process-interruption test requires a separate Windows exercise.

## Test targets

| | macOS | Ubuntu | Windows |
| --- | --- | --- | --- |
| System | macOS on Apple silicon | Ubuntu 24.04 x64 | Windows 11 x64 |
| Compiler | Apple Clang (Xcode Command Line Tools) | GCC 13 | MSVC 2022 (Visual Studio 17) |
| Qt | Homebrew `qt`, 6.8+ | Qt Online Installer 6.8+ (`gcc_64`). Ubuntu's own packages are 6.4 | Qt Online Installer 6.8+ (`msvc2022_64`) |
| SQLite with FTS5 | Homebrew `sqlite` or the system library | `libsqlite3-dev` | vcpkg `sqlite3[fts5]` or equivalent |
| Status | Builds, native tests and the smoke check pass in CI (macOS 15). Used day to day on Zach's Mac | Builds, native tests and the smoke check pass in CI under Xvfb and in a container. Not yet run on a physical desktop | Builds, native tests, the smoke check and `check:fast` pass in CI (Windows Server 2025). Builds, native tests and the smoke check also pass on a Windows 11 desktop (Zach's PC, 2026-12-22) |

## Requirements

`npm run doctor` checks each of these.

| Requirement | Why | Minimum |
| --- | --- | --- |
| Node and npm | IDE bundle, scripts and checks | Node 24 (`.nvmrc`), npm 10 |
| Git | Checks compare against the working tree | any recent |
| Python 3 | The typography check | 3.8 |
| CMake | Native configure | 3.24 |
| Ninja | Native build generator | any recent |
| C++ compiler | Native build | C++20 |
| SQLite | Core database, linked by `find_package(SQLite3)` | with FTS5 |
| Qt | Desktop app | 6.8 with Network, Pdf, Quick, QuickControls2, QuickDialogs2, WebChannel, WebEngineQuick. Native tests also need Test |

The doctor finds SQLite and Qt with a small CMake project that uses the same `find_package` calls as `frontend/CMakeLists.txt`. That means it reports the library and Qt a real configure would use. For SQLite, it runs a test program that creates an FTS5 table, so it checks the library the build actually links, not just the headers.

## Configuring native builds

Every native build goes through `scripts/native-config.mjs`. That covers `npm run build`, `npm run test:native`, `scripts/qt-configure` and `scripts/package-mac`. It has three configurations, and each gets its own folder under `build/`, outside the source tree:

| Configuration | Folder | Build type |
| --- | --- | --- |
| `debug` | `build/frontend-debug` | Debug, the app you run during development |
| `test` | `build/frontend-test` | Debug with `ARCHIVIST_BUILD_TESTS=ON` |
| `release` | `build/frontend-release` | Release, with repository paths off |

It reads these optional settings from the environment. Nothing machine-specific is committed.

| Setting | Effect |
| --- | --- |
| `ARCHIVIST_QT_PREFIX` | Qt kit folder, searched first. Example: `~/Qt/6.8.3/gcc_64` |
| `CMAKE_PREFIX_PATH` | Additional search prefixes |
| `ARCHIVIST_NO_HOMEBREW=1` | On macOS, stop adding `brew --prefix` (added by default) |
| `CMAKE_TOOLCHAIN_FILE` | A toolchain file, such as vcpkg's |
| `CXX` | The C++ compiler for a fresh configure |
| `ARCHIVIST_CMAKE_GENERATOR` | Generator, Ninja by default. Multi-config generators such as Visual Studio build in `Debug/` or `Release/` subfolders and get `--config` automatically |

```sh
export ARCHIVIST_QT_PREFIX="$HOME/Qt/6.8.3/gcc_64"   # Linux
export ARCHIVIST_QT_PREFIX="$HOME/Qt/6.8.3/macos"    # macOS without Homebrew
npm run doctor && npm run build
```

```powershell
$env:ARCHIVIST_QT_PREFIX = "C:\Qt\6.8.3\msvc2022_64"
npm run doctor
```

A build folder is reused only if it was configured for this checkout's path, with the same generator, build type, compiler and toolchain. If any of those differ, the folder is deleted and configured fresh, with a message saying why. Moving the checkout or switching compilers is safe. A change to the search prefixes reconfigures in place, without a full rebuild. To start over by hand, run `node scripts/native-config.mjs configure debug --fresh` (or `test`/`release`). `describe debug` prints the exact CMake arguments.

No real AI provider key and no editor installation are needed to build or test. Optional language servers for the embedded editor are checked separately by `npm run lsp:doctor`.

## Where the app finds its web files

The app serves two folders of web files from its local IDE host: the IDE bundle (Monaco, its workers and xterm, built into `frontend/dist/ide` by `npm run build:ide`) and the Observatory page. On every platform it looks in this order and uses the first folder that has an `index.html`:

| Order | Folder | Used by |
| --- | --- | --- |
| 1 | `ARCHIVIST_IDE_DIST` / `ARCHIVIST_OBSERVATORY_PAGE` | an explicit override, used even if it is empty |
| 2 | `<app>/../Resources/ide` | the macOS bundle (`Contents/Resources`) |
| 3 | `<app>/resources/ide` | a staged build (Linux, Windows) and a Windows install |
| 4 | `<app>/../share/archivist/ide` | a Linux install (`bin/` and `share/archivist/`) |
| 5 | `frontend/dist/ide` in this checkout | dev builds only (`ARCHIVIST_USE_REPOSITORY_PATHS=ON`) |

`<app>` is the folder holding the executable, so the working directory never matters. Dev builds don't stage anything and keep reading the Vite output in the checkout. A build with repository paths off, such as the `release` configuration, copies both folders next to the app after each build. If `frontend/dist/ide` is missing, that build stops and says to run `npm run build:ide`. `cmake --install` uses the same layout. When no folder has the bundle, the app logs `[IDE] Web bundle not found` with every folder it checked, and the editor panel's page says the same.

## Linux desktop

Tested on Ubuntu 24.04 x64. Besides Node, CMake, Ninja and a C++20 compiler, the app needs:

| Need | Ubuntu package or source | Notes |
| --- | --- | --- |
| Qt 6.8+ with WebEngine, WebChannel, Pdf, Positioning | Qt Online Installer or `aqt` (`linux_gcc_64`, modules `qtwebengine qtwebchannel qtpositioning qtpdf`) | Ubuntu's own Qt is 6.4. conda-forge's `qt6-main` with `qt6-webengine` (6.10.2) also works: point `ARCHIVIST_QT_PREFIX` at the environment |
| SQLite with FTS5 | `libsqlite3-dev` | `npm run doctor` checks FTS5 by running it |
| Saving the account sign-in | `libsecret-1-dev`, and a running keyring (GNOME Keyring, KWallet or KeePassXC's Secret Service) | optional at build time: without it CMake warns and the sign-in lasts only for the session. API keys don't need it (they use the [credential vault](../frontend/src/Core/Support/CREDENTIAL_VAULT.md)). With conda-forge Qt, install `libsecret` and `glib` into the same environment so only one GLib is loaded |
| Terminal (PTY) | glibc's `libutil` | linked automatically. `forkpty` lives there |
| X11 and xcb | `libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-shape0` | without `libxcb-cursor0` the xcb plugin does not load (Qt 6.5+) |
| OpenGL and fonts | `libgl1-mesa-dev libegl1 libfontconfig1` | |
| WebEngine runtime | `libnss3 libxcomposite1 libxdamage1 libxrandr2 libxtst6 libxshmfence1 libasound2t64 libdbus-1-3` | |
| A display for headless machines | `xvfb xauth` | `xvfb-run -a -s "-screen 0 1440x900x24" npm run smoke` |

The debug app is `build/frontend-debug/archivist-qt`. `npm run dev` and `npm run smoke` find it there. WebEngine refuses to start as root with its sandbox on. That only happens in containers, where `QTWEBENGINE_DISABLE_SANDBOX=1` turns the sandbox off. `QT_QPA_PLATFORM=offscreen` runs without any display, but only a real or virtual X display exercises the xcb and GL paths the desktop uses.

`npm run smoke` covers startup end to end: a ready window, the IDE bundle (Monaco, its worker and xterm), and a real shell through the terminal socket (`echo`, resize, `exit`). It also checks storage isolation. Typing in the editor is still a manual check.

## Windows desktop

Tested on Windows 11 x64 and on GitHub's Windows Server 2025 runner, which uses the same steps. Work in a **Developer PowerShell for VS 2022**, so MSVC, CMake and Ninja are on `PATH`.

| Need | Source | Notes |
| --- | --- | --- |
| MSVC, CMake, Ninja | Visual Studio 2022 or its Build Tools, with "Desktop development with C++" and "C++ CMake tools for Windows" | the Developer PowerShell puts all three on `PATH` |
| Qt 6.8+ `msvc2022_64` with WebEngine, WebChannel, Pdf, Positioning | Qt Online Installer, or `aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtwebengine qtwebchannel qtpositioning qtpdf` | set `ARCHIVIST_QT_PREFIX` to the kit, for example `C:\Qt\6.8.3\msvc2022_64` |
| SQLite with FTS5 | `vcpkg install "sqlite3[fts5]:x64-windows"` | point `CMAKE_TOOLCHAIN_FILE` at vcpkg's `scripts\buildsystems\vcpkg.cmake`, and put `installed\x64-windows\bin` on `PATH` so the tests and the doctor's FTS5 probe find `sqlite3.dll` |
| Symlink tests | Developer Mode, or an elevated shell | without it Windows makes no symlinks and those cases adjust, as in [Platform exceptions](#required-checks) |

```powershell
$env:ARCHIVIST_QT_PREFIX = "C:\Qt\6.8.3\msvc2022_64"
$env:CMAKE_TOOLCHAIN_FILE = "$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake"
$env:PATH = "$env:VCPKG_ROOT\installed\x64-windows\bin;$env:PATH"
npm ci; npm run doctor; npm run dev
```

The terminal uses `pwsh`, then `powershell`, then `%ComSpec%`. `npm run dev` and `npm run smoke` set `QT_FORCE_STDERR_LOGGING=1`, so the app's log reaches the terminal.

## Continuous integration

`.github/workflows/ci.yml` runs only when started by hand (Actions > CI > Run workflow); nothing runs on pull requests, pushes, tags or a schedule. Changes are verified locally: `npm run verify` on the Mac and the PC (see [AGENTS.md](../AGENTS.md#verify-on-a-machine)) and the focused tests plus `check:fast` on Linux. A manual run tests all three systems and is kept for a later compatibility pass. The table describes such a run.

| Job | When | What it runs |
| --- | --- | --- |
| Scope | always (seconds) | `scripts/ci-scope.mjs` decides which jobs the change needs (below) |
| Portable checks (Ubuntu) | always | `npm ci`, then `check:fast`, including whitespace on the PR's commits |
| Native build and tests (Ubuntu) | unless the change is only docs or portable script tests | Qt 6.8.3, doctor, IDE bundle, then `native-test.mjs --with-app`: the app and every test compile once in `build/frontend-test` with ccache, CTest runs them in parallel with a 300 s per-test limit; QML type check; `smoke --repeat 2` under Xvfb |
| Portable checks and native build and tests (macOS, Windows) | every manual run | the same on macOS 15 and Windows Server 2025 (MSVC, SQLite from vcpkg). On Windows a failed build lists every compile error by file, and a failed test is rerun alone (at most a minute) to print its QtTest report |
| CI result | always | fails when any job that ran failed or was cancelled |

**What counts as platform-sensitive** (`npm run ci:scope` shows the decision and reasons; it starts no hosted job, it tells the author to run `npm run verify` on the Mac and the PC): files named for a platform (`*_mac*`, `*_windows*`, `*_posix*`, `.mm`, entitlements), packaging, CI files, CMake, `package.json` and the lockfile, the build and verification scripts, `frontend/src/Core/Database/` (migrations and data integrity), anything about secrets, permissions, security, profiles, processes, terminals or paths, and any changed file that branches on the OS (`Q_OS_*`, `_WIN32`, `__APPLE__`, `process.platform`). Verify those on the Mac and the PC before merging.

**Speed.** A new push cancels the run it supersedes. Compiles persist between runs in ccache (`hendrikmuhs/ccache-action`, 500 MB per system); MSVC builds use embedded debug info (`/Z7`) so they can be cached. Qt and npm packages are cached. Jobs have bounded timeouts (scope 5 min, portable 15, native 45, each smoke 10, Windows diagnostics 10 to 15).

CI pins Qt 6.8.3, the oldest version Archivist supports. Each job uploads its logs when it fails. No secrets or AI provider keys are used.

### Required checks

No check is required while CI runs only by hand. If automatic CI comes back, require one check: **`CI result`**. It depends on every other job, passes when each one succeeded or was not needed, and fails when any job that ran failed or was cancelled; no job and no step has `continue-on-error`, so nothing can fail quietly. Requiring the per-system jobs instead would leave PRs waiting for macOS and Windows checks that automatic runs never start.

The jobs it sums up keep their names: `Portable checks (Ubuntu|macOS|Windows)` and `Native build and tests (Ubuntu|macOS|Windows)`.

| Job | Tests | Smoke | Last recorded (2026-12-22, PR 201) |
| --- | --- | --- | --- |
| `Portable checks (Ubuntu)` | `check:fast` | none | pass |
| `Portable checks (macOS)` | `check:fast` | none | pass |
| `Portable checks (Windows)` | `check:fast` | none | pass; Observatory 245 passed, 0 failed, 2 skipped (Clang traces, see below) |
| `Native build and tests (macOS)` | 54 of 54 CTest programs | 2 runs | 54 passed, 0 failed, 0 skipped; smoke 2/2 |
| `Native build and tests (Ubuntu)` | 54 of 54 | 2 runs under Xvfb | 54 passed, 0 failed, 0 skipped; smoke 2/2 |
| `Native build and tests (Windows)` | 54 of 54 | 2 runs | 54 passed, 0 failed, 0 skipped; smoke 2/2 |

`npm run test:native` prints one line per run, `Native tests: P passed, F failed, S skipped (of N registered)`, so a test that stops being registered or starts skipping shows up as a changed total. `check:fast` ends with the list of skipped tests and their reasons.

**Platform exceptions.** These differ on purpose; each is asserted, not skipped:

| Behaviour | macOS and Linux | Windows |
| --- | --- | --- |
| Private files (settings, AI access file, copied files) | mode 0600 checked bit for bit | owner read/write only, since Windows has no group or other bits |
| Symlink tests | `std::filesystem::create_symlink` | same call; needs Developer Mode or an elevated shell on a personal PC (CI runners allow it). The error is only asserted off Windows |
| Stored API keys | Encrypted vault in the profile's database; owner-only (0600) master key file. No keyring, no prompts | Same vault; the key file relies on the profile folder's per-user ACL |
| Stored account sign-in | Keychain (macOS), Secret Service via libsecret (Linux); never plain text. An older plain copy is moved on first read | Credential Manager. Tests use a fake store and never touch any of these |
| Terminal shell | `$SHELL`, then `/bin/zsh` or `/bin/bash` | `pwsh`, then `powershell`, then `%ComSpec%`, through ConPTY |
| Test output | stdout | each test is a console program (`WIN32_EXECUTABLE FALSE`); on failure CI reruns it with `-o file,txt` because QtTest otherwise reports to the debugger |
| App log during the smoke | stderr | stderr only because the smoke sets `QT_FORCE_STDERR_LOGGING=1` |
| Cancelling an Observatory test job | `SIGINT` to the job's runner | the runner polls for `jobs/<id>/cancel-requested`, because `process.kill` on Windows ends a process at once. The runner's command line comes from CIM instead of `ps` |
| Script-test stand-ins | POSIX shell scripts and process groups | 5 script tests skip, each naming why (launcher, doctor and audit stand-ins are shell scripts; process groups are POSIX). The Windows paths they cover run in the native job and the smoke |
| Clang `-ftime-trace` tests (Observatory) | run when `clang++` can compile the standard library | the runner's LLVM 20 is older than its MSVC headers accept (STL1000), so the 2 tests skip with that reason. They run on a machine with a matching Clang |

Some test cases skip themselves by design: the language-server "missing" case when every server is installed, the Git cases without `git`, the Observatory build case without a development build and Node, and the tool-contract case while re-recording its fixture (`ARCHIVIST_UPDATE_TOOL_CONTRACTS`). A skipped case still lets its program pass, so the totals above count programs; a case-level skip shows only in that program's own output.

**What a failure looks like.** A failing step turns its job red and the PR's check list shows it. For example, the first Windows smoke ([run 50078853819](https://github.com/Indicaza/archivist/actions/runs/50078853819)) failed with `FAIL IDE host answered · no [IDE] Host listening line` and the app's last log lines, which led to the `QT_FORCE_STDERR_LOGGING` fix. A failing CTest program on Windows is rerun by the "Show failing tests (Windows)" step, which prints its QtTest report and exit code.

**Build times.** CI builds from a clean checkout with a cached Qt: about 2.5 minutes for `npm run build` on Ubuntu and Windows and under 2 minutes on macOS (Apple silicon). A warm `npm run build` with nothing changed took 46 s on the Linux container (most of it the IDE bundle check). A warm Windows build took 18 s on Zach's PC (PR 199). Warm builds on macOS: awaiting OS verification.

**Branch protection (proposal, for the owner).** `main` has no protection today. Require the `CI result` check on `main`, and require branches to be up to date before merging. Applying the rule is a repository setting and is left to the owner; the exact settings are in [Branch protection](#branch-protection).

### Branch protection

In GitHub: Settings → Rules → Rulesets → New branch ruleset (or Settings → Branches → Add rule), targeting `main`:

- Require a pull request before merging (approvals can stay at 0 while there are two maintainers).
- Require status checks to pass, with "Require branches to be up to date" on, and add the `CI result` check from [Required checks](#required-checks) exactly as written.
- Block force pushes and deletions.

Or with the GitHub CLI, as the owner:

```sh
gh api -X PUT repos/Indicaza/archivist/branches/main/protection --input - <<'JSON'
{
  "required_status_checks": { "strict": true, "contexts": ["CI result"] },
  "enforce_admins": false,
  "required_pull_request_reviews": null,
  "restrictions": null,
  "allow_force_pushes": false,
  "allow_deletions": false
}
JSON
```

A renamed job is a new check name: update the rule in the same PR that renames it, or every PR will wait for a check that never reports.

## Recorded runs

Add a row when you verify a platform. Include the doctor output summary.

| Date | System | Compiler | Qt | SQLite | Result |
| --- | --- | --- | --- | --- | --- |
| 2026-12-17 | Ubuntu 24.04 x64 (container) | GCC 13.3.0 | Ubuntu 6.4.2: too old, and Pdf, WebChannel, WebEngineQuick missing | 3.45.1, FTS5 | Doctor names the Qt problems. No desktop build |
| 2026-12-17 | Ubuntu 24.04 x64 (container, root) | GCC 13.3.0 | conda-forge 6.10.2 with WebEngine | 3.54.1, FTS5 | Doctor all ok. 36/36 native tests (offscreen). `npm run smoke -- --repeat 2` passes under Xvfb 1440x900x24 (xcb, Mesa GL) with `QTWEBENGINE_DISABLE_SANDBOX=1`: window ready in ~600 ms, Monaco/worker/xterm served, bash ran a command through the terminal socket |
| 2026-12-22 | Windows Server 2025 (GitHub runner) | MSVC 2022 | Qt 6.8.3 `win64_msvc2022_64` | vcpkg, FTS5 | `check:fast` passes (all steps; Observatory 245/0/2, script tests with 5 POSIX-only skips). 54/54 native tests, smoke 2/2 on the runner's desktop. Before this: Observatory 214 passed, 27 failed, 5 cancelled |
| 2026-12-22 | Windows 11 x64 (Zach's PC, desktop) | MSVC 19.44 (VS 2022 Build Tools) | Qt Online archive 6.8.3 `msvc2022_64` (via aqtinstall) | vcpkg 3.55.0, FTS5 | Doctor all ok. 53/53 native tests. `npm run smoke -- --repeat 2` passes on the desktop (window ready in ~2 s, pwsh through ConPTY). `npm run dev` opens the app. `check:fast` script tests still fail on Windows (layer imports, native config, smoke profile paths, typography, verify-vendored-icons): awaiting fixes |
| 2026-12-17 | macOS (Zach's Mac) | Apple Clang | Homebrew | Homebrew/system | Build and 35/35 native tests pass. Run `npm run doctor` to fill in versions |
