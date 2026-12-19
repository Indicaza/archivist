import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";
import vm from "node:vm";

const panel = readFileSync(new URL("../frontend/qml/App/Settings/AIProviders/AIConnectionPanel.qml", import.meta.url), "utf8");

function handler(name) {
  const match = panel.match(new RegExp("^([ ]*)function " + name + "\\(\\) \\{[\\s\\S]*?^\\1\\}", "m"));
  assert.ok(match, name);
  return match[0];
}

function entry(persistentStorageAvailable = true) {
  const calls = [];
  const context = vm.createContext({
    AISettings: { persistentStorageAvailable },
    checking: false,
    keyField: { text: "synthetic candidate" },
    keyCheck: {
      candidateReady: false,
      testCandidateKey: () => calls.push("check"),
      save: () => calls.push("save"),
      useForSession: () => calls.push("session"),
      cancel: () => calls.push("cancel"),
    },
    pasteTimer: { stop: () => calls.push("stop") },
  });
  vm.runInContext(["connectEntry", "closeEntry", "save"].map(handler).join("\n"), context);
  return { context, calls };
}

test("only the explicit action can adopt an accepted candidate", () => {
  assert.deepEqual(panel.match(/^.*\broot\.save\(\).*$/gm)?.map(line => line.trim()), ["onClicked: root.save()"]);
  assert.equal(panel.match(/keyCheck\.save\(/g)?.length, 1);
  assert.doesNotMatch(panel, /saveWhenChecked/);
  assert.match(panel, /visible: root\.keyCheck\.candidateReady[^{}]*onClicked: root\.save\(\)/);
});

test("Enter during a paste stops the timer and checks only once", () => {
  const { context, calls } = entry();
  context.connectEntry();
  context.checking = true;
  context.connectEntry();
  assert.deepEqual(calls.filter(call => call !== "stop"), ["check"]);
  assert.equal(calls[0], "stop");
});

test("cancelling after validation discards the candidate", () => {
  const { context, calls } = entry();
  context.connectEntry();
  context.keyCheck.candidateReady = true;
  context.closeEntry();
  assert.equal(context.keyField.text, "");
  assert.deepEqual(calls.filter(call => call !== "stop"), ["check", "cancel"]);
});

for (const persistent of [true, false]) {
  test("explicit confirmation selects " + (persistent ? "storage" : "session use"), () => {
    const { context, calls } = entry(persistent);
    context.save();
    assert.deepEqual(calls, []);
    context.keyCheck.candidateReady = true;
    context.save();
    assert.deepEqual(calls, [persistent ? "save" : "session"]);
    assert.equal(context.keyField.text, "");
  });
}
