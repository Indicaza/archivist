import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";

import { filesWithKeys, mentions, parseOptions, prepareSpec, randomDate, renderings, verify, writeFixture } from "./harness-acceptance.mjs";
import { objection } from "./harness-scripted-provider.mjs";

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

test("a run that costs more than its cap fails", () => {
  const costly = report();
  costly.tasks[0].budget = { chargedMicros: 300 };
  costly.tasks[1].budget = { chargedMicros: 201 };
  assert.match(verify(costly, { date, decoy, capMicros: 500 }).problems.join("\n"), /over its cap/);
  assert.deepEqual(verify(costly, { date, decoy, capMicros: 501 }).problems, []);
});

test("options are read strictly, so a typo never spends money", () => {
  assert.equal(parseOptions([]).allowPaid, false);
  assert.equal(parseOptions([]).maxSpendMicros, 0);
  const options = parseOptions(["--allow-paid", "--max-spend", "1.50", "--engine", "worker=local:qwen3:8b"]);
  assert.equal(options.maxSpendMicros, 1_500_000);
  assert.deepEqual(options.engines.worker, { provider: "local", model: "qwen3:8b" });
  for (const args of [["--max-spend", "$5"], ["--max-spend", "0"], ["--max-spend"], ["--allow-payed"], ["--runs", "0"], ["--engine", "worker=gpt"]]) {
    assert.throws(() => parseOptions(args), undefined, args.join(" "));
  }
});

test("budgets shrink to a run's share and never grow", () => {
  const shipped = JSON.parse(fs.readFileSync(new URL("../agents/harnesses/three-agent-review.json", import.meta.url), "utf8"));
  const cap = shipped.limits.budgetMicros;
  const half = prepareSpec(shipped, parseOptions(["--engine", "worker=openai:gpt-6-luna"]), cap / 2);
  assert.equal(half.limits.budgetMicros, cap / 2);
  for (const [index, member] of half.members.entries()) assert.equal(member.budgetMicros, shipped.members[index].budgetMicros / 2);
  assert.deepEqual(half.members.map((member) => member.engine.model), ["gpt-6.1-terra", "gpt-6-luna", "gpt-6.1-terra"]);
  assert.equal(prepareSpec(shipped, parseOptions([]), cap * 10).limits.budgetMicros, cap);
  assert.throws(() => prepareSpec(shipped, parseOptions(["--engine", "boss=openai:gpt-6-luna"]), cap), /no member "boss"/);
});

test("a key anywhere in a run's files is found", (t) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-acceptance-test-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  fs.mkdirSync(path.join(dir, "profile", "settings"), { recursive: true });
  fs.writeFileSync(path.join(dir, "report.json"), "{}");
  assert.deepEqual(filesWithKeys(dir), []);
  fs.writeFileSync(path.join(dir, "profile", "settings", "a.ini"), "x=sk-scripted-not-a-real-key-0000\n");
  assert.equal(filesWithKeys(dir).length, 1);
});

test("the scripted server objects to what the real one would", () => {
  const good = {
    store: false, include: ["reasoning.encrypted_content"], max_output_tokens: 10,
    input: [{ role: "user", content: "x" }, { type: "reasoning", id: "rs_1", encrypted_content: "sealed-rs_1" }, { type: "function_call", call_id: "c1" }],
  };
  assert.equal(objection(good, "Bearer k", "k"), "");
  assert.match(objection(good, "Bearer other", "k"), /wrong key/);
  assert.match(objection({ ...good, store: true }, "Bearer k", "k"), /store/);
  assert.match(objection({ ...good, include: [] }, "Bearer k", "k"), /reasoning/);
  assert.match(objection({ ...good, input: [good.input[0], good.input[2]] }, "Bearer k", "k"), /without its reasoning/);
});
