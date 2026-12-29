# Archivist Forge: sprint progress

Branch `claude/forge`. See [the guide](../../forge/GUIDE.md) and [Forge internals](../../forge/FORGE.md).

## Final verification pass, December 28

Pull request 218 records the commit, commands and counts for each platform. What this pass changed:

- Linux, macOS and Windows each built real candidates through Forge and verified them. The full promotion, rollback, ownership and recovery rehearsal ran on real packaged builds with disposable data.
- macOS: packages failed to install (dangling Homebrew plugin links, a program linked outside the bundle) and failed signing. Fixed; packages now also carry the offscreen and SVG plugins, and smoke fails when images don't decode.
- Windows: installs lacked `sqlite3.dll`; deep homes hit the 260-character limit mid-build; packaging failed from folders with spaces; junctions fooled the own-folder check; a detached worker kept the caller's output open. All fixed with tests.
- Everywhere: `rollback` and `recover` work without an ID; a repeated request reuses the open approval; an interrupted change tells the person to open Forge and recover, and Open Stable is disabled until then.
- See [Platform notes and known limits](../../forge/FORGE.md#platform-notes).

## Integration pass, December 28

- First adoption resolves the actual Stable profile before migration. Blocked maintenance markers abort the change. A failed start can undo the first activation.
- Restoration checks each file replacement and keeps incomplete operations available for recovery. Replaying a completed recovery is refused. Imports migrate a temporary copy.
- Added build, test and install commands, desktop registration, package fixes, preset coverage, confirmation copy and regression tests.
- Debian 13 with Qt 6.8.2 and disposable profiles. Forge Qt Test 22 passed, identity Qt Test 11 passed, native configuration and runner 29 passed. No failures or skips. The first-adoption, marker and failed-restore tests failed against the original implementation.
- Installed Linux release, ran CLI status and settings, rendered all six empty-state pages offscreen. System Qt libraries are present on this machine. Standalone operation on a clean machine remains unverified.
- The Ubuntu results below describe the earlier implementation. The current integration pass did not repeat the real Archivist build and full application rehearsal.

## Works (verified on Linux, Ubuntu 24.04 container, Qt 6.12.1)

- Archivist side: installation identity file, build guard, `--installation-info`,
  `--upgrade-database`, maintenance marker, `package` and `forge` presets.
  `core-installation-identity-test` 11/11. It caught GITHUB_TOKEN reaching
  candidates, which is now fixed.
- Self-contained Linux package: offscreen and Wayland plugins included; the
  system's fontconfig and freetype are used. The package runs with the
  checkout, /opt and /root hidden (bubblewrap).
- Forge core, CLI (`forge/src/cli`) and window (`forge/qml/Forge`), with both
  layouts. `forge-core-test` 15/15.
- Demos A–G ran against real builds of this branch, with synthetic profiles only:
  - Builds: cold 20 min 40 s on 2 cores; a warm rebuild of one file takes 12 s.
  - Verification takes about 36 s: integrity, identity, smoke and the Lab fixture.
  - Compare against Stable.
  - Promote 42→43 takes 2.3 s; rollback, keeping the newer data in a backup, takes 1 s.
  - A broken migration fails on the trial copy and Stable stays byte-identical.
  - After the worker was killed mid-promotion, recovery restored Stable.
  - Agents can request but are refused approve, settings and Stable actions.
  - Cleanup reclaimed 3.7 GB.
- Screenshots: /mnt/project-files/forge/screens/ (project files).

## Remaining verification

- Windows: promotion and rollback of a real build need a person to approve at the PC; a remote session has no console. Interrupting a real worker there is untested.
- Standalone operation on a machine with no Qt installed is unverified on every platform.

## Found and left alone (outside Forge)

- The IDE page logs "Not allowed to load local resource:
  qrc:///qtwebchannel/qwebchannel.js" and "QWebChannel is not defined". It
  happens with a plain build-tree binary on main's code (Qt 6.12, Linux),
  not only in packages. The IDE bridge may be broken there. Check it on the
  Mac (Qt 6.11).
- `library-updates-test` failed once on Windows under a full parallel run and
  has passed since; cause not found. `core-ide-test` and `core-mcp-test` also
  failed on a busy Mac: macOS holds newly built programs on their first launch,
  longer than those tests allowed. Fixed.
