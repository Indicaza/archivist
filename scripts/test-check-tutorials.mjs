import vm from "node:vm";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

import { PATHS, checkTutorials, declaredTargets, withoutComments } from "./check-tutorials.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

// A disposable copy of one checked file that a test may break.
function copyOf(t, key) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-tutorials-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const file = path.join(dir, path.basename(PATHS[key]));
  fs.copyFileSync(path.join(root, PATHS[key]), file);
  return file;
}

function editLessons(t, change) {
  const file = copyOf(t, "lessons");
  const catalog = JSON.parse(fs.readFileSync(file, "utf8"));
  change(catalog);
  fs.writeFileSync(file, JSON.stringify(catalog));
  return file;
}

test("the repository's lessons point at controls and conditions that exist", () => {
  assert.deepEqual(checkTutorials(), []);
});

test("dynamic target families resolve to the rail's and Settings' real ids", () => {
  const { ids, problems } = declaredTargets(Object.fromEntries(Object.entries(PATHS).map(([k, v]) => [k, path.join(root, v)])));
  assert.deepEqual(problems, []);
  assert.ok(ids.has("rail.navigation.navigator"));
  assert.ok(ids.has("settings.section.ai-providers"));
  assert.ok(ids.has("dock.split"));
  assert.ok(!ids.has("rail.navigation.custom."));
});

test("a lesson pointing at a removed control is reported", (t) => {
  const lessons = editLessons(t, (catalog) => {
    catalog.lessons.find((lesson) => lesson.id === "sidebar-terminal").steps[3].target = "dock.splitButtonOld";
  });
  assert.match(checkTutorials({ lessons }).join("\n"), /sidebar-terminal step 4 \(split\) points at "dock\.splitButtonOld"/);
});

test("a target that only appears in a comment doesn't count as declared", (t) => {
  const qml = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-tutorials-qml-"));
  t.after(() => fs.rmSync(qml, { recursive: true, force: true }));
  fs.writeFileSync(path.join(qml, "Example.qml"), [
    "// Usage:",
    '//     TutorialTarget { targetId: "dock.split" }',
    "/* TutorialTarget { targetId: \"dock.blocked\" } */",
    'Item { property string link: "https://example.invalid/x"; TutorialTarget { targetId: "dock.real" } }',
  ].join("\n"));
  const { ids } = declaredTargets({ qml, rail: path.join(root, PATHS.rail), settings: path.join(root, PATHS.settings) });
  assert.deepEqual([...ids], ["dock.real"]);
  assert.equal(withoutComments('a: "http://x" // note'), 'a: "http://x" ');
});

