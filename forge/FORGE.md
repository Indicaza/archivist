# Archivist Forge

Forge builds and manages local Archivist installations. Its own Qt process, worker and on-disk journal can operate while Archivist is closed or unable to start. See the [first-run guide](GUIDE.md) for a walkthrough and [platform notes](../docs/platforms.md#forge) for prerequisites.

## Installations

Experimental and Preview builds each use a private directory. Stable defaults to the operating system's Archivist profile. A separate Forge home alone does **not** isolate Stable. Set a dedicated Stable directory before the first promotion when testing. The packaged app resolves its identity before database startup. A guarded build without a valid identity refuses ordinary startup.

## Sources

Choose a branch, worktree, pull request or commit. Forge resolves a revision and builds in a managed Git worktree. A dirty worktree snapshot uses a temporary index, includes untracked non-ignored files and leaves a Git ref under `refs/forge/snapshots`. Check those files for secrets before snapshotting. Only build trusted code. Git worktrees, separate profiles and filtered environment variables do not sandbox arbitrary build scripts or native executables.

## Packaging

From a developer checkout with Node 24, CMake 3.24+, a C++20 compiler, SQLite and Qt 6.8+ available, run

```sh
npm run forge:build
npm run forge:test
npm run forge:install
```

The first command uses the Forge release preset. The second builds its Qt Test suite and fake app. The installer uses CMake deployment, checks both installed programs and runs the CLI help command. To stage elsewhere use `npm run forge:install -- --prefix <directory>`. A custom prefix suppresses Linux menu registration.

The separate `package` preset builds Archivist with repository paths off, installation identity required and runtime deployment enabled. Each installation includes the application, helpers, versioned manifest and verification kit. Verify checks the artifact, identity and smoke run. Inspect the Lab stage separately. A skipped fixture provides no evidence. A completed mock run exercises the harness and cannot establish model intelligence.

## The window

The window and CLI both use the same service in `src/Core/forge_service.cpp`. Long operations run in the adjacent CLI worker. Keep both executables together. Activity shows stages and logs. Storage presents cleanup candidates. Approvals lists requests requiring a person.

### Layout directions

Settings switches between the Stable-focused view (`hero`) and side-by-side list and details (`panes`). They share selection and operation state.

### Visual language

Use the shared theme, typography and control components in `qml/Forge`. Pair status colors with text. Keep consequential actions in a confirmation dialog and honor reduced motion.

### Screenshots

Set `FORGE_SCREENSHOT` to a writable PNG filename. The window saves a frame and exits. Optional variables include `FORGE_PAGE` (installations, build, activity, storage, approvals, settings), `FORGE_LAYOUT`, `FORGE_SELECT` (installation ID), `FORGE_DIALOG` (promote, rollback, remove) and `FORGE_SCREENSHOT_DELAY` in milliseconds. Use only disposable data for screenshots.

## Command line

Run the installed CLI with `--help` for the full list. Use `--json` for structured output. A successful start returns an operation ID. Wait for its terminal state before interpreting the outcome.

```sh
archivist-forge-cli status --json
archivist-forge-cli sources
archivist-forge-cli build branch:claude/forge --channel experimental
archivist-forge-cli op <operation-id> --wait
archivist-forge-cli compare <installation-id>
```

## Agent capability contract

Use `archivist-forge-cli capabilities --json` for the available operations. Integrations should invoke `archivist-forge-cli agent` with one JSON object on standard input. Agents can verify builds and request a change to Stable. A person confirms the request through the window or interactive terminal. The approval is tied to the requested operation. This interface depends on the caller enforcing the agent entry point. Unrestricted local shell access grants the user's own permissions.

## Records

The Forge home contains settings, registry, installations, operation journals, verification evidence, backups, locks, profiles and working files. Use `ARCHIVIST_FORGE_HOME` or `--home` to choose a separate home. The Stable pointer is stored in the registry. Individual JSON writes are atomic. Keep this directory private.

## Promotion

Forge copies the verified artifact, checks the hash and asks the proposed Stable for its actual profile. It locks the profile, backs up existing data, tries the migration on a private copy, then migrates the original and switches the channel. Confirmation checks identity. Selecting launch also checks that the process stays alive briefly. A failed restore needs recovery. A rollback preserves newer data before restoring an older compatible snapshot when required.

## Backups

A Stable profile records its owning Forge home by canonical path in `forge-owner.json` (format `forge-owner/1`). Forge claims an unowned profile under the profile lock during maintenance. A clean failure of the first promotion releases the new claim. Interrupted changes retain ownership for recovery. Backup and restore exclude this record. Moving a Forge home requires a separate migration procedure that this release does not provide.

Forge and guarded Stable startup both check ownership. Metadata inspection remains available before adoption. A migration before activation requires the matching operation, installation and profile owner. Maintenance rejects symlinks and junctions in data that would otherwise be omitted from the snapshot. Profiles shared by older, unguarded clients still require the user to close those clients first.

SQLite's online backup API includes committed WAL changes. The backup contains profile files, vault keys and applicable settings. It excludes transient logs, caches, lock files and database sidecars. Protect backups like the original data. A restore verifies profile hashes and replaces individual files via QSaveFile. The entire profile spans multiple files, so keep Stable closed until recovery completes. Import migrates a temporary database before installing a snapshot and its supplied vault key. It does not import every local profile from another checkout.
