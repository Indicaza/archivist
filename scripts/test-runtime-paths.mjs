// M1 7e: one runtime location rule for every script, separate per checkout
// and per test profile. The app's copy is tested in core_app_profile_test.
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import {
  lastLines,
  legacyRuntimeDirectory,
  logsDirectory,
  repositoryRoot,
  runtimeDirectory,
} from "./runtime-paths.mjs";

const scriptsDir = path.dirname(fileURLToPath(import.meta.url));

test("each checkout keeps its own runtime folder", () => {
  const a = path.resolve("/work/archivist-a");
  const b = path.resolve("/work/archivist-b");
  assert.equal(runtimeDirectory(a, {}), path.join(a, "runtime"));
  assert.equal(logsDirectory(b, {}), path.join(b, "runtime", "logs"));
  assert.notEqual(runtimeDirectory(a, {}), runtimeDirectory(b, {}));
  assert.equal(runtimeDirectory(undefined, {}), path.join(repositoryRoot, "runtime"));
});

test("a test profile keeps its runtime files inside the profile", () => {
  const profile = path.resolve("/tmp/archivist-profile");
  assert.equal(runtimeDirectory("/work/a", { ARCHIVIST_PROFILE_DIR: profile }), path.join(profile, "runtime"));
  assert.equal(runtimeDirectory("/work/a", { ARCHIVIST_PROFILE_DIR: "   " }), path.join("/work/a", "runtime"));
});

test("ARCHIVIST_RUNTIME_DIR wins over everything", () => {
  const explicit = path.resolve("/var/tmp/archivist-runtime");
  assert.equal(
    runtimeDirectory("/work/a", { ARCHIVIST_RUNTIME_DIR: explicit, ARCHIVIST_PROFILE_DIR: "/tmp/p" }),
    explicit,
  );
});

test("the pre-7e folder is only named for stopping old launches", () => {
  assert.equal(legacyRuntimeDirectory("/work/a"), path.join("/work/a", "backend", "data", "runtime"));
});

test("lastLines keeps the end of a log", () => {
  assert.deepEqual(lastLines("a\nb\nc\n", 2), ["b", "c"]);
  assert.deepEqual(lastLines("a\r\nb", 5), ["a", "b"]);
  assert.deepEqual(lastLines("", 3), []);
});

test("the CLI and the shell launchers agree", { skip: process.platform === "win32" && "bash launchers are macOS/Linux only" }, () => {
  const runtime = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-runtime-"));
  try {
    for (const env of [{}, { ARCHIVIST_PROFILE_DIR: runtime }, { ARCHIVIST_RUNTIME_DIR: runtime }]) {
      const fullEnv = { ...process.env, ARCHIVIST_RUNTIME_DIR: "", ARCHIVIST_PROFILE_DIR: "", ...env };
      const fromNode = spawnSync(process.execPath, [path.join(scriptsDir, "runtime-paths.mjs"), "logs"], {
        encoding: "utf8",
        env: fullEnv,
      });
      assert.equal(fromNode.status, 0, fromNode.stderr);
      const fromShell = spawnSync(
        "bash",
        ["-c", 'ROOT="$1"; source "$1/scripts/runtime-paths.sh"; printf "%s" "$LOG_DIR"', "_", repositoryRoot],
        { encoding: "utf8", env: fullEnv },
      );
      assert.equal(fromShell.status, 0, fromShell.stderr);
      assert.equal(path.resolve(fromShell.stdout), fromNode.stdout.trim());
    }

    fs.mkdirSync(path.join(runtime, "logs"), { recursive: true });
    fs.writeFileSync(path.join(runtime, "logs", "frontend.log"), "one\ntwo\n");
    const shown = spawnSync(process.execPath, [path.join(scriptsDir, "runtime-paths.mjs"), "tail"], {
      encoding: "utf8",
      env: { ...process.env, ARCHIVIST_RUNTIME_DIR: runtime },
    });
    assert.equal(shown.status, 0, shown.stderr);
    assert.equal(shown.stdout, "one\ntwo\n");
  } finally {
    fs.rmSync(runtime, { recursive: true, force: true });
  }
});
