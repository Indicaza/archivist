#!/usr/bin/env node
// Desktop smoke check: starts the built app in a disposable profile, lets
// the UI Lab driver wait for a ready window and seed a tiny fixture
// Library, probes the IDE host while the app runs, then checks the
// profile's database and that the developer's own profile was untouched.
// Non-interactive; the hands-on checks live in the manual checklist.
//
//   npm run smoke                     one run
//   npm run smoke -- --repeat 2       two runs, each in its own profile
//   npm run smoke -- --app <path>     a specific build
//   npm run smoke -- --keep           keep the profile for inspection
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { appExecutableCandidates, resolveAppExecutable } from "./app-launcher.mjs";
import { logsDirectory } from "./runtime-paths.mjs";

const scriptPath = fileURLToPath(import.meta.url);
const defaultRoot = path.resolve(path.dirname(scriptPath), "..");
const windows = process.platform === "win32";
export const PROFILE_PREFIX = "archivist-smoke-";
export const PROBES_DONE = "smoke-probes-done";

// What the UI Lab saw running when the window would not go quiet.
export function describeAnimations(animations) {
  if (!Array.isArray(animations) || animations.length === 0) return "something keeps animating";
  const named = animations.map((entry) => `${entry.file || "?"}${entry.property ? ` ${entry.property}` : ""}${entry.itemVisible ? "" : " (hidden)"}`);
  const unique = [...new Set(named)];
  return `running animations: ${unique.slice(0, 6).join(", ")}${unique.length > 6 ? ` (+${unique.length - 6} more)` : ""}`;
}

// The UI Lab scenario: wait for the workspace, seed a tiny Library (three
// notes and one short conversation) into the profile's database, idle.
export function smokeScenario({ readyTimeoutMs = 60000, timeoutMs = 90000 } = {}) {
  return {
    id: "smoke",
    version: 1,
    name: "Desktop smoke",
    description: "Starts in a fresh profile, waits until the workspace is ready, seeds a tiny fixture Library and idles briefly.",
    initialConditions: "Fresh disposable profile created by scripts/smoke.mjs.",
    workload: { profile: "fresh", fixture: "UiLab::seedChats", files: 3, chats: 1 },
    methods: { seedChats: "fixture", refreshChats: "store-call", noop: "none" },
    seed: 1,
    warmupIterations: 0,
    iterations: 1,
    actionTimeoutMs: 45000,
    settleQuietMs: 300,
    settleTimeoutMs: 3000,
    readyTimeoutMs,
    timeoutMs,
    setup: [
      { op: "seedChats", seed: 1, files: 3, chats: [{ key: "smoke", title: "Smoke", messages: 2 }], label: "seed fixture Library", expect: { seeded: true } },
      { op: "refreshChats", label: "list conversations", expect: {} },
    ],
    steps: [
      { op: "noop", label: "idle after ready", expect: {} },
      // The app stays up until the harness has checked the IDE host and a
      // terminal from outside (it then creates this file in the profile).
      { op: "noop", label: "hold for the harness's checks", expect: { profileFile: PROBES_DONE } },
    ],
    teardown: [],
  };
}

// Environment variables that point the app somewhere else or hand it
// credentials. Names only are ever reported.
const PROVIDER_PREFIXES = ["OPENAI_", "ANTHROPIC_", "AZURE_OPENAI_", "GEMINI_", "GOOGLE_API_", "MISTRAL_", "GROQ_", "OPENROUTER_", "OLLAMA_", "HF_"];
const CREDENTIAL_SUFFIXES = ["_API_KEY", "_ACCESS_TOKEN", "_AUTH_TOKEN", "_SECRET_KEY"];

export function scrubEnvironment(base) {
  const env = {};
  const removed = [];
  for (const [name, value] of Object.entries(base)) {
    const upper = name.toUpperCase();
    const drop = upper.startsWith("ARCHIVIST_")
      || upper === "QT_LOGGING_RULES"
      || PROVIDER_PREFIXES.some((prefix) => upper.startsWith(prefix))
      || CREDENTIAL_SUFFIXES.some((suffix) => upper.endsWith(suffix));
    if (drop) {
      removed.push(name);
    } else {
      env[name] = value;
    }
  }
  return { env, removed: removed.sort() };
}

// How the app is started. windowsHide must stay false: on Windows it puts
// SW_HIDE in the app's startup info, the first window Qt shows stays hidden,
// and the smoke waits for a frame that is never drawn.
export function appSpawnOptions(profileDir, env) {
  return { cwd: profileDir, env, stdio: ["ignore", "pipe", "pipe"], detached: !windows, windowsHide: false };
}

