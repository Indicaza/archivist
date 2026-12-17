// The typography check (scripts/qt-typography-audit --check) passes on this
// checkout and catches deliberate violations in a fixture.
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
const auditScript = path.join(repoRoot, "scripts/qt-typography-audit");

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
  write(root, "scripts/qt-typography-audit", fs.readFileSync(auditScript));
  fs.chmodSync(path.join(root, "scripts/qt-typography-audit"), 0o755);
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
  return spawnSync("bash", [path.join(root, "scripts/qt-typography-audit"), "--check"], {
    cwd: root,
    encoding: "utf8",
  });
}

describe("typography check", () => {
  test("passes on this checkout", () => {
    const result = spawnSync("bash", [auditScript, "--check"], { cwd: repoRoot, encoding: "utf8" });
    assert.equal(result.status, 0, result.stdout + result.stderr);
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
});
