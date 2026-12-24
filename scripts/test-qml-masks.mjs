// Two QML mistakes that only show at runtime.
//
// A containmentMask must be an item (an id, or an Item/Shape declared in
// place). Qt ignores a plain QtObject with a QML `contains` function, with
// only a log line, and the area then takes the pointer over its whole
// rectangle: a relationship line swallowed clicks meant for the canvas
// beside it. Portable: reads source only.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

function qmlFiles(directory) {
  return fs.readdirSync(directory, { withFileTypes: true }).flatMap((entry) => {
    const full = path.join(directory, entry.name);
    if (entry.isDirectory()) return qmlFiles(full);
    return entry.name.endsWith(".qml") ? [full] : [];
  });
}

export function ignoredMasks(source) {
  return [...source.matchAll(/containmentMask\s*:\s*(QtObject|QObject)\b/g)].map(
    (match) => source.slice(0, match.index).split("\n").length,
  );
}

assert.deepEqual(ignoredMasks("MouseArea { containmentMask: band }"), []);
assert.deepEqual(ignoredMasks("MouseArea {\n  containmentMask: QtObject { function contains(p) { return true } }\n}"), [2]);

// A position bound to mapToItem() is worked out once, usually before layout
// has placed the item, and never again: the Studio menu opened off the left
// edge of the window. Position from properties instead (x, width), which
// QML keeps up to date.
export function frozenPositions(source) {
  return [...source.matchAll(/^[ \t]*(?:x|y)\s*:[^\n]*\bmapToItem\(/gm)].map(
    (match) => source.slice(0, match.index).split("\n").length,
  );
}

assert.deepEqual(frozenPositions("Popup {\n  x: button.x + button.width / 2\n}"), []);
assert.deepEqual(frozenPositions("Popup {\n  x: Math.round(button.mapToItem(null, 0, 0).x)\n}"), [2]);

const problems = [];
for (const file of qmlFiles(path.join(root, "frontend/qml"))) {
  const source = fs.readFileSync(file, "utf8");
  for (const line of ignoredMasks(source)) {
    problems.push(`${path.relative(root, file)}:${line} uses a QtObject as containmentMask; Qt ignores it. Use an Item or a Shape.`);
  }
  for (const line of frozenPositions(source)) {
    problems.push(`${path.relative(root, file)}:${line} binds a position to mapToItem(), which is not re-evaluated. Use x and width.`);
  }
}
assert.deepEqual(problems, [], problems.join("\n"));
console.log("QML masks OK");

// Repainting the floor on the processor made every sidebar drag, pan and
// zoom in the Studio cost twice as much. The painted canvas is for the
// software renderer only; everywhere else a shader draws it.
const grid = fs.readFileSync(path.join(root, "frontend/qml/App/Graph/GraphGrid.qml"), "utf8");
const [shaded, painted] = grid.split("Canvas {");
assert.match(shaded, /fragmentShader: "shaders\/grid\.frag\.qsb"/);
assert.doesNotMatch(shaded, /requestPaint/, "the graph's floor repaints outside its software canvas");
assert.match(painted, /visible: root\.software/);
assert.match(painted, /enabled: root\.software/);

// Cards snap to the lines that are drawn.
const drawn = fs.readFileSync(path.join(root, "frontend/qml/App/Graph/SpatialTokens.qml"), "utf8").match(/gridStep: ([\d.]+)/)[1];
const snapped = fs.readFileSync(path.join(root, "frontend/src/Core/Domains/Studio/studio_document.h"), "utf8").match(/gridStep = ([\d.]+)/)[1];
assert.equal(Number(drawn), Number(snapped), "the drawn grid and the snapping grid differ");
console.log("Graph floor OK");

// Every way into the Studio starts a new chat: the top bar, a Studio left
// open behind Home, and an app that was closed in it. And its notice bar,
// whose Keep would make the Studio the project's layout, stays away.
const dock = fs.readFileSync(path.join(root, "frontend/qml/App/Workbench/Dock/DockWorkspace.qml"), "utf8").replace(/\r\n/g, "\n");
const body = (name) => dock.slice(dock.indexOf(`function ${name}(`)).split("\n    }\n")[0];
assert.match(body("onWorkspaceRestored"), /studioFound = root\.inStudio/);
assert.match(body("refreshFoundStudio"), /startStudioChat\(\)/);
assert.equal(body("enterStudio").match(/startStudioChat\(\)/g).length, 2);
assert.match(body("startStudioChat"), /if \(chatStoreBusy\)[\s\S]*studioChatOwed = true/);
assert.match(dock, /open: arrangement\.since !== undefined && !root\.inStudio/);
console.log("Studio entry OK");
