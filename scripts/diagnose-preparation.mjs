#!/usr/bin/env node
// Automatic Library preparation, from the database (PREPARATION.md).
//
// Opens the profile's database read-only and writes a report of every
// Library's preparation: stage timestamps, keyword index progress, the
// semantic job and its pause reason, refused inputs, the initial librarian
// pass, and the spending ledger. Library names, paths, file names and text
// never appear: Libraries are numbered and identified by a short hash, so
// the report can be shared.
//
//   npm run diagnose:preparation                   this checkout's profile
//   npm run diagnose:preparation -- --db <file>    another database
//   npm run diagnose:preparation -- --json         machine-readable
//
// The report is printed and saved to runtime/logs/preparation-diagnostic.txt.
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { DatabaseSync } from "node:sqlite";
import { fileURLToPath } from "node:url";
import { logsDirectory, repositoryRoot } from "./runtime-paths.mjs";

export function resolveDatabase(argv = process.argv.slice(2), env = process.env, root = repositoryRoot) {
  const index = argv.indexOf("--db");
  if (index >= 0 && argv[index + 1]) {
    return path.resolve(argv[index + 1]);
  }
  if ((env.ARCHIVIST_DB_PATH ?? "").trim()) {
    return path.resolve(env.ARCHIVIST_DB_PATH.trim());
  }
  const profile = (env.ARCHIVIST_PROFILE_DIR ?? "").trim();
  if (profile) {
    for (const candidate of [path.join(profile, "archivist.db"), path.join(profile, "data", "archivist.db")]) {
      if (fs.existsSync(candidate)) {
        return path.resolve(candidate);
      }
    }
  }
  return path.join(root, "backend", "data", "archivist.db");
}

function tableExists(db, name) {
  return Boolean(db.prepare("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?").get(name));
}

// A short, stable label that doesn't reveal the Library's id or name.
function label(id) {
  return crypto.createHash("sha256").update(String(id)).digest("hex").slice(0, 8);
}

function safeJson(text) {
  try {
    return JSON.parse(text || "{}");
  } catch {
    return {};
  }
}

// Only counts and enums from the assessment: never paths or text.
function assessmentSummary(text) {
  const value = safeJson(text);
  const embedding = value.embedding || {};
  return {
    files: value.files ?? null,
    textFiles: value.textFiles ?? null,
    chunks: value.chunks ?? null,
    tokensLow: value.tokensLow ?? null,
    tokensHigh: value.tokensHigh ?? null,
    embeddingPriceKnown: embedding.priceKnown ?? null,
    embeddingFree: embedding.free ?? null,
    embeddingUsdHigh: embedding.usdHigh ?? null,
    largeLibrary: value.largeLibrary ?? null,
  };
}

