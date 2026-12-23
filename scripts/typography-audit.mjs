// Typography audit for QML: counts font-size declarations and token use,
// and with --check rejects new legacy typeSize(number) calls (beyond
// scripts/typography-legacy-baseline.txt) and literal pixel/point sizes.
//
//   node scripts/typography-audit.mjs [--check] [path ...]
//
// Without paths, audits frontend/qml/App. Paths are relative to the
// repository root. Output matches the former Bash/Python audit exactly
// (scripts/test-typography-audit.mjs keeps a golden copy).
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);

const patterns = {
  legacy: /\btypeSize\(\s*([0-9]+(?:\.[0-9]+)?)\s*\)/g,
  literal: /font\.(?:pixelSize|pointSize)\s*:\s*([0-9]+(?:\.[0-9]+)?)\b/g,
  fontSize: /font\.(?:pixelSize|pointSize)\s*:/g,
  semantic: /\btext[A-Z][A-Za-z0-9]*Size\b/g,
  primitive: /\btype(?:Micro|Caption|Label|Control|Body|Title|Display)\b/g,
  weight: /font\.weight\s*:/g,
  tracking: /font\.letterSpacing\s*:/g,
  lineHeight: /\blineHeight\s*:/g,
  family: /font\.family\s*:/g,
};

// Python's str.splitlines() boundaries.
const lineBreak = /\r\n|[\n\r\v\f\x1c\x1d\x1e\x85\u2028\u2029]/;

function count(pattern, line) {
  return [...line.matchAll(pattern)].length;
}

function listQmlFiles(directory) {
  const files = [];
  for (const entry of fs.readdirSync(directory, { withFileTypes: true })) {
    const child = path.join(directory, entry.name);
    if (entry.isDirectory()) {
      files.push(...listQmlFiles(child));
    } else if (entry.isFile() && entry.name.endsWith(".qml")) {
      files.push(child);
    }
  }
  return files;
}

function comparePaths(left, right) {
  const a = left.split(path.sep);
  const b = right.split(path.sep);
  for (let index = 0; index < Math.min(a.length, b.length); index += 1) {
    if (a[index] !== b[index]) {
      return a[index] < b[index] ? -1 : 1;
    }
  }
  return a.length - b.length;
}

class AuditError extends Error {}