export function databasePath(profileDir) {
  return path.join(profileDir, "data", "archivist.db");
}

export function smokeEnvironment(base, { profileDir, port, scenarioFile, eventsFile }) {
  const { env, removed } = scrubEnvironment(base);
  return {
    removed,
    env: {
      ...env,
      ARCHIVIST_PROFILE_DIR: profileDir,
      // One level down, so the app's backend/.env lookup (the database's
      // parent's parent) lands inside the profile, where there is none.
      ARCHIVIST_DB_PATH: databasePath(profileDir),
      ARCHIVIST_OBSERVATORY_DIR: path.join(profileDir, "observatory"),
      ARCHIVIST_IDE_PORT: String(port),
      ARCHIVIST_SKIP_LOGIN_PATH: "1",
      ARCHIVIST_UI_LAB_SCENARIO: scenarioFile,
      ARCHIVIST_UI_LAB_OUTPUT: eventsFile,
      // A Windows GUI app with no console sends Qt's log to the debugger,
      // not stderr, and the smoke reads "[IDE] Host listening" from it.
      QT_FORCE_STDERR_LOGGING: "1",
    },
  };
}

// Where a developer's own Archivist keeps things. A smoke run must leave
// every one of them as it was.
export function developerProfilePaths({ root = defaultRoot, platform = process.platform, home = os.homedir(), env = process.env } = {}) {
  const paths = [{ path: path.join(root, "backend", "data"), exclude: ["runtime"] }];
  // The named platform's path rules, not the host's: tests ask for every
  // platform's locations from any machine.
  const join = (platform === "win32" ? path.win32 : path.posix).join;
  if (platform === "darwin") {
    const library = join(home, "Library");
    paths.push(
      { path: join(library, "Application Support", "Archivist") },
      { path: join(library, "Preferences", "local.archivist.Archivist.plist") },
      { path: join(library, "Caches", "Archivist") },
    );
  } else if (platform === "win32") {
    const roaming = env.APPDATA || join(home, "AppData", "Roaming");
    const local = env.LOCALAPPDATA || join(home, "AppData", "Local");
    paths.push({ path: join(roaming, "Archivist") }, { path: join(local, "Archivist") });
  } else {
    const data = env.XDG_DATA_HOME || join(home, ".local", "share");
    const config = env.XDG_CONFIG_HOME || join(home, ".config");
    const cache = env.XDG_CACHE_HOME || join(home, ".cache");
    paths.push(
      { path: join(data, "Archivist") },
      { path: join(data, "archivist", "observatory") },
      { path: join(config, "Archivist") },
      { path: join(cache, "Archivist") },
    );
  }
  return paths;
}

const FINGERPRINT_LIMIT = 20000;

// Entries, sizes and modification times under each path; symlinks are
// not followed.
export function fingerprint(entries) {
  const result = {};
  for (const { path: target, exclude = [] } of entries) {
    const files = {};
    let truncated = false;
    const walk = (dir, relative) => {
      let stat;
      try {
        stat = fs.lstatSync(dir);
      } catch {
        return;
      }
      if (Object.keys(files).length >= FINGERPRINT_LIMIT) {
        truncated = true;
        return;
      }
      files[relative || "."] = stat.isDirectory() ? "dir" : `${stat.size}:${stat.mtimeMs}`;
      if (!stat.isDirectory()) {
        return;
      }
      for (const name of fs.readdirSync(dir).sort()) {
        if (!relative && exclude.includes(name)) {
          continue;
        }
        walk(path.join(dir, name), relative ? `${relative}/${name}` : name);
      }
    };
    walk(target, "");
    result[target] = { exists: Object.keys(files).length > 0, files, truncated };
  }
  return result;
}

export function compareFingerprints(before, after) {
  const changes = [];
  for (const target of Object.keys(before)) {
    const a = before[target].files;
    const b = after[target]?.files ?? {};
    for (const name of new Set([...Object.keys(a), ...Object.keys(b)])) {
      if (a[name] !== b[name]) {
        const kind = !(name in a) ? "added" : !(name in b) ? "removed" : "changed";
        changes.push(`${kind}: ${name === "." ? target : path.join(target, name)}`);
      }
    }
  }
  return changes;
}

export function freePort() {
  return new Promise((resolve, reject) => {
    const server = net.createServer();
    server.once("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const { port } = server.address();
      server.close(() => resolve(port));
    });
  });
}