export function collect(db) {
  const report = { schemaVersion: db.prepare("PRAGMA user_version").get().user_version, libraries: [], spending: {}, settings: {} };
  if (!tableExists(db, "library_preparation")) {
    report.note = "This database predates migration 44 (no preparation tables).";
    return report;
  }

  const settingsRow = tableExists(db, "background_settings") ? db.prepare("SELECT settings FROM background_settings WHERE id = 1").get() : null;
  const settings = safeJson(settingsRow?.settings);
  // Policy and limits only; there is nothing secret in them.
  report.settings = Object.fromEntries(Object.entries(settings).filter(([key]) => key !== "cloudApprovedAt"));
  report.settings.cloudApproved = settings.cloudApproved === true;

  const libraries = db.prepare(
    "SELECT l.id, p.origin, p.paused, p.assessment, p.assessed_at, p.initial_started_at, p.initial_completed_at, " +
    "p.keyword_completed_at, p.last_catalog_at, p.policy_applied_at, p.last_error IS NOT NULL AS has_error " +
    "FROM libraries l LEFT JOIN library_preparation p ON p.library_id = l.id ORDER BY l.created_at, l.id").all();

  libraries.forEach((row, index) => {
    const id = row.id;
    const files = db.prepare("SELECT status, COUNT(*) AS n FROM library_files WHERE library_id = ? GROUP BY status").all(id);
    const documents = db.prepare("SELECT status, COUNT(*) AS n FROM library_documents WHERE library_id = ? GROUP BY status").all(id);
    const job = tableExists(db, "embedding_jobs")
      ? db.prepare("SELECT status, pause_reason, attempt_count, request_count, processed_items, total_items, tokens_used, next_attempt_at IS NOT NULL AS waiting " +
                   "FROM embedding_jobs WHERE scope_type = 'library' AND scope_id = ? ORDER BY created_at DESC LIMIT 1").get(id)
      : null;
    const pass = tableExists(db, "librarian_initial_passes")
      ? db.prepare("SELECT status, steps_total, steps_done, wait_reason FROM librarian_initial_passes WHERE library_id = ?").get(id)
      : null;
    const enabled = tableExists(db, "semantic_library_settings")
      ? db.prepare("SELECT enabled FROM semantic_library_settings WHERE library_id = ?").get(id)
      : null;
    report.libraries.push({
      library: `#${index + 1} ${label(id)}`,
      origin: row.origin ?? "(no preparation row yet)",
      paused: row.paused === 1,
      cataloged: row.last_catalog_at ?? null,
      keywordComplete: row.keyword_completed_at ?? null,
      assessed: row.assessed_at ?? null,
      policyApplied: row.policy_applied_at ?? null,
      initialComplete: row.initial_completed_at ?? null,
      catalogError: row.has_error === 1,
      files: Object.fromEntries(files.map((item) => [item.status, item.n])),
      documents: Object.fromEntries(documents.map((item) => [item.status, item.n])),
      assessment: assessmentSummary(row.assessment),
      semantic: {
        enabled: enabled ? enabled.enabled === 1 : null,
        job: job ? { ...job, waiting: job.waiting === 1 } : null,
      },
      librarian: pass ?? null,
    });
  });

  if (tableExists(db, "embedding_input_failures")) {
    report.refusedInputs = db.prepare("SELECT COUNT(*) AS inputs, COALESCE(SUM(attempts), 0) AS attempts, COALESCE(SUM(attempts >= 5), 0) AS quarantined FROM embedding_input_failures").get();
  }

  if (tableExists(db, "spending_ledger")) {
    report.spending.byPurpose = db.prepare(
      "SELECT purpose, phase, status, usage_source AS source, COUNT(*) AS requests, " +
      "ROUND(COALESCE(SUM(COALESCE(actual_usd, estimated_usd)), 0), 6) AS usd, COALESCE(SUM(COALESCE(actual_tokens, estimated_tokens)), 0) AS tokens " +
      "FROM spending_ledger GROUP BY purpose, phase, status, usage_source ORDER BY purpose, phase, status").all();
    report.spending.openReservations = db.prepare("SELECT COUNT(*) AS n FROM spending_ledger WHERE status = 'reserved'").get().n;
    report.spending.unpriced = db.prepare("SELECT COUNT(*) AS n FROM spending_ledger WHERE price_known = 0").get().n;
    report.spending.grants = db.prepare("SELECT purpose, phase, COUNT(*) AS grants, ROUND(SUM(amount_usd), 2) AS usd FROM spending_grants GROUP BY purpose, phase").all();
  }

  return report;
}

export function format(report) {
  const lines = [`Preparation diagnostic (schema ${report.schemaVersion})`];
  if (report.note) {
    lines.push(report.note);
    return lines.join("\n");
  }
  lines.push(`Policy: automatic=${report.settings.automatic !== false} cloudApproved=${report.settings.cloudApproved} scope=${report.settings.cloudScope ?? "new"}`);
  for (const library of report.libraries) {
    lines.push("", `Library ${library.library} (${library.origin}${library.paused ? ", paused" : ""})`);
    lines.push(`  stages: catalog ${library.cataloged ?? "-"} | keyword ${library.keywordComplete ?? "-"} | assessed ${library.assessed ?? "-"} | policy ${library.policyApplied ?? "-"} | initial ${library.initialComplete ?? "-"}`);
    lines.push(`  files ${JSON.stringify(library.files)} documents ${JSON.stringify(library.documents)}${library.catalogError ? " (catalog error)" : ""}`);
    lines.push(`  assessment ${JSON.stringify(library.assessment)}`);
    lines.push(`  semantic ${JSON.stringify(library.semantic)}`);
    lines.push(`  librarian ${JSON.stringify(library.librarian)}`);
  }
  if (report.refusedInputs) {
    lines.push("", `Refused embedding inputs: ${JSON.stringify(report.refusedInputs)}`);
  }
  if (report.spending.byPurpose) {
    lines.push("", "Spending ledger:");
    for (const row of report.spending.byPurpose) {
      lines.push(`  ${row.purpose}/${row.phase} ${row.status} (${row.source ?? "-"}): ${row.requests} requests, ${row.tokens} tokens, $${row.usd}`);
    }
    lines.push(`  open reservations ${report.spending.openReservations}, unpriced rows ${report.spending.unpriced}, grants ${JSON.stringify(report.spending.grants)}`);
  }
  return lines.join("\n");
}

function main() {
  const argv = process.argv.slice(2);
  const file = resolveDatabase(argv);
  if (!fs.existsSync(file)) {
    console.error(`No database at ${file}. Pass --db <file>.`);
    process.exit(1);
  }
  const db = new DatabaseSync(file, { readOnly: true });
  const report = collect(db);
  db.close();
  const text = argv.includes("--json") ? JSON.stringify(report, null, 2) : format(report);
  console.log(text);
  try {
    const logs = logsDirectory();
    fs.mkdirSync(logs, { recursive: true });
    fs.writeFileSync(path.join(logs, "preparation-diagnostic.txt"), text + "\n");
  } catch {
    // Printing is enough when the logs folder can't be written.
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main();
}