test("a lesson waiting for an unknown condition is reported", (t) => {
  const lessons = editLessons(t, (catalog) => {
    catalog.lessons[0].steps[0].doneWhen = "moon-full";
  });
  assert.match(checkTutorials({ lessons }).join("\n"), /waits for "moon-full", which isn't a condition/);
});

test("a state the app stopped evaluating is reported", (t) => {
  const states = copyOf(t, "states");
  fs.writeFileSync(states, fs.readFileSync(states, "utf8").replace('case "terminal-open":', 'case "terminal-shown":'));
  const problems = checkTutorials({ states }).join("\n");
  assert.match(problems, /state "terminal-open" is listed in capabilities\.json but CapabilityState\.qml doesn't evaluate it/);
  assert.match(problems, /CapabilityState\.qml evaluates "terminal-shown"/);
});

test("a registered action pointing at a missing control or state is reported", (t) => {
  const file = copyOf(t, "capabilities");
  const registry = JSON.parse(fs.readFileSync(file, "utf8"));
  const split = registry.capabilities.flatMap((capability) => capability.actions).find((action) => action.id === "workspace.panels.split");
  split.target = "dock.divide";
  split.produces = "moon-full";
  fs.writeFileSync(file, JSON.stringify(registry));
  const problems = checkTutorials({ capabilities: file }).join("\n");
  assert.match(problems, /workspace\.panels\.split points at "dock\.divide"/);
  assert.match(problems, /workspace\.panels\.split uses state "moon-full"/);
});

test("a demo action the player stopped performing is reported", (t) => {
  const player = copyOf(t, "player");
  fs.writeFileSync(player, fs.readFileSync(player, "utf8").replace('case "split": {', 'case "divide": {'));
  const problems = checkTutorials({ player }).join("\n");
  assert.match(problems, /demo action "split" is listed in demoActions\(\) but TutorialPlayer\.qml doesn't perform it/);
  assert.match(problems, /workspace\.panels\.split has operation "split", which TutorialPlayer\.qml can't perform/);
  assert.match(problems, /TutorialPlayer\.qml performs "divide"/);
});

test("a step with an unknown demo action is reported", (t) => {
  const lessons = editLessons(t, (catalog) => {
    catalog.lessons.find((lesson) => lesson.id === "sidebar-terminal").steps[3].demo.action = "teleport";
  });
  assert.match(checkTutorials({ lessons }).join("\n"), /step 4 \(split\) has demo action "teleport"/);
});

test("a removed rail item breaks lessons that point at it", (t) => {
  const rail = copyOf(t, "rail");
  fs.writeFileSync(rail, fs.readFileSync(rail, "utf8").replace('QStringLiteral("navigation.navigator")', 'QStringLiteral("navigation.files")'));
  assert.match(checkTutorials({ rail }).join("\n"), /points at "rail\.navigation\.navigator"/);
});

test("Help lists the quick tour once and preserves it in search", () => {
  const source = fs.readFileSync(path.join(root, "frontend/qml/App/Tutorials/HelpPopup.qml"), "utf8");
  const code = source.match(/    function visibleLessons\([^]*?\n    \}/)?.[0];
  assert.ok(code);
  const visibleLessons = vm.runInNewContext(code + "\nvisibleLessons");
  const rows = [{ id: "tour" }, { id: "terminal" }];
  assert.deepEqual(visibleLessons(rows, "tour", " "), rows.slice(1));
  assert.deepEqual(visibleLessons(rows, "tour", "quick"), rows);
});

test("the connection lesson waits for a verified provider", () => {
  const source = fs.readFileSync(path.join(root, PATHS.states), "utf8");
  const code = source.match(/    function holds\([^]*?\n    \}/)[0];
  const AISettings = { openAIKeyConfigured: true, health: () => ({ status: "offline" }) };
  const met = vm.runInNewContext(code + "\nholds", { AISettings });
  for (const state of ["configured", "checking", "invalid", "restricted", "unreachable", "none"]) {
    AISettings.connectionState = state;
    assert.equal(met("ai-connected"), false, state);
  }
  AISettings.connectionState = "connected";
  assert.equal(met("ai-connected"), true);
  AISettings.connectionState = "none";
  AISettings.health = () => ({ status: "connected" });
  assert.equal(met("ai-connected"), true);
});

test("Show me opens a catalog lesson and ignores unknown or empty links", () => {
  const source = fs.readFileSync(path.join(root, "frontend/qml/App/Workbench/Workspace/ChatMessage/RichMessageContent.qml"), "utf8");
  const code = source.match(/    function openSafeLink\([^]*?\n    \}/)[0];
  const { lessons } = JSON.parse(fs.readFileSync(path.join(root, PATHS.lessons), "utf8"));
  const starts = [];
  const external = [];
  const open = vm.runInNewContext(code + "\nopenSafeLink", {
    Tutorials: {
      lesson: id => lessons.find(row => row.id === id) || {},
      start: id => starts.push(id),
    },
    Qt: { openUrlExternally: url => external.push(url) },
  });
  open("archivist://lesson/sidebar-terminal");
  open("archivist://lesson/");
  open("archivist://lesson/invented");
  open("archivist://lesson/sidebar-terminal?run=1");
  open("https://example.org/");
  assert.deepEqual(starts, ["sidebar-terminal"]);
  assert.deepEqual(external, ["https://example.org/"]);
});

test("a /do link only asks first, and only for a lesson that exists", () => {
  const source = fs.readFileSync(path.join(root, "frontend/qml/App/Workbench/Workspace/ChatMessage/RichMessageContent.qml"), "utf8");
  const code = source.match(/    function openSafeLink\([^]*?\n    \}/)[0];
  const calls = [];
  const open = vm.runInNewContext(code + "\nopenSafeLink", {
    Tutorials: {
      lesson: (id) => (id === "composed-1" || id === "plain" ? { id } : {}),
      start: (id) => calls.push(["guide", id]),
      startIn: (id, mode) => (calls.push([mode, id]), true),
      // A lesson Archivist can't do anything in refuses Execute.
      startToExecute: (id) => (id === "composed-1" ? (calls.push(["confirm", id]), true) : false),
    },
    Qt: { openUrlExternally: () => calls.push(["external"]) },
  });
  open("archivist://lesson/composed-1/do");
  open("archivist://lesson/plain/do");
  open("archivist://lesson/invented/do");
  open("archivist://lesson/composed-1/do/now");
  assert.deepEqual(calls, [["confirm", "composed-1"], ["guide", "plain"]]);
});

test("waiting for a folder does not promise a nonexistent highlight", () => {
  const source = fs.readFileSync(path.join(root, PATHS.overlay), "utf8");
  // The card no longer tells people to use "the highlighted control" at all:
  // the ring is the hint, so a step with no ring can't promise one.
  assert.doesNotMatch(withoutComments(source), /highlighted control/);
});
