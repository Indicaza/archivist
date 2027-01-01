// Tests for the desktop smoke harness, with a stand-in app.
import assert from "node:assert/strict";
import fs from "node:fs";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import {
  PROFILE_PREFIX,
  appSpawnOptions,
  compareFingerprints,
  developerProfilePaths,
  fingerprint,
  formatResult,
  isolationAcrossRuns,
  removeProfile,
  runSmoke,
  scrubEnvironment,
  smokeEnvironment,
} from "./smoke.mjs";

const here = path.dirname(fileURLToPath(import.meta.url));
const fakeApp = path.join(here, "test-fixtures", "smoke", "fake-app.mjs");

// A sandbox: a profile base, a log dir and a "developer profile" holding
// a settings file and a database that must survive every run.
function sandbox(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-smoke-test-"));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const developer = path.join(dir, "developer", "Archivist");
  fs.mkdirSync(developer, { recursive: true });
  fs.writeFileSync(path.join(developer, "Archivist.ini"), "[ai]\nmodel=real\n");
  fs.writeFileSync(path.join(developer, "archivist.db"), "real data");
  const profiles = path.join(dir, "profiles");
  fs.mkdirSync(profiles);
  return {
    dir,
    developer,
    options: {
      app: fakeApp,
      profileBase: profiles,
      logDir: path.join(dir, "logs"),
      watched: [{ path: path.join(dir, "developer") }],
      readyTimeoutMs: 10000,
      timeoutMs: 20000,
      killGraceMs: 1000,
      leftoverGraceMs: 1000,
    },
  };
}

const environment = (extra = {}) => ({
  ...process.env,
  ARCHIVIST_DB_PATH: "/developer/archivist.db",
  ARCHIVIST_LEGACY_WORKSPACE: "1",
  OPENAI_API_KEY: "sk-not-for-tests",
  ANTHROPIC_API_KEY: "not-for-tests",
  ...extra,
});

const byName = (result) => Object.fromEntries(result.checks.map((entry) => [entry.name, entry]));

test("the app's window is not hidden at startup", () => {
  // windowsHide: true kept the first window hidden on Windows, so no frame
  // was ever drawn and the smoke timed out.
  const options = appSpawnOptions("/profile", { A: "1" });
  assert.equal(options.windowsHide, false);
  assert.equal(options.cwd, "/profile");
  assert.deepEqual(options.env, { A: "1" });
});

test("credentials and Archivist overrides never reach the app", () => {
  const { env, removed } = scrubEnvironment({
    PATH: "/bin",
    QT_QPA_PLATFORM: "offscreen",
    ARCHIVIST_DB_PATH: "/x.db",
    OPENAI_BASE_URL: "http://example.invalid",
    OPENAI_API_KEY: "k",
    MY_SERVICE_API_KEY: "k",
    QT_LOGGING_RULES: "*=true",
  });
  assert.deepEqual(Object.keys(env).sort(), ["PATH", "QT_QPA_PLATFORM"]);
  assert.deepEqual(removed, ["ARCHIVIST_DB_PATH", "MY_SERVICE_API_KEY", "OPENAI_API_KEY", "OPENAI_BASE_URL", "QT_LOGGING_RULES"]);

  // The app looks for backend/.env two levels above the database: that
  // must still be inside the profile.
  const profileDir = path.join(os.tmpdir(), "archivist-smoke-x");
  const { env: appEnv } = smokeEnvironment({}, { profileDir, port: 1, scenarioFile: "s", eventsFile: "e" });
  assert.equal(path.resolve(path.dirname(appEnv.ARCHIVIST_DB_PATH), ".."), profileDir);
  // Without it a Windows build logs to the debugger and the smoke sees nothing.
  assert.equal(appEnv.QT_FORCE_STDERR_LOGGING, "1");
});

test("a healthy start passes every check and cleans up", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment() });
  assert.equal(result.ok, true, formatResult(result));
  for (const entry of result.checks) assert.equal(entry.ok, true, `${entry.name}: ${entry.detail}`);
  assert.match(byName(result)["IDE host answered"].detail, /Monaco, editor worker, xterm served/);
  assert.match(byName(result)["Terminal ran a shell"].detail, /fake-sh in .*ui-lab-library ran a command \(ready, echo, resize, exit\)/);
  assert.equal(fs.existsSync(result.profileDir), false, "the profile is removed");
  const log = fs.readFileSync(result.logFile, "utf8");
  assert.match(log, /credentials=none/);
  // The app reports its real working directory (on macOS the temp folder is
  // a symlink, /var -> /private/var); the profile itself is gone by now.
  const realProfile = path.join(fs.realpathSync(path.dirname(result.profileDir)), path.basename(result.profileDir));
  assert.match(log, new RegExp(`cwd=${realProfile.replace(/[\\^$.*+?()[\]{}|]/g, "\\$&")}`));
  assert.doesNotMatch(log, /ARCHIVIST_LEGACY_WORKSPACE/);
  assert.ok(result.removedVariables.includes("OPENAI_API_KEY"));
  assert.doesNotMatch(formatResult(result), /sk-not-for-tests/);
  assert.equal(fs.readFileSync(path.join(box.developer, "archivist.db"), "utf8"), "real data");
});

