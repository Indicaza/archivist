// The typography check (scripts/typography-audit.mjs --check) passes on
// this checkout, catches deliberate violations in a fixture, and produces
// exactly the output of the former Bash/Python audit (golden files in
// scripts/test-fixtures/typography).
//
//   node --test scripts/test-typography-audit.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const auditScript = path.join(repoRoot, "scripts/typography-audit.mjs");
const fixtures = "scripts/test-fixtures/typography";

const temporaryRoots = [];
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

function write(root, relativePath, content) {
  const file = path.join(root, relativePath);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, content);
}

function makeFixture(baseline) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-typography-"));
  temporaryRoots.push(root);
  write(root, "scripts/typography-audit.mjs", fs.readFileSync(auditScript));
  write(root, "scripts/typography-legacy-baseline.txt", baseline);
  write(root, "frontend/qml/App/Clean.qml", "Text {\n    font.pixelSize: root.theme.textCaptionSize\n}\n");
  write(
    root,
    "frontend/qml/App/Legacy.qml",
    "Text {\n    font.pixelSize: root.theme.typeSize(9)\n}\n",
  );
  return root;
}

function check(root) {
  return spawnSync(process.execPath, [path.join(root, "scripts/typography-audit.mjs"), "--check"], {
    cwd: root,
    encoding: "utf8",
  });
}

describe("typography check", () => {
  test("passes on this checkout", () => {
    const result = spawnSync(process.execPath, [auditScript, "--check"], { cwd: repoRoot, encoding: "utf8" });
    assert.equal(result.status, 0, result.stdout + result.stderr);
  });

  // Node resolves a script's own path, so a "run as a program" check that
  // compares it with argv[1] silently did nothing through a symlink (every
  // macOS temp folder is one). The check now compares real paths.
  test("runs when started through a symlinked folder", () => {
    const root = makeFixture("frontend/qml/App/Legacy.qml|9|1\n");
    const link = path.join(fs.mkdtempSync(path.join(os.tmpdir(), "archivist-typography-link-")), "checkout");
    temporaryRoots.push(path.dirname(link));
    fs.symlinkSync(root, link, process.platform === "win32" ? "junction" : "dir");
    const result = spawnSync(process.execPath, [path.join(link, "scripts/typography-audit.mjs"), "--check"], { cwd: link, encoding: "utf8" });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    assert.match(result.stdout, /typeSize/, "the audit ran and printed its report");
  });

  test("passes when legacy calls stay within the baseline", () => {
    const root = makeFixture("frontend/qml/App/Legacy.qml|9|1\n");
    const result = check(root);
    assert.equal(result.status, 0, result.stdout + result.stderr);
  });

  test("fails on a new legacy call in a file without a baseline entry", () => {
    const root = makeFixture("frontend/qml/App/Legacy.qml|9|1\n");
    write(root, "frontend/qml/App/Clean.qml", "Text {\n    font.pixelSize: root.theme.typeSize(11)\n}\n");
    const result = check(root);
    assert.equal(result.status, 1);
    assert.match(result.stdout, /Clean\.qml\s+typeSize\(11\)\s+0 -> 1/);
  });

  test("fails when a baselined file gains another call", () => {
    const root = makeFixture("frontend/qml/App/Legacy.qml|9|1\n");
    fs.appendFileSync(path.join(root, "frontend/qml/App/Legacy.qml"), "Text { font.pixelSize: root.theme.typeSize(9) }\n");
    const result = check(root);
    assert.equal(result.status, 1);
    assert.match(result.stdout, /Legacy\.qml\s+typeSize\(9\)\s+1 -> 2/);
  });

  test("fails on a literal pixel or point size", () => {
    for (const literal of ["font.pixelSize: 12", "font.pointSize: 9.5"]) {
      const root = makeFixture("frontend/qml/App/Legacy.qml|9|1\n");
      write(root, "frontend/qml/App/Literal.qml", `Text {\n    ${literal}\n}\n`);
      const result = check(root);
      assert.equal(result.status, 1, literal);
      assert.match(result.stdout, /Literal\.qml:2/);
    }
  });

  test("output matches the golden copy from the former Bash/Python audit", () => {
    for (const [name, args, status] of [["audit", [], 0], ["check", ["--check"], 1]]) {
      const result = spawnSync(process.execPath, [auditScript, ...args, `${fixtures}/qml`], {
        cwd: repoRoot,
        encoding: "utf8",
      });
      assert.equal(result.status, status, name);
      assert.equal(result.stdout, fs.readFileSync(path.join(repoRoot, fixtures, `expected-${name}.txt`), "utf8"), name);
    }
  });

  test("the Mac/Linux wrapper runs the same audit", { skip: process.platform === "win32" ? "Bash wrapper" : false }, () => {
    const result = spawnSync("bash", [path.join(repoRoot, "scripts/qt-typography-audit"), "--check"], { cwd: repoRoot, encoding: "utf8" });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    assert.match(result.stdout, /Typography check passed/);
  });

  test("a missing path fails", () => {
    const result = spawnSync(process.execPath, [auditScript, "no/such/dir"], { cwd: repoRoot, encoding: "utf8" });
    assert.equal(result.status, 1);
    assert.match(result.stderr, /Typography audit path not found: no\/such\/dir/);
  });
});
