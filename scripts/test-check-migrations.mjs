import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

import { BASELINE_FILE, MIGRATIONS_DIR, checkMigrations } from "./check-migrations.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

// A disposable copy of the real migrations and baseline that a test may break.
function copy(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-migrations-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const migrations = path.join(dir, "migrations");
  fs.cpSync(path.join(root, MIGRATIONS_DIR), migrations, { recursive: true });
  const baselineFile = path.join(dir, "baseline.json");
  fs.copyFileSync(path.join(root, BASELINE_FILE), baselineFile);
  const manifestFile = path.join(migrations, "migrations.json");
  return {
    directory: migrations,
    baselineFile,
    manifest: () => JSON.parse(fs.readFileSync(manifestFile, "utf8")),
    writeManifest: (value) => fs.writeFileSync(manifestFile, JSON.stringify(value, null, 2)),
    check: () => checkMigrations({ directory: migrations, baselineFile }),
  };
}

test("the repository's migrations pass", () => {
  assert.deepEqual(checkMigrations(), []);
});

test("an edited shipped migration is reported", (t) => {
  const fixture = copy(t);
  fs.appendFileSync(path.join(fixture.directory, "0003.sql"), "\n-- edited\n");
  assert.match(fixture.check().join("\n"), /shipped migration 3 \(0003\.sql\) was edited/);
});

test("broken manifests are reported", (t) => {
  const cases = [
    [(m) => { m.migrations.push(m.migrations[2]); }, /version 3 is listed twice/],
    [(m) => { m.migrations.splice(4, 1); }, /version 5 is missing/],
    [(m) => { m.latestVersion = 99; }, /latestVersion is 99/],
    [(m) => { m.migrations[1].version = "two"; }, /entry 2 needs a whole-number version/],
    [(m) => { m.migrations = []; }, /lists no migrations/],
  ];
  for (const [edit, expected] of cases) {
    const fixture = copy(t);
    const manifest = fixture.manifest();
    edit(manifest);
    fixture.writeManifest(manifest);
    assert.match(fixture.check().join("\n"), expected);
  }
});

test("a missing SQL file and malformed JSON are reported", (t) => {
  const missing = copy(t);
  fs.rmSync(path.join(missing.directory, "0007.sql"));
  assert.match(missing.check().join("\n"), /migration 7 \(0007\.sql\) is missing/);

  const malformed = copy(t);
  fs.writeFileSync(path.join(malformed.directory, "migrations.json"), "{ not json");
  assert.match(malformed.check().join("\n"), /not valid JSON/);
});

test("a new migration passes once it is in the baseline", (t) => {
  const fixture = copy(t);
  const manifest = fixture.manifest();
  const next = manifest.latestVersion + 1;
  const file = `${String(next).padStart(4, "0")}.sql`;
  const sql = "ALTER TABLE libraries ADD COLUMN example TEXT;\n";
  fs.writeFileSync(path.join(fixture.directory, file), sql);
  manifest.migrations.push({ version: next, file, foreignKeysDisabled: false, checkForeignKeys: false });
  manifest.latestVersion = next;
  fixture.writeManifest(manifest);
  assert.match(fixture.check().join("\n"), new RegExp(`migration ${next} is not in`));

  const baseline = JSON.parse(fs.readFileSync(fixture.baselineFile, "utf8"));
  baseline.migrations.push({
    version: next,
    file,
    bytes: Buffer.byteLength(sql),
    sha256: crypto.createHash("sha256").update(sql).digest("hex"),
    foreignKeysDisabled: false,
    checkForeignKeys: false,
  });
  baseline.latestVersion = next;
  fs.writeFileSync(fixture.baselineFile, JSON.stringify(baseline, null, 2));
  assert.deepEqual(fixture.check(), []);
});
