import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { DatabaseSync } from "node:sqlite";
import test from "node:test";
import { collect, format, resolveDatabase } from "./diagnose-preparation.mjs";

function database() {
  const db = new DatabaseSync(":memory:");
  db.exec(`
    PRAGMA user_version = 44;
    CREATE TABLE libraries (id TEXT PRIMARY KEY, name TEXT, root_path TEXT, created_at TEXT);
    CREATE TABLE library_files (library_id TEXT, status TEXT, relative_path TEXT);
    CREATE TABLE library_documents (library_id TEXT, status TEXT);
    CREATE TABLE library_preparation (library_id TEXT PRIMARY KEY, origin TEXT, paused INTEGER, assessment TEXT, assessed_at TEXT,
      initial_started_at TEXT, initial_completed_at TEXT, keyword_completed_at TEXT, last_catalog_at TEXT, policy_applied_at TEXT, last_error TEXT);
    CREATE TABLE background_settings (id INTEGER PRIMARY KEY, settings TEXT);
    CREATE TABLE spending_ledger (purpose TEXT, phase TEXT, status TEXT, usage_source TEXT, actual_usd REAL, estimated_usd REAL,
      actual_tokens INTEGER, estimated_tokens INTEGER, price_known INTEGER);
    CREATE TABLE spending_grants (purpose TEXT, phase TEXT, amount_usd REAL);
    INSERT INTO libraries VALUES ('lib-secret', 'Tax returns', '/Users/someone/Private', '2026-01-01');
    INSERT INTO library_files VALUES ('lib-secret', 'available', 'returns/2026.pdf');
    INSERT INTO library_preparation VALUES ('lib-secret', 'existing', 1, '{"files":1,"textFiles":0,"note":"/Users/someone"}', NULL, NULL, NULL, NULL, '2026-01-02', NULL, 'Folder /Users/someone/Private is missing');
    INSERT INTO background_settings VALUES (1, '{"automatic":true,"cloudApproved":true,"cloudApprovedAt":"2026-01-01","cloudScope":"all"}');
    INSERT INTO spending_ledger VALUES ('embeddings', 'initial', 'committed', 'provider', 0.01, 0.012, 500000, 600000, 1);
    INSERT INTO spending_ledger VALUES ('librarian', 'initial', 'reserved', NULL, NULL, 0.02, NULL, 9000, 1);
  `);
  return db;
}

test("the report has counts and states but no names, paths or text", () => {
  const report = collect(database());
  const text = format(report) + JSON.stringify(report);
  for (const secret of ["Tax returns", "/Users/someone", "returns/2026.pdf", "lib-secret", "Private"]) {
    assert.ok(!text.includes(secret), secret);
  }
  assert.equal(report.libraries.length, 1);
  assert.equal(report.libraries[0].paused, true);
  assert.equal(report.libraries[0].catalogError, true);
  assert.deepEqual(report.libraries[0].files, { available: 1 });
  assert.equal(report.settings.cloudApproved, true);
  assert.equal(report.spending.openReservations, 1);
});

test("an older database says so instead of failing", () => {
  const db = new DatabaseSync(":memory:");
  db.exec("PRAGMA user_version = 43; CREATE TABLE libraries (id TEXT)");
  assert.match(format(collect(db)), /predates migration 44/);
});

test("the database comes from --db, then the profile", () => {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "prep-diag-"));
  fs.writeFileSync(path.join(directory, "archivist.db"), "");
  assert.equal(resolveDatabase(["--db", "/tmp/x.db"], {}), path.resolve("/tmp/x.db"));
  assert.equal(resolveDatabase([], { ARCHIVIST_PROFILE_DIR: directory }), path.join(directory, "archivist.db"));
  assert.equal(resolveDatabase([], {}, "/repo"), path.join("/repo", "backend", "data", "archivist.db"));
});
