// Builds and runs the Archivist desktop app in the foreground on macOS,
// Linux and Windows, and stops only instances this checkout launched.
//
//   node scripts/app-launcher.mjs dev  [--skip-build] [-- app args]   npm run dev
//   node scripts/app-launcher.mjs run  [-- app args]                  run without building
//   node scripts/app-launcher.mjs stop                                npm run dev:stop
//   node scripts/app-launcher.mjs path                                print the executable
//
// The app's output goes to the terminal and to runtime/logs/frontend.log
// (see scripts/runtime-paths.mjs). Ctrl+C (or closing the terminal)
// stops the app and everything it started, then the launcher exits with
// 130; otherwise it exits with the app's own exit code.
//
// Ownership: each launch records its PID and executable in
// runtime/qt-dev-frontend.pid (+ .json). `stop` and the
// pre-launch cleanup only terminate that recorded process, and only if it
// is still running this checkout's executable, so another checkout or an
// unrelated process that reused the PID stays alive.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { resolveConfiguration } from "./native-config.mjs";
import { legacyRuntimeDirectory, runtimeDirectory } from "./runtime-paths.mjs";

const scriptPath = fileURLToPath(import.meta.url);
const defaultRoot = path.resolve(path.dirname(scriptPath), "..");
const windows = process.platform === "win32";

function pathsIn(runtime) {
  return {
    runtime,
    log: path.join(runtime, "logs", "frontend.log"),
    pidFile: path.join(runtime, "qt-dev-frontend.pid"),
    recordFile: path.join(runtime, "qt-dev-frontend.json"),
  };
}

export function runtimePaths(root, env = process.env) {
  return pathsIn(runtimeDirectory(root, env));
}

// Where a launcher from before M1 7e recorded its instance.
export function legacyRuntimePaths(root) {
  return pathsIn(legacyRuntimeDirectory(root));
}

// Every place a debug build can put the app: the macOS bundle, a Linux
// executable, a Windows .exe, and a multi-config generator's Debug/ folder.
export function appExecutableCandidates(root, buildDirectory = path.join(root, "build", "frontend-debug")) {
  return [
    path.join(buildDirectory, "archivist-qt.app", "Contents", "MacOS", "archivist-qt"),
    path.join(buildDirectory, "archivist-qt"),
    path.join(buildDirectory, "archivist-qt.exe"),
    path.join(buildDirectory, "Debug", "archivist-qt.exe"),
  ];
}

export function resolveAppExecutable(root, buildDirectory) {
  return appExecutableCandidates(root, buildDirectory).find((candidate) => {
    try {
      return fs.statSync(candidate).isFile();
    } catch {
      return false;
    }
  }) ?? "";
}

function isAlive(pid) {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === "EPERM";
  }
}

// What a process is running: its executable and command line, or "" for
// each when it can't be read.
function processIdentity(pid) {
  if (windows) {
    const result = spawnSync("powershell.exe", [
      "-NoProfile", "-Command",
      `$p = Get-CimInstance Win32_Process -Filter "ProcessId=${pid}"; if ($p) { $p.ExecutablePath; $p.CommandLine }`,
    ], { encoding: "utf8" });
    const [executable = "", commandLine = ""] = result.status === 0 ? result.stdout.split(/\r?\n/) : [];
    return { executable: executable.trim(), commandLine: commandLine.trim() };
  }
  if (process.platform === "linux") {
    try {
      return {
        executable: fs.readlinkSync(`/proc/${pid}/exe`),
        commandLine: fs.readFileSync(`/proc/${pid}/cmdline`, "utf8").split("\0").filter(Boolean).join("\0"),
      };
    } catch {
      // Fall through to ps.
    }
  }
  const result = spawnSync("ps", ["-p", String(pid), "-o", "command="], { encoding: "utf8" });
  return { executable: "", commandLine: result.status === 0 ? result.stdout.trim() : "" };
}

function sameFile(left, right) {
  const normalize = (value) => {
    try {
      return fs.realpathSync(value);
    } catch {
      return path.resolve(value);
    }
  };
  const a = normalize(left);
  const b = normalize(right);
  return windows ? a.toLowerCase() === b.toLowerCase() : a === b;
}

function runsExecutable(pid, executable) {
  const { executable: running, commandLine } = processIdentity(pid);
  if (running && sameFile(running, executable)) {
    return true;
  }
  if (!commandLine) {
    return false;
  }
  // Linux: NUL-separated argv, so compare whole arguments. macOS/Windows:
  // one string, so look for the path as a whole word (the app itself, or a
  // script run by an interpreter).
  if (commandLine.includes("\0")) {
    return commandLine.split("\0").slice(0, 2).some((argument) => sameFile(argument, executable));
  }
  const unquoted = commandLine.replaceAll('"', "");
  const index = unquoted.indexOf(executable);
  if (index < 0) {
    return false;
  }
  const after = unquoted[index + executable.length];
  return after === undefined || after === " ";
}