function httpGet(url, timeoutMs, maxChars = 65536) {
  return new Promise((resolve) => {
    const request = http.get(url, { timeout: timeoutMs }, (response) => {
      let body = "";
      response.setEncoding("utf8");
      response.on("data", (chunk) => {
        if (body.length < maxChars) body += chunk;
      });
      response.on("end", () => resolve({ status: response.statusCode, type: String(response.headers["content-type"] || ""), body }));
    });
    request.on("timeout", () => request.destroy(new Error(`no answer within ${timeoutMs} ms`)));
    request.on("error", (error) => resolve({ status: 0, error: error.message, body: "" }));
  });
}

// The IDE host: its health endpoint and the web bundle's entry page.
// The host answers on the GUI thread, and its address is logged before the
// window has loaded, so the first request may wait for startup to finish:
// it gets the whole ready timeout (startupTimeoutMs), the rest timeoutMs.
export async function probeIde(baseUrl, { timeoutMs = 5000, startupTimeoutMs = timeoutMs } = {}) {
  const health = await httpGet(new URL("/api/health", baseUrl), startupTimeoutMs);
  let healthOk = false;
  try {
    healthOk = health.status === 200 && JSON.parse(health.body).ok === true;
  } catch {
    healthOk = false;
  }
  const page = await httpGet(new URL("/ide/", baseUrl), timeoutMs);
  const bundleOk = page.status === 200 && /html/i.test(page.type) && /<html/i.test(page.body);
  const assets = bundleOk ? await crawlIdeAssets(baseUrl, page.body, { timeoutMs }) : null;
  return {
    ok: healthOk && bundleOk && assets?.ok === true,
    health: health.error ? `no answer (${health.error})` : `HTTP ${health.status}`,
    bundle: page.error ? `no answer (${page.error})` : `HTTP ${page.status} ${page.type}`.trim(),
    assets: assets?.detail ?? "not checked",
    healthOk,
    bundleOk,
    assetsOk: assets?.ok === true,
  };
}

// The chunks the editor and terminal panels need, by the name Vite gives
// them: Monaco, its editor worker and xterm.
export const REQUIRED_IDE_CHUNKS = [
  ["Monaco", /^monaco-/],
  ["editor worker", /^editor\.worker-/],
  ["xterm", /^terminal-/],
];

// Follows the bundle's script references from index.html, fetching each
// chunk once, until the required ones are found or nothing is left.
export async function crawlIdeAssets(baseUrl, html, { timeoutMs = 5000, limit = 40 } = {}) {
  const chunkPattern = /([A-Za-z0-9_.-]+-[A-Za-z0-9_-]{6,}\.js)\b/g;
  const queue = [...new Set([...html.matchAll(chunkPattern)].map((match) => match[1]))];
  const fetched = new Map();
  const failures = [];
  const allFound = () => REQUIRED_IDE_CHUNKS.every(([, pattern]) => [...fetched].some(([entry, ok]) => ok && pattern.test(entry)));
  while (queue.length > 0 && fetched.size < limit && !allFound()) {
    const name = queue.shift();
    if (fetched.has(name)) continue;
    // Whole chunks: Monaco names its workers several megabytes in.
    const response = await httpGet(new URL(`/ide/assets/${name}`, baseUrl), timeoutMs, 64 * 1024 * 1024);
    const ok = response.status === 200 && /javascript/i.test(response.type);
    fetched.set(name, ok);
    if (!ok) {
      failures.push(`${name} (${response.error ?? `HTTP ${response.status}`})`);
      continue;
    }
    for (const match of response.body.matchAll(chunkPattern)) {
      if (!fetched.has(match[1]) && !queue.includes(match[1])) queue.push(match[1]);
    }
  }
  const found = REQUIRED_IDE_CHUNKS.map(([label, pattern]) => {
    const name = [...fetched.keys()].find((entry) => pattern.test(entry) && fetched.get(entry));
    return { label, name };
  });
  const missing = found.filter((entry) => !entry.name).map((entry) => entry.label);
  const ok = missing.length === 0 && failures.length === 0;
  return {
    ok,
    detail: ok
      ? `${found.map((entry) => entry.label).join(", ")} served (${fetched.size} chunks)`
      : [missing.length ? `missing ${missing.join(", ")}` : "", failures.length ? `failed ${failures.join(", ")}` : ""].filter(Boolean).join("; "),
  };
}

// The seeded Library's id, once the app has written it. Read-only.
export async function waitForLibrary(file, { timeoutMs = 20000 } = {}) {
  const { DatabaseSync } = await import("node:sqlite");
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (fs.existsSync(file)) {
      try {
        const database = new DatabaseSync(file, { readOnly: true });
        try {
          const row = database.prepare("SELECT id FROM libraries LIMIT 1").get();
          if (row?.id) return row.id;
        } finally {
          database.close();
        }
      } catch {
        // not migrated yet, or busy: try again
      }
    }
    await new Promise((resolve) => setTimeout(resolve, 200));
  }
  return null;
}

