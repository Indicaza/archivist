// Layering check for the native code (M1 10a). See docs/ARCHITECTURE.md.
//
// 1. Core must not depend on the app layer: no file under frontend/src/Core
//    may include App/ headers or Qt Quick / QML headers.
// 2. Include loops between Core domains are recorded below. A new loop, or
//    a recorded loop that grows, fails; a loop that disappears is reported
//    so the list (and docs/ARCHITECTURE.md) can shrink.
//
// 3. Every path docs/ARCHITECTURE.md names must exist.
//
// `--root <dir>` checks another tree; the self-test uses it.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

// Domain loops that existed when the check was added. Each is the full set
// of domains that can reach each other through includes.
export const knownLoops = [
  ["AI", "Context", "Knowledge", "Retrieval"],
  ["Libraries", "Worktrees"],
];

const forbidden = [
  { pattern: /^App\//, why: "Core must not include the App layer" },
  { pattern: /^(QtQuick|QtQml|QtQuickControls2)(\/|$)/, why: "Core must not depend on Qt Quick or QML" },
  { pattern: /^(QQuick|QQml|QJSValue|QJSEngine)\w*(\.h)?$/, why: "Core must not depend on Qt Quick or QML" },
  { pattern: /^qqml\w*\.h$/, why: "Core must not depend on Qt Quick or QML" },
];

function sourceFiles(dir) {
  if (!fs.existsSync(dir)) return [];
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) return sourceFiles(full);
    return /\.(h|hpp|cpp|mm)$/.test(entry.name) ? [full] : [];
  });
}

function includesOf(file) {
  const text = fs.readFileSync(file, "utf8");
  return [...text.matchAll(/^\s*#\s*include\s*[<"]([^>"]+)[>"]/gm)].map((match) => ({
    target: match[1],
    line: text.slice(0, match.index).split("\n").length,
  }));
}

// The Core domain a header belongs to, or null.
function domainOf(srcRoot, absolute) {
  const relative = path.relative(path.join(srcRoot, "Core/Domains"), absolute).split(path.sep);
  return relative.length > 1 && relative[0] !== ".." ? relative[0] : null;
}

function resolveInclude(srcRoot, file, target) {
  const local = path.resolve(path.dirname(file), target);
  if (fs.existsSync(local)) return local;
  return path.resolve(srcRoot, target);
}

// Strongly connected components with more than one domain.
function loops(graph) {
  const nodes = [...new Set([...graph.keys(), ...[...graph.values()].flatMap((set) => [...set])])];
  const reach = new Map(nodes.map((node) => [node, new Set()]));
  for (const start of nodes) {
    const stack = [...(graph.get(start) ?? [])];
    while (stack.length > 0) {
      const next = stack.pop();
      if (reach.get(start).has(next)) continue;
      reach.get(start).add(next);
      stack.push(...(graph.get(next) ?? []));
    }
  }
  const seen = new Set();
  const result = [];
  for (const node of nodes.sort()) {
    if (seen.has(node)) continue;
    const component = nodes.filter((other) => other === node || (reach.get(node).has(other) && reach.get(other).has(node)));
    component.forEach((member) => seen.add(member));
    if (component.length > 1) result.push(component.sort());
  }
  return result;
}

export function checkLayers(srcRoot) {
  const coreDir = path.join(srcRoot, "Core");
  const violations = [];
  const graph = new Map();
  for (const file of sourceFiles(coreDir)) {
    const from = domainOf(srcRoot, file);
    for (const { target, line } of includesOf(file)) {
      for (const rule of forbidden) {
        if (rule.pattern.test(target)) {
          violations.push(`${path.relative(srcRoot, file).split(path.sep).join("/")}:${line} includes ${target} (${rule.why})`);
        }
      }
      if (!from) continue;
      const to = domainOf(srcRoot, resolveInclude(srcRoot, file, target));
      if (to && to !== from) {
        if (!graph.has(from)) graph.set(from, new Set());
        graph.get(from).add(to);
      }
    }
  }
  const found = loops(graph);
  const key = (loop) => loop.join(" ↔ ");
  const known = new Set(knownLoops.map(key));
  const newLoops = found.filter((loop) => !known.has(key(loop)));
  const goneLoops = knownLoops.filter((loop) => !found.some((other) => key(other) === key(loop)));
  return { violations, graph, loops: found, newLoops, goneLoops };
}