export function audit({ root, check = false, paths = [] }) {
  const out = [];
  const print = (line = "") => out.push(line);
  const requested = paths.length > 0 ? paths : ["frontend/qml/App"];

  const files = new Set();
  for (const requestedPath of requested) {
    const absolute = path.isAbsolute(requestedPath) ? requestedPath : path.join(root, requestedPath);
    const stat = fs.statSync(absolute, { throwIfNoEntry: false });
    if (stat?.isFile() && absolute.endsWith(".qml")) {
      files.add(absolute);
    } else if (stat?.isDirectory()) {
      for (const file of listQmlFiles(absolute)) {
        files.add(file);
      }
    } else {
      throw new AuditError(`Typography audit path not found: ${requestedPath}`);
    }
  }

  const sorted = [...files].sort(comparePaths);
  const legacyCounts = new Map();
  const legacyLocations = [];
  const literalLocations = [];
  const totals = { fontSize: 0, semantic: 0, primitive: 0, weight: 0, tracking: 0, lineHeight: 0, family: 0 };

  for (const file of sorted) {
    const relative = path.relative(root, file).split(path.sep).join("/");
    const lines = fs.readFileSync(file, "utf8").split(lineBreak);
    lines.forEach((line, index) => {
      for (const key of Object.keys(totals)) {
        totals[key] += count(patterns[key], line);
      }
      for (const match of line.matchAll(patterns.legacy)) {
        const key = `${relative}\0${match[1]}`;
        legacyCounts.set(key, (legacyCounts.get(key) ?? 0) + 1);
        legacyLocations.push([relative, index + 1, match[1]]);
      }
      for (const match of line.matchAll(patterns.literal)) {
        literalLocations.push([relative, index + 1, match[1]]);
      }
    });
  }

  print("Archivist typography audit");
  print(`Scope: ${requested.join(", ")}`);
  print(`QML files: ${sorted.length}`);
  print(`Font-size declarations: ${totals.fontSize}`);
  print(`Semantic size-token references: ${totals.semantic}`);
  print(`Primitive scale references: ${totals.primitive}`);
  print(`Legacy typeSize(number) calls: ${legacyLocations.length}`);
  print(`Literal pixel/point sizes: ${literalLocations.length}`);
  print(`Weight declarations: ${totals.weight}`);
  print(`Tracking declarations: ${totals.tracking}`);
  print(`Line-height declarations: ${totals.lineHeight}`);
  print(`Font-family declarations: ${totals.family}`);

  if (legacyLocations.length > 0) {
    print("\nLegacy size calls by requested value:");
    const bySize = new Map();
    for (const [, , size] of legacyLocations) {
      bySize.set(size, (bySize.get(size) ?? 0) + 1);
    }
    // Python's sorted() is stable, so equal floats keep first-seen order.
    const entries = [...bySize.entries()];
    entries.sort((left, right) => Number.parseFloat(left[0]) - Number.parseFloat(right[0]));
    for (const [size, total] of entries) {
      print(`  ${size}: ${total}`);
    }
  }

  if (literalLocations.length > 0) {
    print("\nLiteral font sizes:");
    for (const [relative, line, value] of literalLocations) {
      print(`  ${relative}:${line}  ${value}`);
    }
  }

  if (!check) {
    return { status: 0, output: out };
  }

  const baselinePath = path.join(root, "scripts/typography-legacy-baseline.txt");
  if (!fs.existsSync(baselinePath)) {
    throw new AuditError(`Missing typography baseline: ${baselinePath}`);
  }
  const baseline = new Map();
  for (const raw of fs.readFileSync(baselinePath, "utf8").split(lineBreak)) {
    const line = raw.trim();
    if (!line) {
      continue;
    }
    const first = line.indexOf("|");
    const second = line.indexOf("|", first + 1);
    if (first < 0 || second < 0) {
      throw new AuditError(`Malformed typography baseline line: ${line}`);
    }
    baseline.set(`${line.slice(0, first)}\0${line.slice(first + 1, second)}`, Number.parseInt(line.slice(second + 1), 10));
  }

  const regressions = [...legacyCounts.entries()]
    .map(([key, current]) => [...key.split("\0"), current])
    .sort((left, right) => (left[0] === right[0] ? (left[1] < right[1] ? -1 : left[1] > right[1] ? 1 : 0) : left[0] < right[0] ? -1 : 1))
    .filter(([file, size, current]) => current > (baseline.get(`${file}\0${size}`) ?? 0))
    .map(([file, size, current]) => [file, size, baseline.get(`${file}\0${size}`) ?? 0, current]);

  if (literalLocations.length > 0 || regressions.length > 0) {
    print("\nTypography check failed.");
    if (regressions.length > 0) {
      print("New or increased legacy typeSize(number) calls:");
      for (const [file, size, before, current] of regressions) {
        print(`  ${file}  typeSize(${size})  ${before} -> ${current}`);
      }
    }
    return { status: 1, output: out };
  }

  print("\nTypography check passed: no new legacy or literal font sizes.");
  return { status: 0, output: out };
}

function main(argv) {
  const paths = [];
  let check = false;
  for (const argument of argv) {
    if (argument === "--check") {
      check = true;
    } else if (argument === "-h" || argument === "--help") {
      console.log("Usage: scripts/qt-typography-audit [--check] [path ...]\n");
      console.log("Without paths, audits frontend/qml/App.");
      console.log("--check rejects new legacy typeSize(number) calls and literal font sizes.");
      return 0;
    } else {
      paths.push(argument);
    }
  }
  const root = path.resolve(path.dirname(scriptPath), "..");
  try {
    const { status, output } = audit({ root, check, paths });
    process.stdout.write(`${output.join("\n")}\n`);
    return status;
  } catch (error) {
    if (error instanceof AuditError) {
      console.error(error.message);
      return 1;
    }
    throw error;
  }
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  process.exitCode = main(process.argv.slice(2));
}
