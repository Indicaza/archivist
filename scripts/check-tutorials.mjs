#!/usr/bin/env node
// Fails when a lesson points at something the app no longer has (onboarding
// milestone 5). Runs without a build, in check:fast.
//
// Lessons live in frontend/src/Core/Domains/Tutorials/lessons.json. Each
// step may name a target (a control marked with TutorialTarget in QML) and
// a condition to wait for. This script checks that:
//
//   - every target a lesson names is declared by a TutorialTarget, either
//     literally (targetId: "dock.split") or through a known family
//     (targetId: "rail." + id, resolved from the rail's ids);
//   - every condition a lesson waits for is listed in conditionIds() in
//     tutorial_catalog.cpp, and TutorialOverlay.qml evaluates exactly the
//     conditions conditionIds() lists;
//   - every demo a step carries is listed in demoActions(), and
//     TutorialPlayer.qml performs exactly the actions demoActions() lists.
//
// Rename or remove a control and its lessons fail here, not in front of a
// person.
//
//   node scripts/check-tutorials.mjs

import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

export const PATHS = {
  lessons: "frontend/src/Core/Domains/Tutorials/lessons.json",
  capabilities: "frontend/src/Core/Domains/Capabilities/capabilities.json",
  registry: "frontend/src/Core/Domains/Capabilities/capability_registry.cpp",
  states: "frontend/qml/App/Capabilities/CapabilityState.qml",
  catalog: "frontend/src/Core/Domains/Tutorials/tutorial_catalog.cpp",
  overlay: "frontend/qml/App/Tutorials/TutorialOverlay.qml",
  player: "frontend/qml/App/Tutorials/TutorialPlayer.qml",
  qml: "frontend/qml",
  rail: "frontend/src/Core/Domains/Shell/shell_navigation.h",
  settings: "frontend/qml/App/Settings/SettingsDialog.qml",
};

function qmlFiles(directory) {
  const out = [];
  for (const entry of fs.readdirSync(directory, { withFileTypes: true })) {
    const full = path.join(directory, entry.name);
    if (entry.isDirectory()) out.push(...qmlFiles(full));
    else if (entry.name.endsWith(".qml")) out.push(full);
  }
  return out;
}

// Ids a dynamic target family can produce, read from the code that owns
// them. A new family needs a resolver here.
const FAMILIES = {
  "rail.": (paths) => {
    const source = fs.readFileSync(paths.rail, "utf8");
    const block = source.match(/namespace RailIds\s*\{([\s\S]*?)\}/);
    if (!block) return null;
    return [...block[1].matchAll(/inline const QString (\w+) = QStringLiteral\("([^"]+)"\)/g)]
      .filter((match) => !match[1].endsWith("Prefix"))
      .map((match) => match[2]);
  },
  "settings.section.": (paths) => {
    const source = fs.readFileSync(paths.settings, "utf8");
    const block = source.match(/readonly property var sections:\s*\[([\s\S]*?)\]/);
    if (!block) return null;
    return [...block[1].matchAll(/id:\s*"([^"]+)"/g)].map((match) => match[1]);
  },
};

// A usage example in a comment declares nothing: only live QML counts.
// Strings are kept whole, so "http://…" in a string isn't cut.
export function withoutComments(source) {
  return source.replace(/("(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')|\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, (match, string) => string ?? "");
}

export function declaredTargets(paths) {
  const literal = new Set();
  const families = new Set();
  const problems = [];
  for (const file of qmlFiles(paths.qml)) {
    const text = withoutComments(fs.readFileSync(file, "utf8"));
    for (const match of text.matchAll(/TutorialTarget\s*\{([^}]*)\}/g)) {
      const body = match[1];
      const dynamic = body.match(/targetId:\s*"([^"]+)"\s*\+/);
      const plain = body.match(/targetId:\s*"([^"]+)"\s*(?:$|[\n;}])/m);
      if (dynamic) families.add(dynamic[1]);
      else if (plain) literal.add(plain[1]);
      else problems.push(`${path.relative(root, file)}: a TutorialTarget's targetId must be a string, or "prefix." + an id`);
    }
  }
  const ids = new Set(literal);
  for (const prefix of families) {
    const resolve = FAMILIES[prefix];
    const members = resolve ? resolve(paths) : null;
    if (!members) {
      problems.push(`target family "${prefix}" has no resolver in scripts/check-tutorials.mjs (or its source moved)`);
      continue;
    }
    for (const member of members) ids.add(prefix + member);
  }
  return { ids, problems };
}

function readCapabilities(paths) {
  return JSON.parse(fs.readFileSync(paths.capabilities, "utf8"));
}

// "always" plus the registry's states: what conditionIds() returns.
export function catalogConditions(paths) {
  const states = (readCapabilities(paths).states ?? []).map((state) => state.id);
  return states.length > 0 ? ["always", ...states] : [];
}

