#!/usr/bin/env node
// Checks the native schema migrations without building anything (M1 6c).
//
// frontend/src/Core/Database/Migrations is the only schema authority: the
// numbered SQL files and migrations.json beside them. This script applies the
// same manifest rules the app applies at startup (versions 1..N without gaps
// or repeats, latestVersion matching, every file present) and compares every
// shipped migration with the frozen bytes in
// frontend/tests/fixtures/migrations-baseline.json. Native tests then apply
// them to fresh and populated databases.
//
//   node scripts/check-migrations.mjs

import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

export const MIGRATIONS_DIR = "frontend/src/Core/Database/Migrations";
export const BASELINE_FILE = "frontend/tests/fixtures/migrations-baseline.json";

function readJson(file, label) {
  let text;
  try {
    text = fs.readFileSync(file, "utf8");
  } catch {
    return { error: `${label} is missing (${file})` };
  }
  try {
    return { value: JSON.parse(text) };
  } catch (error) {
    return { error: `${label} is not valid JSON: ${error.message}` };
  }
}

// Returns a list of problems; empty when the migrations are usable and every
// frozen one is unchanged.
export function checkMigrations({ directory = path.join(root, MIGRATIONS_DIR), baselineFile = path.join(root, BASELINE_FILE) } = {}) {
  const problems = [];
  const manifest = readJson(path.join(directory, "migrations.json"), "migrations.json");
  if (manifest.error) return [manifest.error];

  const list = manifest.value?.migrations;
  if (!Array.isArray(list) || list.length === 0) return ["migrations.json lists no migrations"];

  const seen = new Set();
  const entries = [];
  list.forEach((entry, index) => {
    if (!Number.isInteger(entry?.version) || entry.version < 1 || typeof entry.file !== "string" || entry.file.length === 0) {
      problems.push(`migration entry ${index + 1} needs a whole-number version of 1 or more and a file name`);
      return;
    }
    if (seen.has(entry.version)) problems.push(`migration version ${entry.version} is listed twice`);
    seen.add(entry.version);
    entries.push(entry);
  });
  entries.sort((a, b) => a.version - b.version);
  entries.forEach((entry, index) => {
    if (entry.version !== index + 1 && !problems.some((p) => p.includes(`version ${index + 1} is missing`))) {
      problems.push(`migration version ${index + 1} is missing: versions must run from 1 without gaps`);
    }
  });
  const last = entries.at(-1)?.version;
  if (manifest.value.latestVersion !== last) {
    problems.push(`latestVersion is ${manifest.value.latestVersion}, but the last migration is version ${last}`);
  }

  const bytes = new Map();
  for (const entry of entries) {
    try {
      bytes.set(entry.version, fs.readFileSync(path.join(directory, entry.file)));
    } catch {
      problems.push(`migration ${entry.version} (${entry.file}) is missing`);
    }
  }

  const baseline = readJson(baselineFile, "the migration baseline");
  if (baseline.error) return [...problems, baseline.error];
  for (const frozen of baseline.value.migrations ?? []) {
    const entry = entries.find((candidate) => candidate.version === frozen.version);
    if (!entry) {
      problems.push(`shipped migration ${frozen.version} (${frozen.file}) was removed`);
      continue;
    }
    if (entry.file !== frozen.file) problems.push(`shipped migration ${frozen.version} was renamed from ${frozen.file} to ${entry.file}`);
    for (const flag of ["foreignKeysDisabled", "checkForeignKeys"]) {
      if (Boolean(entry[flag]) !== Boolean(frozen[flag])) problems.push(`shipped migration ${frozen.version} changed ${flag}`);
    }
    const data = bytes.get(frozen.version);
    if (!data) continue;
    const hash = crypto.createHash("sha256").update(data).digest("hex");
    if (hash !== frozen.sha256 || data.length !== frozen.bytes) {
      problems.push(`shipped migration ${frozen.version} (${frozen.file}) was edited: add a new version instead`);
    } else if (data.includes(0x0d)) {
      problems.push(`shipped migration ${frozen.version} has CR line endings`);
    }
  }
  const frozenLast = Math.max(0, ...(baseline.value.migrations ?? []).map((m) => m.version));
  if (last > frozenLast) {
    problems.push(`migration ${frozenLast + 1}${last > frozenLast + 1 ? `–${last}` : ""} is not in ${BASELINE_FILE}: add it there in the same change`);
  }
  return problems;
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(fileURLToPath(import.meta.url))) {
  const problems = checkMigrations();
  if (problems.length > 0) {
    console.error(`Migrations: ${problems.length} problem(s)`);
    for (const problem of problems) console.error(`  - ${problem}`);
    process.exit(1);
  }
  const manifest = JSON.parse(fs.readFileSync(path.join(root, MIGRATIONS_DIR, "migrations.json"), "utf8"));
  console.log(`Migrations ok: versions 1 to ${manifest.latestVersion}, shipped ones unchanged.`);
}
