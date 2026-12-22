// Where a checkout keeps its runtime files: logs, PID files and traces
// (M1 7e). Every launcher, stop script, check and diagnostic asks here, and
// the app follows the same rule (RuntimeTraceStore::configuredTracePath).
//
//   1. ARCHIVIST_RUNTIME_DIR, when set.
//   2. <ARCHIVIST_PROFILE_DIR>/runtime, for a disposable test profile.
//   3. <checkout>/runtime, so two checkouts never share PID files or logs.
//
// Layout: runtime/logs/ (frontend.log, check-*.log, runtime-trace.jsonl,
// diagnostics) and runtime/qt-dev-frontend.pid (+ .json).
//
// Before M1 7e this was backend/data/runtime. Nothing reads it any more,
// except the stop scripts, which still stop an app a previous version
// launched from there.
//
//   node scripts/runtime-paths.mjs            print the runtime folder
//   node scripts/runtime-paths.mjs logs       print the logs folder
//   node scripts/runtime-paths.mjs legacy     print the pre-7e folder
//   node scripts/runtime-paths.mjs tail [--follow]
//                                             show the app log (npm run dev:logs)
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
export const repositoryRoot = path.resolve(path.dirname(scriptPath), "..");

export function runtimeDirectory(root = repositoryRoot, env = process.env) {
  const explicit = (env.ARCHIVIST_RUNTIME_DIR ?? "").trim();
  if (explicit) {
    return path.resolve(explicit);
  }
  const profile = (env.ARCHIVIST_PROFILE_DIR ?? "").trim();
  if (profile) {
    return path.join(path.resolve(profile), "runtime");
  }
  return path.join(root, "runtime");
}

export function logsDirectory(root = repositoryRoot, env = process.env) {
  return path.join(runtimeDirectory(root, env), "logs");
}

export function legacyRuntimeDirectory(root = repositoryRoot) {
  return path.join(root, "backend", "data", "runtime");
}

export function lastLines(text, count) {
  const lines = text.split(/\r?\n/);
  if (lines.at(-1) === "") {
    lines.pop();
  }
  return lines.slice(-count);
}

// Prints the end of the app log, then (with follow) whatever is appended,
// polling so it works the same on macOS, Linux and Windows.
function tailLog(follow) {
  const file = path.join(logsDirectory(), "frontend.log");
  if (!fs.existsSync(file) && !follow) {
    console.error(`No app log yet at ${file}. Start the app with npm run dev.`);
    process.exit(1);
  }
  let offset = 0;
  if (fs.existsSync(file)) {
    const text = fs.readFileSync(file, "utf8");
    for (const line of lastLines(text, 200)) {
      console.log(line);
    }
    offset = Buffer.byteLength(text);
  }
  if (!follow) {
    return;
  }
  setInterval(() => {
    let size = 0;
    try {
      size = fs.statSync(file).size;
    } catch {
      return;
    }
    if (size < offset) {
      offset = 0;
    }
    if (size > offset) {
      const fd = fs.openSync(file, "r");
      const chunk = Buffer.alloc(size - offset);
      fs.readSync(fd, chunk, 0, chunk.length, offset);
      fs.closeSync(fd);
      process.stdout.write(chunk);
      offset = size;
    }
  }, 250);
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  const what = process.argv[2] ?? "runtime";
  const printers = {
    runtime: () => runtimeDirectory(),
    logs: () => logsDirectory(),
    legacy: () => legacyRuntimeDirectory(),
  };
  if (what === "tail") {
    tailLog(process.argv.includes("--follow"));
  } else if (printers[what]) {
    console.log(printers[what]());
  } else {
    console.error(`Usage: node scripts/runtime-paths.mjs [${Object.keys(printers).join("|")}|tail [--follow]]`);
    process.exit(2);
  }
}
