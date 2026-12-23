// Arguments and plan of the worktree verifier (scripts/verify.mjs).
//
//   node --test scripts/test-verify.mjs
import assert from "node:assert/strict";
import { test } from "node:test";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { lockSlot, parseArguments, plan } from "./verify.mjs";

test("a focused run builds and runs only the matching tests", () => {
  const options = parseArguments(["abc123", "-R", "^core-agents-test$"]);
  assert.deepEqual(plan(options).map((step) => step.slice(1)), [["scripts/native-test.mjs", "-R", "^core-agents-test$"]]);
  assert.equal(options.slot, "verify");
});

test("--full compiles app and tests once, then checks QML types and the smoke", () => {
  const steps = plan(parseArguments(["main", "--full"])).map((step) => step.slice(1).join(" "));
  assert.deepEqual(steps, [
    "run build:ide:cached",
    "scripts/native-test.mjs --with-app",
    "scripts/qml-types.mjs --check --build-dir build/frontend-test",
    "scripts/smoke.mjs --build-dir build/frontend-test",
  ]);
});

test("bad arguments are refused", () => {
  assert.throws(() => parseArguments([]), /Name the commit/);
  assert.throws(() => parseArguments(["main", "--slot", "../x"]), /plain name/);
  assert.throws(() => parseArguments(["main", "--full", "-R", "x"]), /drop -R or --full/);
});

test("a slot in use is refused, and a lock left by an exited process is taken over", () => {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "archivist verify "));
  try {
    const lock = path.join(directory, "verify.lock");
    const release = lockSlot(lock);
    assert.throws(() => lockSlot(lock), /slot verify is in use by process \d+; pass --slot/);
    release();
    fs.writeFileSync(lock, "999999999");
    lockSlot(lock)();
    assert.equal(fs.existsSync(lock), false);
  } finally {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});
