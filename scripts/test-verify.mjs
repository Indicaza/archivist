// Arguments and plan of the worktree verifier (scripts/verify.mjs).
//
//   node --test scripts/test-verify.mjs
import assert from "node:assert/strict";
import { test } from "node:test";
import { parseArguments, plan } from "./verify.mjs";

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