// A real shell through the IDE host's terminal socket, the way the
// terminal panel opens one: it must echo a computed value, resize and exit.
export function probeTerminal(baseUrl, libraryId, { timeoutMs = 20000 } = {}) {
  return new Promise((resolve) => {
    const origin = new URL(baseUrl).origin;
    const url = new URL("/api/terminals/socket", baseUrl);
    url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
    url.search = new URLSearchParams({
      sessionId: "smoke",
      libraryId,
      collectionId: crypto.randomUUID(),
      cols: "100",
      rows: "30",
    }).toString();
    const steps = [];
    let output = "";
    let settled = false;
    let socket;
    const done = (ok, detail) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try {
        socket?.close();
      } catch {
        // already closed
      }
      resolve({ ok, detail: `${detail}${steps.length ? ` (${steps.join(", ")})` : ""}` });
    };
    const timer = setTimeout(() => done(false, `no answer within ${timeoutMs} ms; last output: ${JSON.stringify(output.slice(-160))}`), timeoutMs);
    try {
      socket = new WebSocket(url, { headers: { Origin: origin } });
    } catch (error) {
      done(false, `could not connect: ${error.message}`);
      return;
    }
    const send = (message) => socket.send(JSON.stringify(message));
    let echoed = false;
    let shell = "a shell";
    socket.addEventListener("error", () => done(false, "the terminal socket failed"));
    socket.addEventListener("close", (event) => {
      if (!echoed) done(false, `the terminal socket closed (${event.code}${event.reason ? ` ${event.reason}` : ""})`);
    });
    socket.addEventListener("message", (event) => {
      let message;
      try {
        message = JSON.parse(String(event.data));
      } catch {
        return;
      }
      if (message.type === "ready" && !steps.includes("ready")) {
        steps.push("ready");
        shell = `${path.basename(String(message.shell ?? "shell"))} in ${message.cwd ?? "?"}`;
        send({ type: "input", data: "echo archivist-smoke-$((6*7))\r" });
      } else if (message.type === "output") {
        output += String(message.data ?? "");
        if (!echoed && output.includes("archivist-smoke-42")) {
          echoed = true;
          steps.push("echo");
          send({ type: "resize", cols: 120, rows: 40 });
          steps.push("resize");
          send({ type: "input", data: "exit\r" });
        }
      } else if (message.type === "exit") {
        steps.push("exit");
        done(echoed, echoed ? `${shell} ran a command` : `the shell exited early; output: ${JSON.stringify(output.slice(-160))}`);
      } else if (message.type === "error") {
        done(false, `the IDE host refused: ${message.message ?? JSON.stringify(message)}`);
      }
    });
  });
}

// What the profile's database holds after the run. Read-only.
export async function inspectDatabase(file, profileDir) {
  if (!fs.existsSync(file)) {
    return { ok: false, detail: `no database at ${file}` };
  }
  const { DatabaseSync } = await import("node:sqlite");
  const database = new DatabaseSync(file, { readOnly: true });
  try {
    const schema = database.prepare("PRAGMA user_version").get().user_version;
    const libraries = database.prepare("SELECT root_path FROM libraries").all().map((row) => row.root_path);
    const chats = database.prepare("SELECT count(*) AS n FROM chats").get().n;
    const outside = libraries.filter((root) => !isInside(root, profileDir));
    const ok = schema > 0 && libraries.length === 1 && outside.length === 0 && chats === 1;
    return {
      ok,
      schema,
      libraries: libraries.length,
      chats,
      detail: `schema v${schema}, ${libraries.length} Library, ${chats} conversation${outside.length ? `, Library outside the profile: ${outside.join(", ")}` : ""}`,
    };
  } finally {
    database.close();
  }
}

function realish(target) {
  // Resolve the nearest existing ancestor (macOS /var is /private/var).
  let existing = path.resolve(target);
  let rest = "";
  while (!fs.existsSync(existing) && path.dirname(existing) !== existing) {
    rest = path.join(path.basename(existing), rest);
    existing = path.dirname(existing);
  }
  return path.join(fs.realpathSync.native(existing), rest);
}

export function isInside(target, dir) {
  const relative = path.relative(realish(dir), realish(target));
  return relative === "" || (!relative.startsWith("..") && !path.isAbsolute(relative));
}

function processGroupAlive(pid) {
  if (windows || !pid) return false;
  try {
    process.kill(-pid, 0);
    return true;
  } catch (error) {
    return error.code === "EPERM";
  }
}