test("two runs are isolated from each other", async (t) => {
  const box = sandbox(t);
  const first = await runSmoke({ ...box.options, env: environment(), label: "smoke-1" });
  const second = await runSmoke({ ...box.options, env: environment(), label: "smoke-2" });
  assert.equal(first.ok && second.ok, true, `${formatResult(first)}\n${formatResult(second)}`);
  assert.notEqual(first.profileDir, second.profileDir);
  assert.notEqual(first.port, second.port);
  assert.equal(second.database.libraries, 1, "the second run sees only its own Library");
  assert.deepEqual(isolationAcrossRuns([first, second]), []);
  assert.deepEqual(
    isolationAcrossRuns([first, { ...second, profileDir: first.profileDir, database: { libraries: 2, chats: 2 } }]),
    ["two runs used the same profile", "smoke-2 saw 2 Libraries (expected only its own)", "smoke-2 saw 2 conversations (expected only its own)"],
  );
});

test("a broken startup fails with a useful diagnosis", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "no-display" }) });
  assert.equal(result.ok, false);
  const checks = byName(result);
  assert.equal(checks["Window ready"].ok, false);
  assert.match(checks["Window ready"].detail, /no UI Lab report/);
  assert.equal(checks["IDE host answered"].ok, false);
  const text = formatResult(result);
  assert.match(text, /Hint: Qt cannot open a display/);
  assert.match(text, /no Qt platform plugin could be initialized/, "the log tail is shown");
  assert.equal(fs.existsSync(result.profileDir), false);
});

test("an install without Qt on the loader path says so", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "missing-library" }) });
  assert.equal(result.ok, false);
  assert.match(formatResult(result), /Hint: A shared library the app needs was not found/);
  assert.match(formatResult(result), /libQt6WebEngineQuick\.so\.6/);
});

test("icons that fail to decode fail the run", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "no-svg" }) });
  assert.equal(result.ok, false);
  const checks = byName(result);
  assert.equal(checks["Images decode"].ok, false);
  assert.match(checks["Images decode"].detail, /file\.svg/);
  assert.match(formatResult(result), /Hint: Qt's image plugins are missing/);
});

test("an exception caught by the crash guard fails the run", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "escaped-exception" }) });
  assert.equal(result.ok, false);
  const checks = byName(result);
  assert.equal(checks["No escaped exceptions"].ok, false);
  assert.match(checks["No escaped exceptions"].detail, /database is locked/);
});

test("a start that hangs is stopped within the ready timeout", async (t) => {
  const box = sandbox(t);
  const started = Date.now();
  const result = await runSmoke({ ...box.options, readyTimeoutMs: 1500, env: environment({ FAKE_SMOKE_MODE: "hang" }) });
  assert.ok(Date.now() - started < 8000, "bounded");
  const checks = byName(result);
  assert.equal(checks["Finished in time"].ok, false);
  assert.match(checks["Finished in time"].detail, /no IDE host after 1500 ms/);
  assert.equal(checks["No leftover processes"].ok, true);
  assert.match(formatResult(result), /never logged its address/);
});

test("an IDE host that answers only once startup finishes still passes", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "busy-start" }) });
  assert.equal(byName(result)["IDE host answered"].ok, true, byName(result)["IDE host answered"].detail);
  assert.equal(result.ok, true, formatResult(result));
});

test("a missing IDE bundle points at the build", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "no-bundle" }) });
  const checks = byName(result);
  assert.equal(checks["IDE host answered"].ok, false);
  assert.match(checks["IDE host answered"].detail, /bundle HTTP 404/);
  assert.match(formatResult(result), /npm run build:ide/);
});

test("a bundle whose xterm chunk is missing fails the IDE check", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "no-xterm" }) });
  const checks = byName(result);
  assert.equal(checks["IDE host answered"].ok, false);
  assert.match(checks["IDE host answered"].detail, /missing xterm/);
  assert.match(checks["IDE host answered"].detail, /failed terminal-Qq77Rr88\.js \(HTTP 404\)/);
  assert.match(formatResult(result), /some of its chunks do not/);
});

