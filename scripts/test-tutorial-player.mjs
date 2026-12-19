// TutorialPlayer.qml's own functions against fake stores: what Show me
// (demonstrate) and Do it for me (execute) do to the workspace, and that a
// demonstration always puts it back unless the person keeps it.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const player = readFileSync(new URL("../frontend/qml/App/Tutorials/TutorialPlayer.qml", import.meta.url), "utf8");

const names = [
  "reducedMotion", "readingTime", "shellState", "restoreShell", "arrangementAvailable", "beginPractice", "endPractice",
  "stopTimers", "enterStep", "describe", "fail", "press", "perform", "advance", "togglePause", "stepBack", "finish",
  "keepLayout", "plannedSteps",
];

function timer() {
  return { running: false, interval: 0, restart() { this.running = true; }, stop() { this.running = false; } };
}

function harness({ mode = "demonstrate", collectionId = "col-1", pending = false, step = {}, stepWaits = true, targets = {} } = {}) {
  const calls = [];
  const Shell = {
    homeActive: true, panelId: "navigation.home", panelOpen: true,
    goHome() { calls.push(["goHome"]); this.homeActive = true; },
    returnToWorkspace() { calls.push(["returnToWorkspace"]); this.homeActive = false; },
    showPanel(id) { calls.push(["showPanel", id]); this.panelId = id; this.panelOpen = true; },
    restorePanel(id, open) { calls.push(["restorePanel", id, open]); this.panelId = id; this.panelOpen = open; },
  };
  const Docking = {
    collectionId,
    temporaryArrangement: pending ? { since: 1 } : {},
    runAgentRequest(request) { calls.push(["runAgentRequest", JSON.parse(JSON.stringify(request))]); return { ok: true, status: "applied" }; },
    putBackArrangement() { calls.push(["putBack"]); },
    keepArrangement() { calls.push(["keep"]); },
    undo() { calls.push(["undo"]); },
  };
  const Tutorials = {
    stepIndex: 3, stepCount: 6, lessonId: "sidebar-terminal", enteredForward: true,
    targets: (id) => targets[id] ?? [],
    next() { calls.push(["next"]); },
    back() { calls.push(["back"]); },
    steps: () => [],
  };
  const context = vm.createContext({
    root: { theme: { reducedMotion: false }, stepSatisfied: false, step },
    Shell, Docking, Tutorials, String, Math, Boolean,
    mode, playing: true, step, demo: step.demo ?? {}, action: (step.demo ?? {}).action ?? "",
    isLast: false, stepWaits, held: false, phase: "", note: "", practicing: false, practiceMode: "",
    practiceLessonId: "", shellBefore: null, canArrange: false, arranged: false, keep: false, finishing: false,
    checkpoints: [], doneList: [], report: "",
    leadTimer: timer(), readTimer: timer(), watchdog: timer(),
  });
  const code = names.map((name) => {
    const body = player.match(new RegExp(`    function ${name}\\([^]*?\\n    \\}`))?.[0];
    assert.ok(body, `${name} is defined in TutorialPlayer.qml`);
    return body;
  }).join("\n");
  vm.runInContext(code, context);
  return { context, calls, Shell, Docking };
}

const split = { title: "Split the panel", demo: { action: "split", narration: "Splitting the panel." } };
const terminal = { title: "Start a terminal", demo: { action: "terminal", narration: "Starting a terminal." } };
const folder = { title: "Open a folder first", demo: { action: "simulate", narration: "Choosing a folder is yours." } };

test("a demonstration splits on a practice panel and puts everything back when it ends", () => {
  const { context, calls } = harness({ step: split });
  context.beginPractice();
  context.perform();
  const request = calls.find((call) => call[0] === "runAgentRequest")[1];
  assert.equal(request.action, "add");
  assert.equal(request.name, "Practice");
  assert.equal(request.explicit, true);
  assert.equal(context.arranged, true);
  vm.runInContext("Shell.showPanel('navigation.navigator'); Shell.returnToWorkspace()", context);
  context.endPractice();
  assert.ok(calls.some((call) => call[0] === "putBack"), "the practice arrangement is put back");
  assert.deepEqual(calls.find((call) => call[0] === "restorePanel"), ["restorePanel", "navigation.home", true]);
  assert.ok(calls.some((call) => call[0] === "goHome"), "Home comes back as it was");
});

test("Keep this layout keeps the arrangement instead of putting it back", () => {
  const { context, calls } = harness({ step: split });
  context.beginPractice();
  context.perform();
  context.keepLayout();
  context.endPractice();
  assert.ok(calls.some((call) => call[0] === "keep"));
  assert.ok(!calls.some((call) => call[0] === "putBack"));
});

test("a demonstration only describes a split it couldn't put back", () => {
  for (const options of [{ pending: true }, { collectionId: "" }]) {
    const { context, calls } = harness({ step: split, ...options });
    context.beginPractice();
    context.perform();
    assert.ok(!calls.some((call) => call[0] === "runAgentRequest"));
    assert.equal(context.phase, "described");
    context.endPractice();
    assert.ok(!calls.some((call) => call[0] === "putBack"));
  }
});

test("a demonstration never starts a terminal; Do it for me presses the real button", () => {
  let pressed = 0;
  const button = { visible: true, enabled: true, clicked: () => { pressed += 1; } };
  const shown = harness({ step: terminal, targets: { "dock.newTerminal": [button] } });
  shown.context.beginPractice();
  shown.context.perform();
  assert.equal(pressed, 0);
  assert.equal(shown.context.phase, "described");

  const done = harness({ mode: "execute", step: terminal, targets: { "dock.newTerminal": [button] } });
  done.context.beginPractice();
  done.context.perform();
  assert.equal(pressed, 1);
  assert.equal(done.context.phase, "done");
});

test("Do it for me leaves choosing a folder to the person", () => {
  const { context, calls } = harness({ mode: "execute", step: folder });
  context.beginPractice();
  context.enterStep(false);
  assert.equal(context.phase, "yours");
  assert.equal(context.leadTimer.running, false);
  assert.deepEqual(calls, []);
});

test("stopping Do it for me says what already happened and leaves it in place", () => {
  const { context, calls } = harness({ mode: "execute", step: split });
  context.beginPractice();
  context.perform();
  context.endPractice();
  assert.equal(context.report, "Stopped. Already done: split the panel.");
  assert.ok(!calls.some((call) => call[0] === "putBack"));

  const untouched = harness({ mode: "execute", step: folder });
  untouched.context.beginPractice();
  untouched.context.endPractice();
  assert.equal(untouched.context.report, "Stopped. Nothing was changed.");
});

test("Back undoes the previous step's change, then waits for Play", () => {
  const { context, calls } = harness({ step: split });
  context.beginPractice();
  context.perform();
  vm.runInContext("Tutorials.stepIndex = 4", context);
  context.stepBack();
  assert.ok(calls.some((call) => call[0] === "undo"));
  assert.deepEqual(calls.at(-1), ["back"]);
  assert.equal(context.held, true);
  assert.deepEqual(JSON.parse(JSON.stringify(context.checkpoints)), []);
});

test("the end of a demonstration waits for Keep or Put back", () => {
  const { context, calls } = harness({ step: { title: "Done", body: "Done." }, stepWaits: false });
  context.isLast = true;
  context.advance();
  assert.equal(context.phase, "end");
  assert.ok(!calls.some((call) => call[0] === "next"));
});
