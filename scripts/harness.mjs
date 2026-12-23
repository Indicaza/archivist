// Builds and runs archivist-harness, the developer tool that validates or
// runs a harness file (agents/README.md). `npm run harness -- <args>` runs this.
//
//   node scripts/harness.mjs validate agents/harnesses/three-agent-review.json
//   node scripts/harness.mjs run agents/harnesses/three-agent-review.json --library <folder>
//
// It uses the test build (build/frontend-test), which needs no WebEngine,
// and always runs in a disposable profile.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { build, resolveConfiguration, toolEnvironment } from "./native-config.mjs";

const config = resolveConfiguration("test");
const status = build(config, ["archivist-harness"]);
if (status !== 0) {
  console.error("harness: the build failed.");
  process.exit(status);
}

const name = process.platform === "win32" ? "archivist-harness.exe" : "archivist-harness";
const candidates = [
  path.join(config.buildDirectory, name),
  path.join(config.buildDirectory, config.buildType, name),
];
const binary = candidates.find((candidate) => fs.existsSync(candidate));
if (!binary) {
  console.error(`harness: built, but ${name} wasn't found in ${config.buildDirectory}.`);
  process.exit(1);
}

const result = spawnSync(binary, process.argv.slice(2), { stdio: "inherit", env: toolEnvironment() });
process.exit(result.status ?? 1);