function readRecord(paths) {
  try {
    return JSON.parse(fs.readFileSync(paths.recordFile, "utf8"));
  } catch {
    const pid = Number.parseInt(fs.existsSync(paths.pidFile) ? fs.readFileSync(paths.pidFile, "utf8") : "", 10);
    return Number.isInteger(pid) ? { pid, executable: "" } : null;
  }
}

function writeRecord(paths, record) {
  fs.mkdirSync(paths.runtime, { recursive: true });
  fs.writeFileSync(paths.pidFile, `${record.pid}\n`);
  fs.writeFileSync(paths.recordFile, `${JSON.stringify(record, null, 2)}\n`);
}

function clearRecord(paths, pid) {
  const record = readRecord(paths);
  if (!record || record.pid === pid) {
    fs.rmSync(paths.pidFile, { force: true });
    fs.rmSync(paths.recordFile, { force: true });
  }
}

function signalTree(pid, force) {
  if (windows) {
    spawnSync("taskkill", ["/PID", String(pid), "/T", ...(force ? ["/F"] : [])], { stdio: "ignore" });
    return;
  }
  const signal = force ? "SIGKILL" : "SIGTERM";
  try {
    // The launcher starts the app as a process-group leader, so this
    // reaches the app and everything it started.
    process.kill(-pid, signal);
  } catch {
    try {
      process.kill(pid, signal);
    } catch {
      // Already gone.
    }
  }
}

