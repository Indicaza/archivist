// M1 9b: every Archivist.Services registration goes through the list in
// qml_services.cpp, and every listed type is in the committed tooling
// metadata. Portable: reads source only. (The native qml-service-types test
// checks the metadata's signatures against a build.)
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (relative) => fs.readFileSync(path.join(root, relative), "utf8");
const main = read("frontend/src/main.cpp");
const registry = read("frontend/src/App/Services/qml_services.cpp");
const qmltypes = read("frontend/qml-tooling/Archivist/Services/plugins.qmltypes");

// No registration bypasses the list.
assert.doesNotMatch(
  main,
  /qmlRegister(SingletonInstance|Type|UncreatableType|SingletonType)\s*[<(]/,
  "Register Archivist.Services types with registerQmlService / registerQmlType (App/Services/qml_services.h).",
);

const listed = [...registry.matchAll(/(?:singleton|creatable)<([\w:]+)>\("(\w+)"\)/g)].map((match) => ({
  className: match[1],
  qmlName: match[2],
}));
assert.ok(listed.length > 0, "no services found in qml_services.cpp");
assert.equal(new Set(listed.map((entry) => entry.qmlName)).size, listed.length, "QML names must be unique");

// Each registerQmlService(&x) / registerQmlType<T>() in main.cpp has a listed class.
const declared = new Map(
  [...main.matchAll(/^\s+([\w:]+)\s+(\w+)(?:\(|;|\{)/gm)].map((match) => [match[2], match[1]]),
);
const registered = [
  ...[...main.matchAll(/registerQmlService\(&(\w+)\)/g)].map((match) => declared.get(match[1]) ?? `?${match[1]}`),
  ...[...main.matchAll(/registerQmlType<([\w:]+)>\(\)/g)].map((match) => match[1]),
];
const listedClasses = new Set(listed.map((entry) => entry.className));
assert.deepEqual(
  registered.filter((className) => !listedClasses.has(className)),
  [],
  "Registered in main.cpp but missing from qml_services.cpp",
);
assert.deepEqual(
  [...listedClasses].filter((className) => !registered.includes(className)),
  [],
  "Listed in qml_services.cpp but never registered in main.cpp",
);

// The committed metadata exports exactly the listed names.
const exported = [...qmltypes.matchAll(/exports: \["Archivist\.Services\/(\w+) 1\.0"\]/g)].map((match) => match[1]).sort();
assert.deepEqual(
  exported,
  listed.map((entry) => entry.qmlName).sort(),
  "plugins.qmltypes is out of date: run npm run qml:types",
);
for (const name of ["Docking", "Wiki", "Documents", "SemanticIndex"]) {
  const start = qmltypes.indexOf(`"Archivist.Services/${name} 1.0"`);
  const next = qmltypes.indexOf("Component {", start);
  const body = qmltypes.slice(start, next < 0 ? undefined : next);
  assert.match(body, /Property \{|Method \{/, `${name} needs completion metadata`);
}

console.log(`QML services test: PASS (${listed.length} types)`);
