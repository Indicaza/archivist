#!/usr/bin/env node
// Groups compiler errors in a build log by source file, so a platform
// bring-up can track what is left file by file. Understands MSVC
// ("file(12): error C1083: ...", "file(12,5): error C2065: ...") and
// GCC/Clang ("file:12:5: error: ...") lines, plus linker errors.
//
//   node scripts/compile-errors.mjs build.log            plain text
//   node scripts/compile-errors.mjs build.log --markdown a table (CI summary)
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const MSVC = /^\s*(?<file>[A-Za-z]:[\\/][^(]+|[^(:\s][^(]*)\((?<line>\d+)(?:,\d+)?\)\s*:\s*(?:fatal )?error (?<code>C\d+|LNK\d+)\s*:\s*(?<message>.*)$/;
const GNU = /^\s*(?<file>[^:\s][^:]*?):(?<line>\d+):(?:\d+:)?\s*(?:fatal )?error:\s*(?<message>.*)$/;
const LINKER = /^\s*(?<file>[^:\s(]+\.(?:obj|o|lib|a|exe|dll))(?:\([^)]*\))?\s*:\s*(?:fatal )?error (?<code>LNK\d+)\s*:\s*(?<message>.*)$/;

// Repository-relative, forward slashes, so Windows and POSIX logs compare.
export function normalizeFile(file, root = "") {
  let normalized = file.trim().replace(/\\/g, "/");
  const base = root.replace(/\\/g, "/").replace(/\/$/, "");
  if (base && normalized.toLowerCase().startsWith(`${base.toLowerCase()}/`)) {
    normalized = normalized.slice(base.length + 1);
  }
  const marker = normalized.search(/(^|\/)frontend\/(src|tests|qml)\//);
  if (marker >= 0) {
    normalized = normalized.slice(normalized[marker] === "/" ? marker + 1 : marker);
  }
  return normalized;
}

export function parseErrors(text, { root = "" } = {}) {
  const errors = [];
  const seen = new Set();
  for (const raw of text.split(/\r?\n/)) {
    // Drop CI timestamps ("2026-12-17T07:53:22.1138140Z ").
    const line = raw.replace(/^\d{4}-\d\d-\d\dT[\d:.]+Z\s/, "");
    const match = LINKER.exec(line) ?? MSVC.exec(line) ?? GNU.exec(line);
    if (!match) continue;
    const { file, line: lineNumber, code = "", message } = match.groups;
    const entry = { file: normalizeFile(file, root), line: Number(lineNumber ?? 0), code, message: message.trim() };
    const key = `${entry.file}:${entry.line}:${entry.code}:${entry.message}`;
    if (!seen.has(key)) {
      seen.add(key);
      errors.push(entry);
    }
  }
  return errors;
}

export function groupByFile(errors) {
  const groups = new Map();
  for (const error of errors) {
    if (!groups.has(error.file)) groups.set(error.file, []);
    groups.get(error.file).push(error);
  }
  return [...groups.entries()]
    .map(([file, list]) => ({ file, errors: list }))
    .sort((a, b) => a.file.localeCompare(b.file));
}

const escapeCell = (text) => text.replace(/\|/g, "\\|").replace(/`/g, "'");

export function formatMarkdown(groups) {
  if (groups.length === 0) {
    return "No compiler errors found.\n";
  }
  const total = groups.reduce((sum, group) => sum + group.errors.length, 0);
  const lines = [
    `${total} compiler error${total === 1 ? "" : "s"} in ${groups.length} file${groups.length === 1 ? "" : "s"}.`,
    "",
    "| File | Errors | First error |",
    "| --- | --- | --- |",
  ];
  for (const { file, errors } of groups) {
    const first = errors[0];
    lines.push(`| \`${escapeCell(file)}\` | ${errors.length} | line ${first.line}: ${first.code ? `${first.code} ` : ""}${escapeCell(first.message).slice(0, 160)} |`);
  }
  return `${lines.join("\n")}\n`;
}

export function formatText(groups) {
  if (groups.length === 0) {
    return "No compiler errors found.\n";
  }
  return groups.map(({ file, errors }) => [
    `${file} (${errors.length})`,
    ...errors.slice(0, 5).map((error) => `  ${error.line}: ${error.code ? `${error.code} ` : ""}${error.message}`),
    ...(errors.length > 5 ? [`  … ${errors.length - 5} more`] : []),
  ].join("\n")).join("\n") + "\n";
}

function main() {
  const args = process.argv.slice(2);
  const markdown = args.includes("--markdown");
  const file = args.find((argument) => !argument.startsWith("--"));
  if (!file) {
    console.error("Usage: node scripts/compile-errors.mjs <build log> [--markdown]");
    process.exit(2);
  }
  const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
  const groups = groupByFile(parseErrors(fs.readFileSync(file, "utf8"), { root }));
  process.stdout.write(markdown ? formatMarkdown(groups) : formatText(groups));
}

// Real paths, so a symlinked checkout path still runs (see check.mjs).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(fileURLToPath(import.meta.url))) {
  main();
}
