# Platforms

Archivist is developed on macOS. Linux and Windows are being brought up as part of M1. This page lists the systems we test on and what each one needs. Run `npm run doctor` to see what your machine has and how to fix anything that's missing. It's read-only: it installs nothing and writes only to a temporary directory.

These are initial test targets, not a list of supported systems. Other versions may work, but nobody has checked them yet.

## Test targets

| | macOS | Ubuntu | Windows |
| --- | --- | --- | --- |
| System | macOS on Apple silicon | Ubuntu 24.04 x64 | Windows 11 x64 |
| Compiler | Apple Clang (Xcode Command Line Tools) | GCC 13 | MSVC 2022 (Visual Studio 17) |
| Qt | Homebrew `qt`, 6.8+ | Qt Online Installer 6.8+ (`gcc_64`). Ubuntu's own packages are 6.4 | Qt Online Installer 6.8+ (`msvc2022_64`) |
| SQLite with FTS5 | Homebrew `sqlite` or the system library | `libsqlite3-dev` | vcpkg `sqlite3[fts5]` or equivalent |
| Status | Builds, 35/35 native tests pass, app runs | Toolchain verified. Desktop launch is item 3c | Not yet attempted. Section 4 of M1 |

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

## Pointing the build at Qt

On macOS, `scripts/qt-configure` adds `brew --prefix` to the search path, so Homebrew Qt is found automatically. For a Qt Online Installer build, or on Linux and Windows, set `CMAKE_PREFIX_PATH` to the Qt kit folder before building. The doctor accepts `--qt-prefix` to try a folder without changing anything.

```sh
export CMAKE_PREFIX_PATH="$HOME/Qt/6.8.3/gcc_64"   # Linux
export CMAKE_PREFIX_PATH="$HOME/Qt/6.8.3/macos"    # macOS without Homebrew
npm run doctor
```

```powershell
$env:CMAKE_PREFIX_PATH = "C:\Qt\6.8.3\msvc2022_64"
npm run doctor
```

No real AI provider key and no editor installation are needed to build or test. Optional language servers for the embedded editor are checked separately by `npm run lsp:doctor`.

## Recorded runs

Add a row when you verify a platform. Include the doctor output summary.

| Date | System | Compiler | Qt | SQLite | Result |
| --- | --- | --- | --- | --- | --- |
| 2026-12-17 | Ubuntu 24.04 x64 (container) | GCC 13.3.0 | Ubuntu 6.4.2: too old, and Pdf, WebChannel, WebEngineQuick missing | 3.45.1, FTS5 | Doctor names the Qt problems. No desktop build |
| 2026-12-17 | macOS (Zach's Mac) | Apple Clang | Homebrew | Homebrew/system | Build and 35/35 native tests pass. Run `npm run doctor` to fill in versions |
