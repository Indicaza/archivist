// The Intelligence Lab from the command line (src/Core/Domains/Lab/LAB.md).
// `npm run lab -- <command>` runs this; so does `npm run observatory -- lab <command>`.
//
//   npm run lab -- capabilities
//   npm run lab -- run lab/experiments/evidence-retrieval.yaml
//   npm run lab -- compare <run id> --json
//
// It builds archivist-lab in the test build (build/frontend-test, no
// WebEngine needed) unless ARCHIVIST_LAB_BINARY names a built one, then runs
// it with the arguments given. Build output goes to stderr, so `--json`
// output on stdout stays one clean envelope for programs and agents.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";
import { buildArguments, buildEnvironment, configure, resolveConfiguration, toolEnvironment } from "./native-config.mjs";

export function labBinary({ env = process.env, log = console.error } = {}) {
  if (env.ARCHIVIST_LAB_BINARY) {
    return fs.existsSync(env.ARCHIVIST_LAB_BINARY) ? env.ARCHIVIST_LAB_BINARY : null;
  }
  const config = resolveConfiguration("test");
  if (configure(config, { ifNeeded: true, log }) !== 0) {
    return null;
  }
  const built = spawnSync("cmake", buildArguments(config, ["archivist-lab"]), {
    stdio: ["ignore", 2, 2],
    env: buildEnvironment(),
  });
  if ((built.status ?? 1) !== 0) {
    log("lab: the build failed.");
    return null;
  }
  const name = process.platform === "win32" ? "archivist-lab.exe" : "archivist-lab";
  return [path.join(config.buildDirectory, name), path.join(config.buildDirectory, config.buildType, name)].find((candidate) => fs.existsSync(candidate)) ?? null;
}

export function runLab(args, { env = process.env } = {}) {
  const binary = labBinary({ env });
  if (!binary) {
    if (args.includes("--json")) {
      process.stdout.write(`${JSON.stringify({
        schema: "archivist.lab.response",
        schemaVersion: 1,
        operation: args[0] ?? "",
        ok: false,
        error: { code: "BUILD_FAILED", message: "archivist-lab couldn't be built; see stderr." },
      }, null, 2)}\n`);
    }
    return 1;
  }
  const result = spawnSync(binary, args, { stdio: "inherit", env: toolEnvironment(env) });
  return result.status ?? 1;
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? "").href) {
  process.exit(runLab(process.argv.slice(2)));
}
