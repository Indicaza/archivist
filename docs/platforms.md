# Platforms

Archivist is developed on macOS. Linux and Windows are being brought up as part of M1. [Development](development.md#quick-start) has the quick start for each. This page lists the systems we test on and what each one needs. Run `npm run doctor` to see what your machine has and how to fix anything that's missing. It's read-only: it installs nothing and writes only to a temporary directory.

These are initial test targets, not a list of supported systems. Other versions may work, but nobody has checked them yet.

## Test targets

| | macOS | Ubuntu | Windows |
| --- | --- | --- | --- |
| System | macOS on Apple silicon | Ubuntu 24.04 x64 | Windows 11 x64 |
| Compiler | Apple Clang (Xcode Command Line Tools) | GCC 13 | MSVC 2022 (Visual Studio 17) |
| Qt | Homebrew `qt`, 6.8+ | Qt Online Installer 6.8+ (`gcc_64`). Ubuntu's own packages are 6.4 | Qt Online Installer 6.8+ (`msvc2022_64`) |
| SQLite with FTS5 | Homebrew `sqlite` or the system library | `libsqlite3-dev` | vcpkg `sqlite3[fts5]` or equivalent |
| Status | Builds, native tests and the smoke check pass in CI (macOS 15). Used day to day on Zach's Mac | Builds, native tests and the smoke check pass in CI under Xvfb and in a container. Not yet run on a physical desktop | Builds and native tests pass in CI (diagnostic job). The smoke check fails on the runner (no frame drawn). Not yet run on a desktop |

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
| Saving API keys | `libsecret-1-dev`, and a running keyring (GNOME Keyring, KWallet or KeePassXC's Secret Service) | optional at build time: without it CMake warns and keys can be used for a session but never saved. With conda-forge Qt, install `libsecret` and `glib` into the same environment so only one GLib is loaded |
| Terminal (PTY) | glibc's `libutil` | linked automatically. `forkpty` lives there |
| X11 and xcb | `libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-keysyms1 libxcb-shape0` | without `libxcb-cursor0` the xcb plugin does not load (Qt 6.5+) |
| OpenGL and fonts | `libgl1-mesa-dev libegl1 libfontconfig1` | |
| WebEngine runtime | `libnss3 libxcomposite1 libxdamage1 libxrandr2 libxtst6 libxshmfence1 libasound2t64 libdbus-1-3` | |
| A display for headless machines | `xvfb xauth` | `xvfb-run -a -s "-screen 0 1440x900x24" npm run smoke` |

The debug app is `build/frontend-debug/archivist-qt`. `npm run dev` and `npm run smoke` find it there. WebEngine refuses to start as root with its sandbox on. That only happens in containers, where `QTWEBENGINE_DISABLE_SANDBOX=1` turns the sandbox off. `QT_QPA_PLATFORM=offscreen` runs without any display, but only a real or virtual X display exercises the xcb and GL paths the desktop uses.

`npm run smoke` covers startup end to end: a ready window, the IDE bundle (Monaco, its worker and xterm), and a real shell through the terminal socket (`echo`, resize, `exit`). It also checks storage isolation. Typing in the editor is still a manual check.

## Continuous integration

`.github/workflows/ci.yml` runs on pull requests to `main` and `m1/**` and on pushes to `main`:

| Job | Runner | What it runs |
| --- | --- | --- |
| Portable checks | Ubuntu 24.04 | `npm ci`, then `check:fast`, including whitespace on the PR's commits |
| Native, macOS | macOS 15 (Apple silicon) | Qt 6.8.3, doctor, `npm run build`, native tests, `npm run smoke -- --repeat 2` |
| Native, Ubuntu | Ubuntu 24.04 | Same, with tests on the offscreen platform, then `npm run smoke -- --repeat 2` under Xvfb |
| Native, Windows (diagnostic) | Windows Server 2025, MSVC | Same, with SQLite from vcpkg. It reports failures without blocking the PR until M1 section 4 lands. When the build fails, it compiles everything it can and lists the remaining compiler errors by file in the job summary (`scripts/compile-errors.mjs`) |

CI pins Qt 6.8.3, the oldest version Archivist supports. Each job uploads its logs when it fails. No secrets or AI provider keys are used.

### Required checks

These four job names are what a branch-protection rule would require. Each one fails the PR when any of its steps fails; nothing inside a job is allowed to fail quietly.

| Check name | Tests | Smoke | Last recorded (2026-12-17, `m1/integration`) |
| --- | --- | --- | --- |
| `Portable checks (Ubuntu)` | `check:fast` | none | pass |
| `Native build and tests (macOS)` | 38 of 38 CTest programs | 2 runs | 38 passed, 0 failed, 0 skipped; smoke 2/2 |
| `Native build and tests (Ubuntu)` | 38 of 38 | 2 runs under Xvfb | 38 passed, 0 failed, 0 skipped; smoke 2/2 |
| `Native build and tests (Windows (diagnostic))` | 38 of 38 | 2 runs, reported only (M1 4h.4) | 38 passed, 0 failed, 0 skipped; smoke fails: the window draws no frame on the runner (D3D11 on WARP) |

`npm run test:native` prints one line per run, `Native tests: P passed, F failed, S skipped (of N registered)`, so a test that stops being registered or starts skipping shows up as a changed total. The Windows job keeps `continue-on-error`, and its smoke step has its own `continue-on-error`, until the smoke passes; then both go, its name loses "(diagnostic)" and it joins the list above as a required check. Until then only the first three are proposed as required.

**Platform exceptions.** These differ on purpose; each is asserted, not skipped:

| Behaviour | macOS and Linux | Windows |
| --- | --- | --- |
| Private files (settings, AI access file, copied files) | mode 0600 checked bit for bit | owner read/write only, since Windows has no group or other bits |
| Symlink tests | `std::filesystem::create_symlink` | same call; needs Developer Mode or an elevated shell on a personal PC (CI runners allow it). The error is only asserted off Windows |
| Stored API keys | Keychain (macOS), Secret Service via libsecret (Linux); never plain text. An older plain copy is moved on first read | Credential Manager. Tests use a fake store and never touch any of these |
| Terminal shell | `$SHELL`, then `/bin/zsh` or `/bin/bash` | `pwsh`, then `powershell`, then `%ComSpec%`, through ConPTY |
| Test output | stdout | each test is a console program (`WIN32_EXECUTABLE FALSE`); on failure CI reruns it with `-o file,txt` because QtTest otherwise reports to the debugger |
| App log during the smoke | stderr | stderr only because the smoke sets `QT_FORCE_STDERR_LOGGING=1` |

Some test cases skip themselves by design: the language-server "missing" case when every server is installed, the Git cases without `git`, the Observatory build case without a development build and Node, and the tool-contract case while re-recording its fixture (`ARCHIVIST_UPDATE_TOOL_CONTRACTS`). A skipped case still lets its program pass, so the totals above count programs; a case-level skip shows only in that program's own output.

**What a failure looks like.** A failing step turns its job red and the PR's check list shows it. For example, the first Windows smoke ([run 50078853819](https://github.com/Indicaza/archivist/actions/runs/50078853819)) failed with `FAIL IDE host answered · no [IDE] Host listening line` and the app's last log lines, which led to the `QT_FORCE_STDERR_LOGGING` fix. A failing CTest program on Windows is rerun by the "Show failing tests (Windows)" step, which prints its QtTest report and exit code.

**Build times.** CI builds from a clean checkout with a cached Qt: about 2.5 minutes for `npm run build` on Ubuntu and Windows and under 2 minutes on macOS (Apple silicon). A warm `npm run build` with nothing changed took 46 s on the Linux container (most of it the IDE bundle check). Warm builds on macOS and Windows: awaiting OS verification.

**Branch protection (proposal, for the owner).** Require the Portable, macOS and Ubuntu checks on `main` now, using their exact names; add the Windows check once its smoke has passed on a few PRs in a row. Applying the rule is a repository setting and is left to the owner.

## Recorded runs

Add a row when you verify a platform. Include the doctor output summary.

| Date | System | Compiler | Qt | SQLite | Result |
| --- | --- | --- | --- | --- | --- |
| 2026-12-17 | Ubuntu 24.04 x64 (container) | GCC 13.3.0 | Ubuntu 6.4.2: too old, and Pdf, WebChannel, WebEngineQuick missing | 3.45.1, FTS5 | Doctor names the Qt problems. No desktop build |
| 2026-12-17 | Ubuntu 24.04 x64 (container, root) | GCC 13.3.0 | conda-forge 6.10.2 with WebEngine | 3.54.1, FTS5 | Doctor all ok. 36/36 native tests (offscreen). `npm run smoke -- --repeat 2` passes under Xvfb 1440x900x24 (xcb, Mesa GL) with `QTWEBENGINE_DISABLE_SANDBOX=1`: window ready in ~600 ms, Monaco/worker/xterm served, bash ran a command through the terminal socket |
| 2026-12-22 | Windows 11 x64 (Zach's PC, desktop) | MSVC 19.44 (VS 2022 Build Tools) | Qt Online archive 6.8.3 `msvc2022_64` (via aqtinstall) | vcpkg 3.55.0, FTS5 | Doctor all ok. 53/53 native tests. `npm run smoke -- --repeat 2` passes on the desktop (window ready in ~2 s, pwsh through ConPTY). `npm run dev` opens the app. `check:fast` script tests still fail on Windows (layer imports, native config, smoke profile paths, typography, verify-vendored-icons): awaiting fixes |
| 2026-12-17 | macOS (Zach's Mac) | Apple Clang | Homebrew | Homebrew/system | Build and 35/35 native tests pass. Run `npm run doctor` to fill in versions |