// "name (pid)" for each process still in the group, for the report.
export function groupMembers(pgid) {
  if (windows || !pgid) return [];
  const listing = spawnSync("ps", ["-A", "-o", "pid=,pgid=,comm="], { encoding: "utf8" });
  if (listing.status !== 0) return [];
  return listing.stdout.split("\n").map((line) => line.trim().split(/\s+/)).filter(([, group]) => Number(group) === pgid)
    .map(([pid, , ...command]) => `${path.basename(command.join(" "))} (${pid})`);
}

function killTree(pid, signal = "SIGTERM") {
  if (!pid) return;
  if (windows) {
    spawnSync("taskkill", ["/PID", String(pid), "/T", "/F"], { stdio: "ignore" });
    return;
  }
  try {
    process.kill(-pid, signal);
  } catch {
    // already gone
  }
}

// Known startup failures and what to do about them.
const HINTS = [
  [/could not (load|find) the Qt platform plugin|no Qt platform plugin could be initialized/i, "Qt cannot open a display. On Linux without one, set QT_QPA_PLATFORM=offscreen or run under xvfb-run; check the xcb libraries."],
  [/\[UiLab\] Refusing to run/i, "The app refused the test profile. The log line above says which path was outside it."],
  [/\[Core\] Native data layer unavailable/i, "The database did not open. Check SQLite (with FTS5) and the migration error above."],
  [/\[IDE\] (Native IDE host unavailable|Could not listen)/i, "The IDE host did not start. Look at the [IDE] lines above."],
  [/QtWebEngineProcess|WebEngine.*(not found|missing)|Could not find QtWebEngineProcess/i, "Qt WebEngine's helper or resources were not found next to the app."],
  [/Running as root without --no-sandbox/i, "WebEngine refuses to run as root with its sandbox on (containers). In a throwaway container, set QTWEBENGINE_DISABLE_SANDBOX=1."],
  [/error while loading shared libraries|Library not loaded|was not found\. Reinstalling the program/i, "A shared library the app needs was not found. A build installed with cmake --install does not include Qt: put Qt's lib folder on the loader path (LD_LIBRARY_PATH, DYLD_FRAMEWORK_PATH or PATH) or deploy Qt next to the app."],
  [/QQmlApplicationEngine failed to load|module ".*" is not installed/i, "QML failed to load. A Qt module is missing or the QML import path is wrong."],
  [/Unsupported image format/, "Qt's image plugins are missing (SVG icons need the qsvg plugin, which deployment adds when the app links Qt Svg)."],
];

export function diagnose(logText, result) {
  const hints = [];
  for (const [pattern, hint] of HINTS) {
    if (pattern.test(logText)) hints.push(hint);
  }
  if (result.spawnError) hints.push(`The app did not start: ${result.spawnError}`);
  if (!result.ideUrl && !result.spawnError) hints.push("The IDE host never logged its address ([IDE] Host listening at …).");
  if (result.ide && !result.ide.bundleOk && result.ide.healthOk) hints.push("The IDE host answered but has no web bundle. Run npm run build:ide (or npm run build).");
  if (result.ide?.bundleOk && !result.ide.assetsOk) hints.push("The IDE page loads but some of its chunks do not. Rebuild the bundle with npm run build:ide; in a staged build, rebuild the app so it copies the new bundle.");
  const bundleLine = /\[IDE\] Web bundle not found[^\n]*/.exec(logText);
  if (bundleLine) hints.push(bundleLine[0]);
  return hints;
}

function tail(text, lines = 40) {
  return text.split(/\r?\n/).filter(Boolean).slice(-lines).join("\n");
}

function appCommand(app) {
  // Test hook: a Node script stands in for the app.
  return /\.(mjs|cjs|js)$/.test(app) ? { command: process.execPath, args: [app] } : { command: app, args: [] };
}

