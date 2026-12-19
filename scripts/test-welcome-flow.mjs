import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const flow = readFileSync(new URL("../frontend/qml/App/Workbench/Home/Welcome/WelcomeFlow.qml", import.meta.url), "utf8");

test("the folder description can wrap and determines card height", () => {
  const card = flow.slice(flow.indexOf("id: choice"), flow.indexOf("id: interestsStep"));
  assert.doesNotMatch(card, /maximumLineCount|elide:/);
  assert.match(card, /Layout.preferredHeight: .*choiceBody.implicitHeight/);
});

test("progress follows the chosen path, including an already configured provider", () => {
  const code = flow.match(/    function progressText\([^]*?\n    \}/)?.[0];
  assert.ok(code);
  const { progressText } = vm.runInNewContext(code + "\n({ progressText })");
  assert.equal(progressText("start", false, false), "");
  assert.equal(progressText("interests", false, false), "Step 1 of 3");
  assert.equal(progressText("view", true, false), "Step 2 of 2");
  assert.equal(progressText("connect", true, false), "Step 3 of 3");
  assert.equal(progressText("connect", false, true), "");
  assert.equal(progressText("done", true, false), "");
});

test("direct connection returns to the composer without sending or touching the draft", () => {
  const events = [];
  const root = { composerRequested: () => events.push("composer") };
  const code = flow.match(/    function finishConnect\([^]*?\n    \}/)[0];
  vm.runInNewContext(code + "\nfinishConnect()", {
    root, afterConnect: "conversation", Onboarding: { complete: () => events.push("complete") },
  });
  assert.deepEqual(events, ["complete", "composer"]);
});

test("view previews grow to fit wrapped titles, suggestions and descriptions", () => {
  const card = flow.slice(flow.indexOf("id: viewCard"), flow.indexOf("id: connectStep"));
  assert.doesNotMatch(card, /maximumLineCount|elide:/);
  assert.match(card, /Layout.preferredHeight: .*viewDescription.implicitHeight/);
  assert.match(card, /viewHeading.y \+ viewHeading.implicitHeight/);
});
