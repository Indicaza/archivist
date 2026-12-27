# Archivist Forge: sprint progress

Paused on 2026-12-27 (out of credits). Branch `claude/forge`. No PR yet.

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

## Not done

- `npm run check:fast`: every check passed except diff hygiene, which caught
  trailing whitespace that is now fixed. Run it again.
- scripts/test-native-config.mjs may need the new presets.
- Unused-result warnings in forge/src/cli/main.cpp and in the tests.
- Docs:
  - forge/FORGE.md and a user guide. Code comments point to sections
    #command-line, #the-window, #layout-directions, #visual-language,
    #screenshots, #packaging and #installations.
  - docs/development.md and docs/platforms.md.
- Bootstrap scripts `npm run forge:build` and `forge:install`, a desktop entry
  and a check of macOS packaging.
- Mac and Windows: awaiting OS verification (`npm run verify` through Remote
  Control).
- Independent review, then the integration PR. Don't merge it.

## Found and left alone (outside Forge)

- The IDE page logs "Not allowed to load local resource:
  qrc:///qtwebchannel/qwebchannel.js" and "QWebChannel is not defined". It
  happens with a plain build-tree binary on main's code (Qt 6.12, Linux),
  not only in packages. The IDE bridge may be broken there. Check it on the
  Mac (Qt 6.11).

## Next step

Rerun check:fast, write FORGE.md, run Mac and PC verify, review, then open the PR.
