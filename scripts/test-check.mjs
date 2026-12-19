// The portable check runner (scripts/check.mjs): stops at the failing
// step, fails a step that changes tracked files, checks committed diffs
// against a merge base, and lists skipped tests with reasons. Uses a
// throwaway git repository and a test plan instead of the real checks.
//
//   node --test scripts/test-check.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

const checkScript = path.join(path.dirname(fileURLToPath(import.meta.url)), "check.mjs");
const temporaryRoots = [];
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

function git(cwd, ...args) {
  const result = spawnSync("git", ["-c", "user.email=test@example.invalid", "-c", "user.name=test", ...args], { cwd, encoding: "utf8" });
  assert.equal(result.status, 0, `git ${args.join(" ")}: ${result.stderr}`);
  return result.stdout.trim();
}

function makeRepo() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), "archivist check "));
  temporaryRoots.push(root);
  git(root, "init", "-q", "-b", "main");
  fs.writeFileSync(path.join(root, "tracked.txt"), "original\n");
  git(root, "add", ".");
  git(root, "commit", "-qm", "base");
  return root;
}

function runCheck(root, plan, args = []) {
  const planFile = path.join(root, "..", `${path.basename(root)}-plan.json`);
  fs.writeFileSync(planFile, JSON.stringify(plan));
  temporaryRoots.push(planFile);
  const result = spawnSync(process.execPath, [checkScript, "fast", "--root", root, ...args], {
    encoding: "utf8",
    env: { ...process.env, ARCHIVIST_CHECK_PLAN: planFile, ARCHIVIST_CHECK_BASE: "" },
  });
  return { status: result.status, output: result.stdout + result.stderr };
}

const marker = (root) => path.join(root, "..", `${path.basename(root)}-ran-third`);

describe("check runner", () => {
  test("stops at the failing step with its exit status", () => {
    const root = makeRepo();
    const result = runCheck(root, [
      { name: "First", commands: [["node", "-e", "console.log('first ok')"]] },
      { name: "Second", commands: [["node", "-e", "console.error('second broke'); process.exit(3)"]] },
      { name: "Third", commands: [["node", "-e", `require('fs').writeFileSync(${JSON.stringify(marker(root))}, 'x')`]] },
    ]);
    assert.equal(result.status, 3, result.output);
    assert.match(result.output, /First\s+PASS/);
    assert.match(result.output, /Second\s+FAIL/);
    assert.match(result.output, /second broke/);
    assert.equal(fs.existsSync(marker(root)), false, "later steps did not run");
  });

  test("a failing test is named even when it scrolled out of the tail", () => {
    const root = makeRepo();
    fs.writeFileSync(path.join(root, "early.test.mjs"), [
      "import assert from 'node:assert/strict';",
      "import { test } from 'node:test';",
      "test('the early one', () => { assert.equal(1, 2, 'one is not two'); });",
    ].join("\n"));
    fs.writeFileSync(path.join(root, "late.test.mjs"), [
      "import { test } from 'node:test';",
      "for (let i = 0; i < 20; i += 1) test(`later ${i}`, () => {});",
    ].join("\n"));
    const result = runCheck(root, [
      { name: "Tests", commands: [["node", "--test", "--test-concurrency=1", "--test-reporter=tap", "early.test.mjs", "late.test.mjs"]] },
    ]);
    assert.equal(result.status, 1, result.output);
    const tail = result.output.slice(result.output.indexOf("Last output lines:"));
    assert.doesNotMatch(tail, /the early one/, "the failure is outside the tail");
    assert.match(result.output, /Failed tests:\n\s*not ok \d+ - .*\n.*one is not two/);
  });

  test("a step that changes tracked files fails even if it exits 0", () => {
    const root = makeRepo();
    const result = runCheck(root, [
      { name: "Rewriter", commands: [["node", "-e", "require('fs').writeFileSync('tracked.txt', 'changed\\n')"]] },
    ]);
    assert.equal(result.status, 1, result.output);
    assert.match(result.output, /Rewriter changed tracked files: tracked\.txt/);
  });

  test("a clean run passes, leaves tracked files unchanged and lists skips", () => {
    const root = makeRepo();
    fs.writeFileSync(path.join(root, "skipping.test.mjs"), [
      "import { test } from 'node:test';",
      "test('runs', () => {});",
      "test('needs a GPU', { skip: 'no GPU on this runner' }, () => {});",
    ].join("\n"));
    const result = runCheck(root, [
      { name: "Tests", commands: [["node", "--test", "--test-reporter=tap", "skipping.test.mjs"]] },
    ]);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /FAST CHECKS PASSED/);
    assert.match(result.output, /Skipped tests \(1\):\n\s+\[Tests\] needs a GPU: no GPU on this runner/);
    assert.match(result.output, /Diff hygiene \(committed changes\)\s+SKIP \(no base branch/);
    assert.equal(fs.readFileSync(path.join(root, "tracked.txt"), "utf8"), "original\n");
  });

  test("committed whitespace errors since the merge base fail", () => {
    const root = makeRepo();
    git(root, "checkout", "-qb", "feature");
    fs.writeFileSync(path.join(root, "new.txt"), "trailing space \n");
    git(root, "add", ".");
    git(root, "commit", "-qm", "feature");
    const result = runCheck(root, [], ["--base", "main"]);
    assert.equal(result.status, 1, result.output);
    assert.match(result.output, /Diff hygiene \(working tree\)\s+PASS/);
    assert.match(result.output, /Diff hygiene \(committed changes\)\s+FAIL/);
    assert.match(result.output, /new\.txt:1: trailing whitespace/);
  });

  test("uncommitted whitespace errors fail", () => {
    const root = makeRepo();
    fs.writeFileSync(path.join(root, "tracked.txt"), "original \n");
    const result = runCheck(root, []);
    assert.equal(result.status, 1, result.output);
    assert.match(result.output, /tracked\.txt:1: trailing whitespace/);
  });
});
