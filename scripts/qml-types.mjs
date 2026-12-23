// Regenerates the QML tooling metadata for Archivist.Services (M1 9b):
// frontend/qml-tooling/Archivist/Services/plugins.qmltypes, from the C++
// types listed in frontend/src/App/Services/qml_services.cpp.
//
//   npm run qml:types                 write it, using the dev build
//   node scripts/qml-types.mjs --check        fail if the committed file is stale
//   node scripts/qml-types.mjs --build-dir build/frontend-test
//
// Build first: it runs `archivist-qt --qml-types`. CI and check:pre-pr run
// --check --build-dir build/frontend-test after `native-test --with-app`
// has built the app and the tests in that one directory.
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
  const before = fs.existsSync(qmlTypesFile) ? fs.readFileSync(qmlTypesFile, "utf8").replace(/\r\n/g, "\n") : "";
  if (argv.includes("--check")) {
    if (before !== text) {
      console.error(`${path.relative(root, qmlTypesFile)} no longer matches the registered C++ types. Run npm run qml:types and commit the result.`);
      return 1;
    }
    console.log(`${path.relative(root, qmlTypesFile)} matches the registered C++ types (${path.relative(root, app)})`);
    return 0;
  }
  fs.writeFileSync(qmlTypesFile, text);
  console.log(`${path.relative(root, qmlTypesFile)} ${before === text ? "unchanged" : "updated"} (from ${path.relative(root, app)})`);
  return 0;
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(fileURLToPath(import.meta.url))) {
  process.exitCode = main(process.argv.slice(2));
}