// The registry's operations() plus the catalog's own ("simulate"): what
// demoActions() returns.
export function catalogDemoActions(paths) {
  const listed = (file, name) => {
    const source = fs.readFileSync(file, "utf8");
    const block = source.match(new RegExp(`QStringList ${name}\\(\\)\\s*\\{([\\s\\S]*?)\\n\\}`));
    return block ? [...block[1].matchAll(/QStringLiteral\("([^"]+)"\)/g)].map((match) => match[1]) : [];
  };
  const operations = listed(paths.registry, "operations");
  return operations.length > 0 ? [...operations, ...listed(paths.catalog, "demoActions")] : [];
}

export function playerDemoActions(paths) {
  const source = withoutComments(fs.readFileSync(paths.player, "utf8"));
  const block = source.match(/function perform\(\)\s*\{([\s\S]*?)\n    \}/);
  return block ? [...block[1].matchAll(/case "([^"]+)":/g)].map((match) => match[1]) : [];
}

// The states CapabilityState.qml evaluates, plus "always", which the
// overlay handles itself.
export function overlayConditions(paths) {
  const source = fs.readFileSync(paths.states, "utf8");
  const block = source.match(/function holds\(id\)\s*\{([\s\S]*?)\n    \}/);
  const states = block ? [...block[1].matchAll(/case "([^"]+)":/g)].map((match) => match[1]) : [];
  return states.length > 0 ? ["always", ...states] : [];
}

export function checkTutorials(overrides = {}) {
  const paths = Object.fromEntries(Object.entries({ ...PATHS, ...overrides }).map(([key, value]) => [key, path.resolve(root, value)]));
  const problems = [];

  let catalog;
  try {
    catalog = JSON.parse(fs.readFileSync(paths.lessons, "utf8"));
  } catch (error) {
    return [`lessons.json can't be read: ${error.message}`];
  }

  const conditions = catalogConditions(paths);
  const evaluated = overlayConditions(paths);
  if (conditions.length === 0) problems.push("capabilities.json lists no states (or moved)");
  if (evaluated.length === 0) problems.push("CapabilityState.qml's holds() handles no states (or moved)");
  for (const id of conditions) {
    if (!evaluated.includes(id)) problems.push(`state "${id}" is listed in capabilities.json but CapabilityState.qml doesn't evaluate it`);
  }
  for (const id of evaluated) {
    if (!conditions.includes(id)) problems.push(`CapabilityState.qml evaluates "${id}", which capabilities.json doesn't list`);
  }

  const actions = catalogDemoActions(paths);
  const performed = playerDemoActions(paths);
  if (actions.length === 0) problems.push("operations() in capability_registry.cpp lists no operations (or moved)");
  for (const id of actions) {
    if (!performed.includes(id)) problems.push(`demo action "${id}" is listed in demoActions() but TutorialPlayer.qml doesn't perform it`);
  }
  for (const id of performed) {
    if (!actions.includes(id)) problems.push(`TutorialPlayer.qml performs "${id}", which demoActions() doesn't list`);
  }

  const targets = declaredTargets(paths);
  problems.push(...targets.problems);

  // Every registered action points at a control that exists, waits on
  // states the app evaluates, and uses an operation the player performs.
  for (const capability of readCapabilities(paths).capabilities ?? []) {
    for (const action of capability.actions ?? []) {
      const where = `capability action ${action.id}`;
      const param = action.target?.match(/\{(\w+)\}/);
      if (action.target && !param && !targets.ids.has(action.target)) {
        problems.push(`${where} points at "${action.target}", which no TutorialTarget declares`);
      }
      for (const state of [...(action.requires ?? []), ...(action.produces ? [action.produces] : [])]) {
        if (!conditions.includes(state)) problems.push(`${where} uses state "${state}", which isn't evaluated`);
      }
      if (action.operation && !performed.includes(action.operation)) {
        problems.push(`${where} has operation "${action.operation}", which TutorialPlayer.qml can't perform`);
      }
    }
  }

  for (const lesson of catalog.lessons ?? []) {
    (lesson.steps ?? []).forEach((step, index) => {
      const where = `lesson ${lesson.id} step ${index + 1} (${step.id ?? "no id"})`;
      if (step.target && !targets.ids.has(step.target)) {
        problems.push(`${where} points at "${step.target}", which no TutorialTarget declares`);
      }
      if (step.demo && !actions.includes(step.demo.action)) {
        problems.push(`${where} has demo action "${step.demo.action}", which TutorialPlayer.qml can't perform`);
      }
      const doneWhen = step.doneWhen ?? "always";
      if (!conditions.includes(doneWhen)) {
        problems.push(`${where} waits for "${doneWhen}", which isn't a condition`);
      }
    });
  }
  return problems;
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(fileURLToPath(import.meta.url))) {
  const problems = checkTutorials();
  if (problems.length > 0) {
    console.error(`Tutorials: ${problems.length} stale or broken lesson reference(s)`);
    for (const problem of problems) console.error(`  - ${problem}`);
    process.exit(1);
  }
  const catalog = JSON.parse(fs.readFileSync(path.join(root, PATHS.lessons), "utf8"));
  const steps = catalog.lessons.reduce((sum, lesson) => sum + lesson.steps.length, 0);
  console.log(`Tutorials ok: ${catalog.lessons.length} lessons, ${steps} steps, every target and condition exists.`);
}