async function waitForExit(pid, milliseconds) {
  const deadline = Date.now() + milliseconds;
  while (Date.now() < deadline) {
    if (!isAlive(pid)) {
      return true;
    }
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  return !isAlive(pid);
}

export async function terminate(pid, { graceMilliseconds = 4000 } = {}) {
  signalTree(pid, false);
  if (!(await waitForExit(pid, graceMilliseconds))) {
    signalTree(pid, true);
    await waitForExit(pid, 2000);
  }
}

// Stops the instance this checkout recorded, if it is still ours.
// An instance a launcher from before M1 7e recorded is stopped the same way.
export async function stopOwned(root, { executable, log = console.log } = {}) {
  let stopped = false;
  let noted = false;
  for (const paths of [runtimePaths(root), legacyRuntimePaths(root)]) {
    const record = readRecord(paths);
    if (!record) {
      continue;
    }
    const expected = record.executable || executable || resolveAppExecutable(root);
    if (!isAlive(record.pid)) {
      clearRecord(paths, record.pid);
      continue;
    }
    if (!expected || !runsExecutable(record.pid, expected)) {
      clearRecord(paths, record.pid);
      log(`Leaving process ${record.pid} alone: it is not this checkout's Archivist.`);
      noted = true;
      continue;
    }
    log(`Stopping Archivist (${record.pid})...`);
    await terminate(record.pid);
    clearRecord(paths, record.pid);
    log("Archivist stopped.");
    stopped = true;
  }
  if (!stopped && !noted) {
    log("No Archivist instance launched from this checkout is running.");
  }
  return stopped;
}

// Runs a build step. Steps are Node scripts started with process.execPath,
// so no shell is needed. On Windows a shell would split
// C:\Program Files\nodejs\node.exe at the space and fail with
// "'C:\Program' is not recognized". Only .cmd shims need one.
export function runStep(command, args, root) {
  const shell = windows && /\.(cmd|bat)$/i.test(command);
  const result = spawnSync(command, args, { cwd: root, stdio: "inherit", shell });
  if (result.error) {
    throw new Error(`${command} could not start: ${result.error.message}`);
  }
  return result.status ?? 1;
}

function build(root) {
  console.log("Preparing Archivist IDE shell...");
  let status = runStep(process.execPath, [path.join(root, "scripts", "build-ide.mjs")], root);
  if (status !== 0) {
    return status;
  }
  console.log("Building Archivist...");
  status = runStep(process.execPath, [path.join(root, "scripts", "native-build.mjs"), "debug"], root);
  return status;
}

function tailFile(file, lines) {
  try {
    return fs.readFileSync(file, "utf8").split(/\r?\n/).slice(-lines - 1).join("\n");
  } catch {
    return "";
  }
}

// The environment the app starts with. A Windows GUI app with no console
// sends Qt's log to the debugger instead of stderr, which would leave the
// terminal and runtime/logs/frontend.log without the app's own lines.
export function appEnvironment(env = process.env, platform = process.platform) {
  if (platform !== "win32" || env.QT_FORCE_STDERR_LOGGING !== undefined) {
    return env;
  }
  return { ...env, QT_FORCE_STDERR_LOGGING: "1" };
}

export async function launch(root, { executable, args = [], env = process.env, startupMilliseconds = 750 } = {}) {
  const paths = runtimePaths(root);
  if (!executable) {
    throw new Error(
      `The Archivist executable was not found. Looked for:\n  ${appExecutableCandidates(root).join("\n  ")}\n`
        + "Run npm run build first.",
    );
  }

  fs.mkdirSync(path.dirname(paths.log), { recursive: true });
  const logStream = fs.createWriteStream(paths.log, { flags: "w" });
  const child = spawn(executable, args, {
    cwd: root,
    env: appEnvironment(env),
    stdio: ["ignore", "pipe", "pipe"],
    detached: !windows,
    windowsHide: false,
  });

  const spawned = await new Promise((resolve) => {
    child.once("spawn", () => resolve(null));
    child.once("error", (error) => resolve(error));
  });
  if (spawned) {
    logStream.end();
    throw new Error(`Archivist could not start (${executable}): ${spawned.message}`);
  }

  writeRecord(paths, { pid: child.pid, executable, root, started: new Date().toISOString() });
  for (const stream of [child.stdout, child.stderr]) {
    stream.on("data", (chunk) => {
      process.stdout.write(chunk);
      logStream.write(chunk);
    });
  }

  console.log(`Archivist is running (PID ${child.pid}). Log: ${paths.log}`);
  console.log("Press Ctrl+C to stop.\n");

  let stopping = false;
  const exited = new Promise((resolve) => {
    child.once("exit", (code, signal) => resolve({ code, signal }));
  });
  const stop = async (signal) => {
    if (stopping) {
      return;
    }
    stopping = true;
    console.log(`\nStopping Archivist (${signal})...`);
    await terminate(child.pid);
  };
  const handlers = {};
  for (const signal of ["SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK"]) {
    handlers[signal] = () => void stop(signal);
    try {
      process.on(signal, handlers[signal]);
    } catch {
      // Signal not supported on this platform.
    }
  }

  const startedAt = Date.now();
  const { code, signal } = await exited;
  for (const [name, handler] of Object.entries(handlers)) {
    process.off(name, handler);
  }
  if (!windows) {
    // The app has exited; stop anything it left running in its group.
    try {
      process.kill(-child.pid, "SIGTERM");
    } catch {
      // Nothing left.
    }
  }
  await new Promise((resolve) => logStream.end(resolve));
  clearRecord(paths, child.pid);

  if (stopping) {
    console.log("Archivist stopped.");
    return 130;
  }
  if (Date.now() - startedAt < startupMilliseconds || (code ?? 1) !== 0) {
    console.error(`\nArchivist exited ${signal ? `on ${signal}` : `with code ${code}`}.`);
    const tail = tailFile(paths.log, 40);
    if (tail.trim()) {
      console.error(`Last log lines (${paths.log}):\n${tail}`);
    }
  } else {
    console.log("\nArchivist exited.");
  }
  return signal ? 1 : code ?? 1;
}

function parseArguments(argv) {
  const separator = argv.indexOf("--");
  const own = separator >= 0 ? argv.slice(0, separator) : argv;
  const appArgs = separator >= 0 ? argv.slice(separator + 1) : [];
  const options = { command: own[0] ?? "dev", skipBuild: false, root: defaultRoot, executable: "", appArgs };
  for (let index = 1; index < own.length; index += 1) {
    const argument = own[index];
    if (argument === "--skip-build") {
      options.skipBuild = true;
    } else if (argument === "--root" && own[index + 1]) {
      options.root = path.resolve(own[index + 1]);
      index += 1;
    } else if (argument === "--executable" && own[index + 1]) {
      // Test hook: launch this program instead of the built app.
      options.executable = path.resolve(own[index + 1]);
      index += 1;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
  }
  return options;
}

async function main() {
  const options = parseArguments(process.argv.slice(2));
  const { root } = options;
  const executableFor = () => options.executable || resolveAppExecutable(root, resolveConfiguration("debug", { root }).buildDirectory);

  switch (options.command) {
    case "dev": {
      if (!options.skipBuild) {
        const status = build(root);
        if (status !== 0) {
          console.error("Build failed; Archivist was not started.");
          return status;
        }
      }
      await stopOwned(root, { executable: executableFor(), log: () => {} });
      return launch(root, { executable: executableFor(), args: options.appArgs });
    }
    case "run":
      await stopOwned(root, { executable: executableFor(), log: () => {} });
      return launch(root, { executable: executableFor(), args: options.appArgs });
    case "stop":
      await stopOwned(root, { executable: executableFor() });
      return 0;
    case "path": {
      const executable = executableFor();
      if (!executable) {
        console.error("No built Archivist executable found. Run npm run build.");
        return 1;
      }
      console.log(executable);
      return 0;
    }
    default:
      console.error("Usage: node scripts/app-launcher.mjs <dev|run|stop|path> [--skip-build] [-- app args]");
      return 2;
  }
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  main().then(
    (status) => {
      process.exitCode = status;
    },
    (error) => {
      console.error(`app-launcher: ${error.message}`);
      process.exitCode = 1;
    },
  );
}