// One isolated run. Never touches anything outside its own profile except
// to read the developer-profile fingerprint.
export async function runSmoke({
  root = defaultRoot,
  app,
  env = process.env,
  keep = false,
  readyTimeoutMs = 60000,
  timeoutMs = 120000,
  killGraceMs = 5000,
  leftoverGraceMs = 5000,
  profileBase = os.tmpdir(),
  watched = developerProfilePaths({ root }),
  logDir = logsDirectory(root),
  label = "smoke",
  terminal = true,
  // The IDE port to hand the app; by default one that is free right now.
  port: requestedPort,
} = {}) {
  const checks = [];
  const check = (name, ok, detail = "") => checks.push({ name, ok: Boolean(ok), detail });
  const started = Date.now();

  const before = fingerprint(watched);
  const profileDir = fs.mkdtempSync(path.join(profileBase, PROFILE_PREFIX));
  const scenarioFile = path.join(profileDir, "smoke-scenario.json");
  const eventsFile = path.join(profileDir, "ui-events.json");
  const logFile = path.join(profileDir, "app.log");
  const scenario = smokeScenario({ readyTimeoutMs, timeoutMs: Math.max(1000, timeoutMs - 15000) });
  fs.writeFileSync(scenarioFile, JSON.stringify(scenario, null, 2));
  fs.mkdirSync(path.dirname(databasePath(profileDir)), { recursive: true });
  const port = requestedPort ?? (await freePort());
  const { env: appEnv, removed } = smokeEnvironment(env, { profileDir, port, scenarioFile, eventsFile });

  const result = { label, profileDir, port, removedVariables: removed, checks, ideUrl: null, ide: null, spawnError: null };
  const log = fs.createWriteStream(logFile);
  let logText = "";
  const { command, args } = appCommand(app);
  const child = spawn(command, args, appSpawnOptions(profileDir, appEnv));

  let probe = null;
  let pending = "";
  const onOutput = (chunk) => {
    const text = chunk.toString();
    log.write(chunk);
    if (logText.length < 4 * 1024 * 1024) logText += text;
    pending += text;
    const lines = pending.split(/\r?\n/);
    pending = lines.pop();
    for (const line of lines) {
      const match = /\[IDE\] Host listening at (\S+)/.exec(line);
      if (match && !probe) {
        result.ideUrl = match[1];
        probe = (async () => {
          try {
            result.ide = await probeIde(match[1], { startupTimeoutMs: readyTimeoutMs });
            if (terminal) {
              const libraryId = await waitForLibrary(databasePath(profileDir));
              result.terminal = libraryId
                ? await probeTerminal(match[1], libraryId)
                : { ok: false, detail: "the fixture Library never appeared in the database" };
            }
          } finally {
            // Lets the app's scenario finish.
            fs.writeFileSync(path.join(profileDir, PROBES_DONE), "done\n");
          }
        })();
      }
    }
  };
  child.stdout.on("data", onOutput);
  child.stderr.on("data", onOutput);

  let timedOut = false;
  let ideTimedOut = false;
  let killTimer = null;
  const stop = () => {
    killTree(child.pid, "SIGTERM");
    killTimer = setTimeout(() => killTree(child.pid, "SIGKILL"), killGraceMs);
  };
  const overall = setTimeout(() => {
    timedOut = true;
    stop();
  }, timeoutMs);
  const ideDeadline = setTimeout(() => {
    if (!result.ideUrl) {
      ideTimedOut = true;
      stop();
    }
  }, readyTimeoutMs);
  const interrupt = () => stop();
  const signals = windows ? ["SIGINT", "SIGBREAK"] : ["SIGINT", "SIGTERM", "SIGHUP"];
  signals.forEach((name) => process.on(name, interrupt));

  const exit = await new Promise((resolve) => {
    child.once("error", (error) => {
      result.spawnError = error.message;
    });
    child.once("close", (code, signal) => resolve({ code, signal }));
  });
  clearTimeout(overall);
  clearTimeout(ideDeadline);
  clearTimeout(killTimer);
  signals.forEach((name) => process.off(name, interrupt));
  await new Promise((resolve) => log.end(resolve));
  if (probe) await probe;

  // Helpers (WebEngine, language servers, terminals) must not outlive it.
  let leftovers = processGroupAlive(child.pid);
  let leftoverNames = [];
  if (leftovers) {
    // WebEngine's helpers take a second or so to notice the app is gone.
    const deadline = Date.now() + leftoverGraceMs;
    while (processGroupAlive(child.pid) && Date.now() < deadline) await new Promise((resolve) => setTimeout(resolve, 100));
    leftovers = processGroupAlive(child.pid);
    if (leftovers) {
      leftoverNames = groupMembers(child.pid);
      killTree(child.pid, "SIGKILL");
    }
  }

  let events = null;
  try {
    events = JSON.parse(fs.readFileSync(eventsFile, "utf8"));
  } catch {
    events = null;
  }
  const exitText = exit.signal ? `killed by ${exit.signal}` : `exit code ${exit.code}`;
  const seed = events?.actions?.find((action) => action.op === "seedChats");
  const idle = events?.actions?.find((action) => action.label === "idle after ready");

  check("App started", !result.spawnError, result.spawnError ?? `${path.basename(command)} (${exitText})`);
  check("Finished in time", !timedOut && !ideTimedOut, timedOut ? `stopped after ${timeoutMs} ms` : ideTimedOut ? `no IDE host after ${readyTimeoutMs} ms` : `${Math.round((Date.now() - started) / 100) / 10} s`);
  check("Window ready", events?.readyMs != null, events?.readyMs != null ? `after ${Math.round(events.readyMs)} ms` : events ? `driver status ${events.status}: ${events.error ?? "never ready"}` : "no UI Lab report (ui-events.json)");
  check("Storage isolated", events?.isolation?.ok === true, events?.isolation ? (events.isolation.checks ?? []).map((entry) => `${entry.name ?? entry.label ?? "path"}: ${entry.insideProfile ? "inside" : "OUTSIDE"}`).join(", ") || "ok" : "no isolation report");
  check("Fixture Library seeded", seed?.ok === true, seed ? (seed.ok ? "3 notes, 1 conversation" : seed.error ?? "seeding failed") : "the seed step did not run");
  check("IDE host answered", result.ide?.ok === true, result.ide ? `${result.ideUrl}: health ${result.ide.health}, bundle ${result.ide.bundle}, assets ${result.ide.assets}` : result.ideUrl ? "the app quit before the probe finished" : "no [IDE] Host listening line");
  if (terminal) {
    check("Terminal ran a shell", result.terminal?.ok === true, result.terminal?.detail ?? (result.ideUrl ? "the app quit before the terminal check" : "no IDE host"));
  }
  const database = await inspectDatabase(databasePath(profileDir), profileDir).catch((error) => ({ ok: false, detail: error.message }));
  result.database = database;
  check("Profile database", database.ok, database.detail);
  // An idle window draws nothing. A window that keeps drawing (an animation
  // running somewhere, even out of sight) costs CPU and battery and stops
  // every UI Lab action from settling.
  check(
    "Window goes idle",
    idle?.settleTimedOut === false,
    !idle
      ? "the idle step did not run"
      : idle.settleTimedOut
        ? `still drawing ${scenario.settleTimeoutMs} ms after ready (${idle.frames?.count ?? "?"} frames): ${describeAnimations(idle.runningAnimations)}`
        : idle.settledMs == null
          ? "nothing drawn after ready"
          : `quiet ${Math.round(idle.settledMs)} ms after ready`,
  );
  check("Scenario passed", events?.status === "passed" && exit.code === 0, events ? `driver ${events.status}${events.error ? `: ${events.error}` : ""}, ${exitText}` : exitText);
  check("No leftover processes", !leftovers, leftovers ? `still running ${leftoverGraceMs / 1000} s after the app quit, now killed: ${leftoverNames.join(", ") || "unknown"}` : "none");
  const changes = compareFingerprints(before, fingerprint(watched));
  check(
    "Developer profile untouched",
    changes.length === 0,
    changes.length ? `${changes.slice(0, 5).join("; ")}${changes.length > 5 ? ` (+${changes.length - 5} more)` : ""}. If another Archivist was open, close it and run again.` : `${watched.length} locations unchanged`,
  );

  // A package without Qt's image plugins starts fine but draws no icons.
  const undecoded = [...new Set([...logText.matchAll(/Error decoding: (\S+): Unsupported image format/g)].map((match) => match[1]))];
  check("Images decode", undecoded.length === 0, undecoded.length ? `${undecoded.length} images failed, e.g. ${undecoded.slice(0, 2).join(", ")}` : "no decoding errors");

  // GuardedApplication keeps the app up when an exception escapes an event
  // handler, but whatever that handler was doing never finished.
  const escaped = [...logText.matchAll(/\[Crash guard\][^\n]*/g)].map((match) => match[0]);
  check("No escaped exceptions", escaped.length === 0, escaped.length ? `${escaped.length}: ${escaped[0]}` : "none");

  result.ok = checks.every((entry) => entry.ok);
  result.hints = result.ok ? [] : diagnose(logText, result);
  result.logTail = result.ok ? "" : tail(logText);

  // Keep the evidence, then remove the profile.
  try {
    fs.mkdirSync(logDir, { recursive: true });
    result.logFile = path.join(logDir, `${label}.log`);
    fs.copyFileSync(logFile, result.logFile);
    if (events) {
      result.eventsFile = path.join(logDir, `${label}-ui-events.json`);
      fs.copyFileSync(eventsFile, result.eventsFile);
    }
  } catch {
    result.logFile = logFile;
  }
  if (!keep) removeProfile(profileDir, profileBase);
  return result;
}

