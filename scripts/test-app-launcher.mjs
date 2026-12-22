// The foreground launcher (scripts/app-launcher.mjs): launch, Ctrl+C,
// relaunch, failure reporting and owned-only stop, using a stand-in app
// in checkouts whose paths contain spaces.
//
//   node --test scripts/test-app-launcher.mjs
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { appEnvironment, appExecutableCandidates, runStep } from "./app-launcher.mjs";

const launcher = path.join(path.dirname(fileURLToPath(import.meta.url)), "app-launcher.mjs");
const posix = process.platform !== "win32";

const temporaryRoots = [];
const children = [];
after(() => {
  for (const child of children) {
    try {
      process.kill(child, "SIGKILL");
    } catch {
      // Already gone.
    }
  }
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

const alive = (pid) => {
  try {
    process.kill(pid, 0);
    return true;
  } catch {
    return false;
  }
};

async function waitFor(predicate, milliseconds = 5000) {
  const deadline = Date.now() + milliseconds;
  while (Date.now() < deadline) {
    if (predicate()) {
      return true;
    }
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  return predicate();
}

// A stand-in app: records its argv, cwd, PID and a child's PID, prints a
// line, then waits (or exits with FAKE_APP_EXIT).
function makeCheckout(label) {
  const parent = fs.mkdtempSync(path.join(os.tmpdir(), "archivist launcher "));
  temporaryRoots.push(parent);
  const root = path.join(parent, `${label} checkout`);
  const app = path.join(root, "build", "frontend-debug", "archivist-qt");
  fs.mkdirSync(path.dirname(app), { recursive: true });
  fs.writeFileSync(app, `#!${process.execPath}
const fs = require("node:fs");
const { spawn } = require("node:child_process");
const helper = spawn(process.execPath, ["-e", "setInterval(() => {}, 1000)"], { stdio: "ignore" });
fs.writeFileSync(process.env.FAKE_APP_STATE, JSON.stringify({ pid: process.pid, helper: helper.pid, argv: process.argv.slice(2), cwd: process.cwd() }));
console.log("fake app ready");
if (process.env.FAKE_APP_EXIT) { console.error("fake app failing"); process.exit(Number(process.env.FAKE_APP_EXIT)); }
process.on("SIGTERM", () => { helper.kill("SIGTERM"); process.exit(0); });
setInterval(() => {}, 1000);
`);
  fs.chmodSync(app, 0o755);
  return { root, app, state: path.join(parent, `${label}-state.json`) };
}

function startLauncher(checkout, args = [], env = {}) {
  const child = spawn(process.execPath, [launcher, ...args, "--root", checkout.root, "--", "--flag", "value with spaces"], {
    env: { ...process.env, FAKE_APP_STATE: checkout.state, ...env },
    stdio: ["ignore", "pipe", "pipe"],
  });
  children.push(child.pid);
  let output = "";
  child.stdout.on("data", (chunk) => { output += chunk; });
  child.stderr.on("data", (chunk) => { output += chunk; });
  const exited = new Promise((resolve) => child.once("exit", (code) => resolve(code)));
  return { child, exited, output: () => output };
}

const readState = (checkout) => JSON.parse(fs.readFileSync(checkout.state, "utf8"));
const stateReady = (checkout) => fs.existsSync(checkout.state) && fs.statSync(checkout.state).size > 0;

// Runs on every platform: `npm run dev` on Windows once failed here with
// "'C:\Program' is not recognized" because build steps went through a shell.
describe("app launcher build steps", () => {
  test("a Node build step runs from a folder whose path has spaces", () => {
    const parent = fs.mkdtempSync(path.join(os.tmpdir(), "archivist launcher "));
    temporaryRoots.push(parent);
    const root = path.join(parent, "step checkout");
    const script = path.join(root, "scripts", "a step.mjs");
    const marker = path.join(parent, "step ran.txt");
    fs.mkdirSync(path.dirname(script), { recursive: true });
    fs.writeFileSync(script, "import fs from 'node:fs'; fs.writeFileSync(process.argv[2], 'ok'); process.exit(3);\n");
    assert.equal(runStep(process.execPath, [script, marker], root), 3);
    assert.equal(fs.readFileSync(marker, "utf8"), "ok");
  });

  test("on Windows the app logs to stderr, so the terminal and frontend.log get its lines", () => {
    assert.equal(appEnvironment({ PATH: "x" }, "win32").QT_FORCE_STDERR_LOGGING, "1");
    assert.equal(appEnvironment({ QT_FORCE_STDERR_LOGGING: "0" }, "win32").QT_FORCE_STDERR_LOGGING, "0");
    assert.equal(appEnvironment({ PATH: "x" }, "darwin").QT_FORCE_STDERR_LOGGING, undefined);
  });
});

describe("app launcher", { skip: posix ? false : "the stand-in app is a POSIX script" }, () => {
  test("finds the app in each platform's build layout", () => {
    const candidates = appExecutableCandidates("/repo");
    assert.ok(candidates.includes(path.join("/repo/build/frontend-debug/archivist-qt.app/Contents/MacOS/archivist-qt")));
    assert.ok(candidates.includes(path.join("/repo/build/frontend-debug/archivist-qt")));
    assert.ok(candidates.includes(path.join("/repo/build/frontend-debug/archivist-qt.exe")));
    assert.ok(candidates.includes(path.join("/repo/build/frontend-debug/Debug/archivist-qt.exe")));
  });

  test("launches in the foreground with arguments, then Ctrl+C stops the app and its children", async () => {
    const checkout = makeCheckout("first");
    const run = startLauncher(checkout, ["run"]);
    assert.ok(await waitFor(() => stateReady(checkout) && run.output().includes("fake app ready")), run.output());
    const state = readState(checkout);
    assert.deepEqual(state.argv, ["--flag", "value with spaces"]);
    assert.equal(fs.realpathSync(state.cwd), fs.realpathSync(checkout.root));
    assert.ok(fs.readFileSync(path.join(checkout.root, "runtime/logs/frontend.log"), "utf8").includes("fake app ready"));

    run.child.kill("SIGINT");
    assert.equal(await run.exited, 130, run.output());
    assert.ok(await waitFor(() => !alive(state.pid) && !alive(state.helper)), "app and its child stopped");
    assert.equal(fs.existsSync(path.join(checkout.root, "runtime/qt-dev-frontend.pid")), false);
  });

  test("a failing app's exit code and log are reported", async () => {
    const checkout = makeCheckout("failing");
    const run = startLauncher(checkout, ["run"], { FAKE_APP_EXIT: "3" });
    assert.equal(await run.exited, 3, run.output());
    assert.match(run.output(), /Archivist exited with code 3/);
    assert.match(run.output(), /fake app failing/);
    const { helper } = readState(checkout);
    assert.ok(await waitFor(() => !alive(helper)), "the app's leftover child was stopped");
  });

  test("a missing executable fails with the paths it looked for", async () => {
    const checkout = makeCheckout("missing");
    fs.rmSync(checkout.app);
    const run = startLauncher(checkout, ["run"]);
    assert.equal(await run.exited, 1);
    assert.match(run.output(), /executable was not found/);
    assert.match(run.output(), /archivist-qt\.exe/);
  });

  test("relaunch replaces this checkout's instance; stop leaves another checkout alone", async () => {
    const mine = makeCheckout("mine");
    const theirs = makeCheckout("theirs");
    const other = startLauncher(theirs, ["run"]);
    assert.ok(await waitFor(() => stateReady(theirs)));
    const otherApp = readState(theirs).pid;

    const first = startLauncher(mine, ["run"]);
    assert.ok(await waitFor(() => stateReady(mine)));
    const firstApp = readState(mine).pid;
    fs.rmSync(mine.state);

    const second = startLauncher(mine, ["run"]);
    assert.ok(await waitFor(() => stateReady(mine)));
    assert.ok(await waitFor(() => !alive(firstApp)), "relaunch stopped the previous instance");
    await first.exited;
    assert.match(first.output(), /Archivist exited/);

    const stop = spawnSync(process.execPath, [launcher, "stop", "--root", mine.root], { encoding: "utf8" });
    assert.equal(stop.status, 0, stop.stdout + stop.stderr);
    assert.match(stop.stdout, /Archivist stopped/);
    await second.exited;
    assert.ok(alive(otherApp), "the other checkout's app is still running");

    other.child.kill("SIGINT");
    await other.exited;
  });

  for (const [where, folder] of [["runtime folder", "runtime"], ["pre-7e folder", "backend/data/runtime"]]) {
  test(`stop leaves an unrelated process that reused a PID recorded in the ${where} alone`, async () => {
    const checkout = makeCheckout(`stale-${folder.replaceAll("/", "-")}`);
    const unrelated = spawn(process.execPath, ["-e", "setInterval(() => {}, 1000)"], { stdio: "ignore" });
    children.push(unrelated.pid);
    const runtime = path.join(checkout.root, folder);
    fs.mkdirSync(runtime, { recursive: true });
    fs.writeFileSync(path.join(runtime, "qt-dev-frontend.pid"), `${unrelated.pid}\n`);

    const stop = spawnSync(process.execPath, [launcher, "stop", "--root", checkout.root], { encoding: "utf8" });
    assert.equal(stop.status, 0);
    assert.match(stop.stdout, new RegExp(`Leaving process ${unrelated.pid} alone`));
    assert.ok(alive(unrelated.pid));
    assert.equal(fs.existsSync(path.join(runtime, "qt-dev-frontend.pid")), false);
    unrelated.kill("SIGKILL");
  });
  }
});
