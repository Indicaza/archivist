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
