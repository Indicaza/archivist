// npm run doctor names each missing prerequisite with a fix, and changes
// nothing. Missing tools are simulated with a restricted PATH and stubs.
//
//   node --test scripts/test-doctor.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const doctor = path.join(repoRoot, "scripts/doctor.mjs");
const nodeDirectory = path.dirname(process.execPath);
const posix = process.platform !== "win32";

const temporaryRoots = [];
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

function stubDirectory(stubs) {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-doctor-stubs-"));
  temporaryRoots.push(directory);
  for (const [name, output] of Object.entries(stubs)) {
    const file = path.join(directory, name);
    fs.writeFileSync(file, `#!/bin/sh\necho "${output}"\n`);
    fs.chmodSync(file, 0o755);
  }
  return directory;
}

function runDoctor(args, pathEntries) {
  const result = spawnSync(process.execPath, [doctor, "--json", ...args], {
    encoding: "utf8",
    env: { ...process.env, PATH: pathEntries.join(path.delimiter) },
  });
  return { status: result.status, report: JSON.parse(result.stdout), stderr: result.stderr };
}

const byName = (report, name) => report.checks.find((check) => check.name === name);

describe("doctor", { skip: posix ? false : "stub tools are POSIX shell scripts" }, () => {
  test("names every missing tool with a fix and exits 1", () => {
    const { status, report } = runDoctor(["--no-native"], [nodeDirectory]);
    assert.equal(status, 1);
    for (const name of ["Git", "Python 3", "CMake 3.24+", "Ninja"]) {
      const check = byName(report, name);
      assert.equal(check.status, "missing", name);
      assert.match(check.detail, /not found on PATH/);
      assert.ok(check.fix.length > 0, `${name} has a fix`);
    }
    assert.equal(byName(report, "Native probe").status, "skipped");
  });

  test("rejects tools that are too old", () => {
    const stubs = stubDirectory({
      git: "git version 2.40.0",
      python3: "Python 3.6.9",
      cmake: "cmake version 3.20.0",
      ninja: "1.11.1",
    });
    const { status, report } = runDoctor(["--no-native"], [stubs, nodeDirectory]);
    assert.equal(status, 1);
    assert.match(byName(report, "CMake 3.24+").detail, /3\.20\.0, need 3\.24\+/);
    assert.match(byName(report, "Python 3").detail, /3\.6\.9, need 3\.8\+/);
    assert.equal(byName(report, "Git").status, "ok");
    assert.equal(byName(report, "Ninja").status, "ok");
  });

  test("passes when every tool is present and the native probe is skipped", () => {
    const stubs = stubDirectory({
      git: "git version 2.40.0",
      python3: "Python 3.12.1",
      cmake: "cmake version 3.28.3",
      ninja: "1.11.1",
    });
    const { status, report } = runDoctor(["--no-native"], [stubs, nodeDirectory]);
    assert.equal(status, 0, JSON.stringify(report, null, 2));
  });

  test("the native probe searches ARCHIVIST_QT_PREFIX like the build does", {
    skip: spawnSync("cmake", ["--version"]).status === 0 && spawnSync("ninja", ["--version"]).status === 0
      ? false
      : "needs CMake and Ninja",
  }, () => {
    // A stand-in Qt kit: a config file that reports every module found.
    const prefix = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-fake-qt-"));
    temporaryRoots.push(prefix);
    const configDir = path.join(prefix, "lib", "cmake", "Qt6");
    fs.mkdirSync(configDir, { recursive: true });
    fs.writeFileSync(path.join(configDir, "Qt6Config.cmake"), [
      "set(Qt6_FOUND TRUE)",
      "set(Qt6_VERSION 6.99.0)",
      "foreach(component IN LISTS Qt6_FIND_COMPONENTS)",
      "  set(Qt6${component}_FOUND TRUE)",
      "endforeach()",
      "",
    ].join("\n"));
    const result = spawnSync(process.execPath, [doctor, "--json"], {
      encoding: "utf8",
      env: { ...process.env, CMAKE_PREFIX_PATH: "", ARCHIVIST_QT_PREFIX: prefix, ARCHIVIST_NO_HOMEBREW: "1" },
    });
    const report = JSON.parse(result.stdout);
    const qt = byName(report, "Qt 6.8+");
    assert.equal(qt?.status, "ok", JSON.stringify(qt));
    assert.match(qt.detail, /6\.99\.0 at .*archivist-fake-qt-/);
  });

  test("the native probe reports Qt by name and leaves the checkout unchanged", {
    skip: spawnSync("cmake", ["--version"]).status === 0 && spawnSync("ninja", ["--version"]).status === 0
      ? false
      : "needs CMake and Ninja",
  }, () => {
    const gitStatus = () => spawnSync("git", ["status", "--porcelain", "--untracked-files=all"], {
      cwd: repoRoot,
      encoding: "utf8",
    }).stdout;
    const before = gitStatus();
    const emptyPrefix = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-no-qt-"));
    temporaryRoots.push(emptyPrefix);
    const result = spawnSync(process.execPath, [doctor, "--json", "--qt-prefix", emptyPrefix], {
      encoding: "utf8",
      env: { ...process.env, CMAKE_PREFIX_PATH: "" },
    });
    const report = JSON.parse(result.stdout);
    const qt = byName(report, "Qt 6.8+");
    assert.ok(qt, "Qt is reported by name");
    assert.equal(byName(report, "C++20")?.status, "ok");
    if (qt.status !== "ok") {
      assert.equal(result.status, 1);
      assert.ok(qt.fix.includes("CMAKE_PREFIX_PATH"));
      // Either no Qt anywhere (the searched prefix is named) or a system
      // Qt that is too old (its version and location are named).
      assert.match(qt.detail, /searched .*archivist-no-qt-|found Qt \d+\.\d+/);
    }
    assert.equal(gitStatus(), before, "doctor changed the checkout");
  });
});