// Removes only a directory this harness made.
export function removeProfile(dir, base = os.tmpdir()) {
  if (!path.basename(dir).startsWith(PROFILE_PREFIX) || path.resolve(path.dirname(dir)) !== path.resolve(base)) {
    throw new Error(`Refusing to remove ${dir}: not a smoke profile.`);
  }
  fs.rmSync(dir, { recursive: true, force: true });
}

// Runs one after another must not share anything.
export function isolationAcrossRuns(results) {
  const problems = [];
  const profiles = new Set(results.map((entry) => entry.profileDir));
  if (profiles.size !== results.length) problems.push("two runs used the same profile");
  for (const entry of results) {
    if (entry.database?.libraries !== undefined && entry.database.libraries !== 1) {
      problems.push(`${entry.label} saw ${entry.database.libraries} Libraries (expected only its own)`);
    }
    if (entry.database?.chats !== undefined && entry.database.chats !== 1) {
      problems.push(`${entry.label} saw ${entry.database.chats} conversations (expected only its own)`);
    }
  }
  return problems;
}

export function formatResult(result) {
  const lines = [`Smoke ${result.label}: ${result.ok ? "passed" : "FAILED"} (profile ${result.profileDir})`];
  for (const entry of result.checks) {
    lines.push(`  ${entry.ok ? "ok  " : "FAIL"} ${entry.name}${entry.detail ? ` · ${entry.detail}` : ""}`);
  }
  if (result.removedVariables.length) {
    lines.push(`  Cleared for the app: ${result.removedVariables.join(", ")}`);
  }
  if (!result.ok) {
    for (const hint of result.hints) lines.push(`  Hint: ${hint}`);
    if (result.logTail) lines.push("  Last lines of the app log:", ...result.logTail.split("\n").map((line) => `    ${line}`));
  }
  if (result.logFile) lines.push(`  Log: ${result.logFile}`);
  return lines.join("\n");
}

