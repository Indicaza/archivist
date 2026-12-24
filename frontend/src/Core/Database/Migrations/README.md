# Schema migrations

These files are the only definition of Archivist's database schema. The app applies them at startup, in order, to bring `archivist.db` up to the latest version. Since M1 6c they are no longer generated from the old Node backend.

- `NNNN.sql`: the SQL for schema version NNNN, run in one transaction.
- `migrations.json`: the manifest. It lists each version, its file and two flags, and `latestVersion`.
- `../../../../tests/fixtures/migrations-baseline.json`: the size and SHA-256 of every shipped migration.

CMake bundles every `.sql` and `.json` file in this folder into the app (the `archivist-core-migrations` resource in `frontend/CMakeLists.txt`). A new file is picked up the next time CMake configures, which `npm run build` does.

## Add the next migration

1. Write `NNNN.sql` for the next version, for example `0025.sql`. Start it with `-- Schema version 25.` and a line saying what it does. Prefer additive changes: `CREATE TABLE`, `CREATE INDEX`, `ALTER TABLE … ADD COLUMN` with a default.
2. Add it to `migrations.json` and set `latestVersion` to it:
   ```json
   { "version": 25, "file": "0025.sql", "foreignKeysDisabled": false, "checkForeignKeys": false }
   ```
   Set `foreignKeysDisabled` only for a migration that rebuilds a table (SQLite's 12-step `ALTER TABLE` recipe). The runner then turns foreign keys off around it, and `checkForeignKeys` makes it run `PRAGMA foreign_key_check` before committing.
3. Add the same entry to `migrations-baseline.json` with the file's `bytes` and `sha256`, and set its `latestVersion`. From then on the migration is shipped and frozen.
4. Run `npm run check:migrations`, then `npm run build && npm run test:native`. `core-database-test` applies every migration to a fresh database and upgrades a populated v23 database (`tests/fixtures/database-v23.sql`) through the latest version.
5. Update the code that reads or writes the changed tables in the same change.

Never edit, rename or remove a shipped migration, even a comment: people's databases already ran it. Fix a mistake with a new version. Both `check:migrations` and `core-database-test` fail if a shipped file changes. Line endings are LF on every platform (see `.gitattributes`), so Windows bundles the same bytes.

## Columns older builds already added

The runner applies a migration one statement at a time. An `ALTER TABLE … ADD COLUMN` for a column the table already has, or a `CREATE INDEX` for an index that already exists with the same definition, is skipped with a warning, and the rest of the migration still runs. Some real profiles were made by older development code (the old backend, early branches) that added a column, such as `messages.agent_id`, before a numbered migration did. Any other error still fails the migration and rolls it back.

## What the app checks at startup

Before opening the database for writing, the app checks this manifest (valid JSON, versions 1 to N with no gaps or repeats, `latestVersion` matching, every file readable) and reads the database's version read-only. A database newer than the app is refused and left untouched. Each migration runs in its own transaction: if one fails, it is rolled back, earlier ones stay applied, and the error names the version the database is left at. See `core_database.cpp`.

## The old backend

Versions 1 to 24 were generated from the old server's `backend/src/database/migrations.ts`, which is why their first line names it and `scripts/core-migrations.mjs`. Both were removed in M1 7d, after a final comparison confirmed that versions 1 to 24 here match the old source exactly. To read them, see [docs/legacy-backend.md](../../../../../docs/legacy-backend.md).