function selfTest() {
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-layers-"));
  try {
    const write = (relative, text) => {
      const full = path.join(temp, relative);
      fs.mkdirSync(path.dirname(full), { recursive: true });
      fs.writeFileSync(full, text);
    };
    write("App/Domains/Chat/chat_store.h", "#pragma once\n");
    write("Core/Domains/A/a.h", '#pragma once\n#include "Core/Domains/B/b.h"\n');
    write("Core/Domains/B/b.h", "#pragma once\n#include <QString>\n");
    let result = checkLayers(temp);
    assert.deepEqual(result.violations, [], "a clean tree passes");
    assert.deepEqual(result.loops, []);

    // A deliberately inverted dependency: Core reaching up into App and QML.
    write("Core/Domains/B/b.cpp", '#include "b.h"\n#include "App/Domains/Chat/chat_store.h"\n#include <QQmlEngine>\n#include <QtQuick/QQuickItem>\n');
    result = checkLayers(temp);
    assert.equal(result.violations.length, 3, result.violations.join("\n"));
    assert.match(result.violations[0], /Core\/Domains\/B\/b\.cpp:2 includes App\/Domains\/Chat\/chat_store\.h/);

    // A new loop between domains, through a same-directory relative include.
    write("Core/Domains/B/b.cpp", '#include "b.h"\n#include "../A/a.h"\n');
    result = checkLayers(temp);
    assert.deepEqual(result.violations, []);
    assert.deepEqual(result.newLoops, [["A", "B"]]);
  } finally {
    fs.rmSync(temp, { recursive: true, force: true });
  }
}

// Every repository path docs/ARCHITECTURE.md names must be in Git, or be a
// generated output Git ignores (the editor bundle, for one). Checking the
// working tree instead let a local build output pass here and fail on a
// fresh CI checkout.
function inGitOrIgnored(relative) {
  const tracked = spawnSync("git", ["ls-files", "--", relative], { cwd: repoRoot, encoding: "utf8" });
  if (tracked.status === 0 && tracked.stdout.trim().length > 0) return true;
  return spawnSync("git", ["check-ignore", "-q", "--no-index", "--", relative], { cwd: repoRoot }).status === 0;
}

function missingMapPaths() {
  const doc = fs.readFileSync(path.join(repoRoot, "docs/ARCHITECTURE.md"), "utf8");
  const paths = [...doc.matchAll(/`((?:frontend|scripts|docs)\/[^`\s<*]+)`/g)].map((match) => match[1]);
  assert.ok(paths.length > 20, "docs/ARCHITECTURE.md should name its entry points");
  return [...new Set(paths)]
    .filter((relative) => !inGitOrIgnored(relative))
    .map((relative) => `docs/ARCHITECTURE.md names ${relative}, which is not in Git. Update the map.`);
}

function main() {
  const rootArg = process.argv.indexOf("--root");
  const srcRoot = rootArg > 0 ? path.resolve(process.argv[rootArg + 1]) : path.join(repoRoot, "frontend/src");
  if (rootArg < 0) selfTest();

  const result = checkLayers(srcRoot);
  const problems = [...result.violations];
  if (rootArg < 0) problems.push(...missingMapPaths());
  for (const loop of result.newLoops) {
    problems.push(`New include loop between Core domains: ${loop.join(" ↔ ")}. Break it, or record it in knownLoops and docs/ARCHITECTURE.md if it is deliberate.`);
  }
  if (problems.length > 0) {
    console.error(problems.join("\n"));
    process.exit(1);
  }
  for (const loop of result.goneLoops) {
    console.log(`Note: the ${loop.join(" ↔ ")} loop is gone. Remove it from knownLoops and docs/ARCHITECTURE.md.`);
  }
  console.log(`Layer imports OK (${result.graph.size} Core domains include other domains; ${result.loops.length} recorded loops).`);
}

main();
