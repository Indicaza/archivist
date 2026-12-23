import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";

import { mentions, randomDate, renderings, verify, writeFixture } from "./harness-acceptance.mjs";

const date = { year: 2028, month: 3, day: 11 };
const decoy = { year: 2027, month: 9, day: 2 };

function report({ status = "completed", answer = "Launch: March 11, 2028 (notes/plan.md)", level = "executor_artifact", reason = "accepted", usage = 120 } = {}) {
  return {
    status,
    tasks: [
      { id: "t1", memberId: "lead", status, result: { summary: answer }, events: [{ eventType: "task.usage", payload: { inputTokens: usage, outputTokens: 10, tokenSource: "provider" } }] },
      { id: "t2", parentTaskId: "t1", memberId: "worker", status: "completed", statusReason: reason, result: { artifacts: [{ evidence: { level } }] }, events: [] },
      { id: "t3", parentTaskId: "t2", memberId: "reviewer", status: "completed", events: [] },
    ],
  };
}

test("a grounded, reviewed answer with the real date passes", () => {
  assert.deepEqual(verify(report(), { date, decoy }).problems, []);
});

test("the date is recognised however the model writes it", () => {
  for (const form of renderings(date)) assert.ok(mentions(`It is ${form}.`, date), form);
  assert.ok(!mentions("It is March 12, 2028.", date));
});

test("each failure is reported", () => {
  const problems = (overrides) => verify(report(overrides), { date, decoy }).problems.join("\n");
  assert.match(problems({ answer: "Launch: September 2, 2027" }), /doesn't name the launch date[\s\S]*dropped draft date/);
  assert.match(problems({ status: "failed" }), /ended failed/);
  assert.match(problems({ level: "unsupported" }), /cites no artifact/);
  assert.match(problems({ reason: "rejected" }), /no worker result was accepted/);
  assert.match(problems({ usage: 0 }), /no usage/);
  assert.match(verify(null, { date, decoy }).problems.join("\n"), /without a report/);
});

test("fixtures hold the date and the decoy, and dates vary", (t) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-acceptance-test-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  writeFixture(dir, date, decoy);
  const plan = fs.readFileSync(path.join(dir, "notes", "plan.md"), "utf8");
  assert.ok(plan.includes("March 11, 2028") && plan.includes("September 2, 2027"));
  const seen = new Set(Array.from({ length: 20 }, () => renderings(randomDate())[0]));
  assert.ok(seen.size > 1);
});