function parseArguments(argv) {
  const options = { repeat: 1, keep: false, json: false };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    const value = () => {
      const next = argv[++index];
      if (next === undefined) throw new Error(`${argument} needs a value.`);
      return next;
    };
    if (argument === "--app") options.app = path.resolve(value());
    else if (argument === "--build-dir") options.buildDirectory = path.resolve(value());
    else if (argument === "--repeat") options.repeat = Math.max(1, Number.parseInt(value(), 10) || 1);
    else if (argument === "--timeout") options.timeoutMs = Number.parseInt(value(), 10);
    else if (argument === "--ready-timeout") options.readyTimeoutMs = Number.parseInt(value(), 10);
    else if (argument === "--root") options.root = path.resolve(value());
    else if (argument === "--keep") options.keep = true;
    else if (argument === "--json") options.json = true;
    else throw new Error(`Unknown option ${argument}.`);
  }
  return options;
}

async function main() {
  let options;
  try {
    options = parseArguments(process.argv.slice(2));
  } catch (error) {
    console.error(error.message);
    process.exit(2);
  }
  const root = options.root ?? defaultRoot;
  const app = options.app ?? process.env.ARCHIVIST_SMOKE_APP ?? resolveAppExecutable(root, options.buildDirectory);
  if (!app || !fs.existsSync(app)) {
    console.error(`No Archivist build to test. Looked for:\n  ${(app ? [app] : appExecutableCandidates(root, options.buildDirectory)).join("\n  ")}\nRun npm run build first, or pass --app <path> or --build-dir <dir>.`);
    process.exit(1);
  }

  const results = [];
  for (let run = 1; run <= options.repeat; run += 1) {
    const result = await runSmoke({
      root,
      app,
      keep: options.keep,
      ...(options.timeoutMs ? { timeoutMs: options.timeoutMs } : {}),
      ...(options.readyTimeoutMs ? { readyTimeoutMs: options.readyTimeoutMs } : {}),
      label: options.repeat > 1 ? `smoke-${run}` : "smoke",
    });
    results.push(result);
    if (!options.json) console.log(formatResult(result));
    if (!result.ok) break;
  }
  const problems = results.length > 1 ? isolationAcrossRuns(results) : [];
  const ok = results.every((entry) => entry.ok) && problems.length === 0;
  if (options.json) {
    console.log(JSON.stringify({ ok, app, problems, results }, null, 2));
  } else {
    for (const problem of problems) console.log(`Isolation across runs: ${problem}`);
    console.log(ok ? `Smoke passed (${results.length} run${results.length > 1 ? "s" : ""}).` : "Smoke failed.");
  }
  process.exit(ok ? 0 : 1);
}

// Real paths, so a symlinked checkout path still runs (see check.mjs).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  main();
}