test("a shell that cannot run a command fails the terminal check", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "no-shell" }) });
  const checks = byName(result);
  assert.equal(checks["Terminal ran a shell"].ok, false);
  assert.match(checks["Terminal ran a shell"].detail, /the shell exited early/);
  assert.equal(checks["IDE host answered"].ok, true);
});

// The harness picks a port that is free, then starts the app; another test
// running in parallel can take it in between. The real IdeServer then
// listens on a free port and logs it, and the run still passes. The fake
// app crashed instead, which showed up as "the idle step did not run".
test("a port taken before the app binds falls back to a free one", async (t) => {
  const box = sandbox(t);
  const blocker = net.createServer();
  await new Promise((resolve) => blocker.listen(0, "127.0.0.1", resolve));
  t.after(() => blocker.close());
  const taken = blocker.address().port;
  const result = await runSmoke({ ...box.options, env: environment(), port: taken });
  assert.equal(result.ok, true, formatResult(result));
  assert.notEqual(new URL(result.ideUrl).port, String(taken));
  assert.match(byName(result)["Window goes idle"].detail, /quiet \d+ ms after ready/);
});

test("a window that never stops drawing fails the idle check", async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "busy-idle" }) });
  const checks = byName(result);
  assert.equal(result.ok, false);
  assert.equal(checks["Window goes idle"].ok, false);
  assert.match(checks["Window goes idle"].detail, /still drawing 3000 ms after ready \(190 frames\): running animations: Spinner\.qml opacity \(hidden\)/);
  assert.equal(checks["Scenario passed"].ok, true);
});

test("a write to the developer profile fails the run", async (t) => {
  const box = sandbox(t);
  const target = path.join(box.developer, "Archivist.ini");
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "touch-home", FAKE_SMOKE_HOME_FILE: target }) });
  const checks = byName(result);
  assert.equal(checks["Developer profile untouched"].ok, false);
  assert.match(checks["Developer profile untouched"].detail, /changed: .*Archivist\.ini/);
});

test("helpers left running after the app quits are reported and stopped", { skip: process.platform === "win32" && "process groups are POSIX" }, async (t) => {
  const box = sandbox(t);
  const result = await runSmoke({ ...box.options, env: environment({ FAKE_SMOKE_MODE: "leftover" }) });
  const checks = byName(result);
  assert.equal(checks["No leftover processes"].ok, false);
});

test("fingerprints notice added, removed and changed files", (t) => {
  const box = sandbox(t);
  const watched = [{ path: path.join(box.dir, "developer") }];
  const before = fingerprint(watched);
  assert.deepEqual(compareFingerprints(before, fingerprint(watched)), []);
  fs.writeFileSync(path.join(box.developer, "new.txt"), "x");
  fs.rmSync(path.join(box.developer, "archivist.db"));
  const changes = compareFingerprints(before, fingerprint(watched));
  assert.equal(changes.length, 2);
  assert.ok(changes.some((line) => line.startsWith("added:")));
  assert.ok(changes.some((line) => line.startsWith("removed:")));
});

test("the developer profile covers each platform's locations", () => {
  const root = path.join(os.tmpdir(), "repo");
  const mac = developerProfilePaths({ root, platform: "darwin", home: "/Users/a" }).map((entry) => entry.path);
  assert.ok(mac.includes("/Users/a/Library/Application Support/Archivist"));
  assert.ok(mac.includes("/Users/a/Library/Preferences/local.archivist.Archivist.plist"));
  assert.ok(mac.includes(path.join(root, "backend", "data")));
  const linux = developerProfilePaths({ root, platform: "linux", home: "/home/a", env: {} }).map((entry) => entry.path);
  assert.ok(linux.includes("/home/a/.local/share/Archivist"));
  assert.ok(linux.includes("/home/a/.config/Archivist"));
  const win = developerProfilePaths({ root, platform: "win32", home: "C:/Users/a", env: { APPDATA: "C:/R", LOCALAPPDATA: "C:/L" } }).map((entry) => entry.path);
  assert.ok(win.includes(path.win32.join("C:/R", "Archivist")));
});

test("only smoke profiles are ever removed", (t) => {
  const box = sandbox(t);
  assert.throws(() => removeProfile(box.developer, path.dirname(box.developer)), /not a smoke profile/);
  const mine = fs.mkdtempSync(path.join(box.options.profileBase, PROFILE_PREFIX));
  assert.throws(() => removeProfile(mine, os.tmpdir()), /not a smoke profile/);
  removeProfile(mine, box.options.profileBase);
  assert.equal(fs.existsSync(mine), false);
});
