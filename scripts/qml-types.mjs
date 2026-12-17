// Regenerates the QML tooling metadata for Archivist.Services (M1 9b):
// frontend/qml-tooling/Archivist/Services/plugins.qmltypes, from the C++
// types listed in frontend/src/App/Services/qml_services.cpp.
//
//   npm run qml:types                 write it, using the dev build
//   node scripts/qml-types.mjs --build-dir build/frontend-test
//
// Build first: it runs `archivist-qt --qml-types`. The native test
// qml-service-types fails while the committed file is out of date.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { resolveAppExecutable } from "./app-launcher.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
export const qmlTypesFile = path.join(root, "frontend/qml-tooling/Archivist/Services/plugins.qmltypes");

function main(argv) {
  const index = argv.indexOf("--build-dir");
  const buildDirectory = index >= 0 ? path.resolve(argv[index + 1] ?? "") : undefined;
  const app = resolveAppExecutable(root, buildDirectory);
  if (!app) {
    console.error(`No archivist-qt build found${buildDirectory ? ` in ${buildDirectory}` : ""}. Run npm run build first.`);
    return 1;
  }
  const result = spawnSync(app, ["--qml-types"], { encoding: "utf8" });
  if (result.status !== 0 || !result.stdout.startsWith("import QtQuick.tooling")) {
    console.error(`${app} --qml-types failed:\n${result.stderr}`);
    return 1;
  }
  const text = result.stdout.replace(/\r\n/g, "\n");
  const before = fs.existsSync(qmlTypesFile) ? fs.readFileSync(qmlTypesFile, "utf8") : "";
  fs.writeFileSync(qmlTypesFile, text);
  console.log(`${path.relative(root, qmlTypesFile)} ${before === text ? "unchanged" : "updated"} (from ${path.relative(root, app)})`);
  return 0;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  process.exitCode = main(process.argv.slice(2));
}
