// Native configure rules (scripts/native-config.mjs): fresh configure and
// incremental rebuild in a checkout whose path has spaces and non-ASCII
// characters, and safe recovery from stale caches.
//
//   node --test scripts/test-native-config.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { buildArguments, compilerLauncher, configureArguments, resolveConfiguration, toolEnvironment } from "./native-config.mjs";

const script = path.join(path.dirname(fileURLToPath(import.meta.url)), "native-config.mjs");
const has = (command) => spawnSync(command, ["--version"], { stdio: "ignore" }).status === 0;
const nativeTools = has("cmake") && has("ninja") ? false : "needs CMake and Ninja";

const temporaryRoots = [];
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

// A tiny C++ project standing in for frontend/, so the rules can be
// exercised without Qt.
function makeCheckout(label = "checkout") {
  const parent = fs.mkdtempSync(path.join(os.tmpdir(), "archivist native "));
  temporaryRoots.push(parent);
  const root = path.join(parent, `${label} with spaces ü`);
  const source = path.join(root, "frontend");
  fs.mkdirSync(source, { recursive: true });
  fs.writeFileSync(path.join(source, "CMakeLists.txt"), [
    "cmake_minimum_required(VERSION 3.24)",
    "project(Fixture LANGUAGES CXX)",
    "set(CMAKE_CXX_STANDARD 20)",
    "option(ARCHIVIST_BUILD_TESTS \"\" OFF)",
    "add_executable(fixture main.cpp)",
    "",
  ].join("\n"));
  fs.writeFileSync(path.join(source, "main.cpp"), "int main() { return 0; }\n");
  return { root, source };
}

function run(checkout, args, env = {}) {
  const result = spawnSync(process.execPath, [script, ...args, "--root", checkout.root, "--source", checkout.source], {
    encoding: "utf8",
    env: {
      ...process.env,
      ARCHIVIST_NO_HOMEBREW: "1",
      // Hermetic: no compiler cache from the machine running the tests.
      ARCHIVIST_COMPILER_LAUNCHER: "none",
      CMAKE_PREFIX_PATH: "",
      CXX: "",
      CMAKE_TOOLCHAIN_FILE: "",
      ARCHIVIST_CMAKE_TOOLCHAIN_FILE: "",
      ...env,
    },
  });
  return { status: result.status, output: result.stdout + result.stderr };
}

const buildDirectory = (checkout, name = "frontend-debug") => path.join(checkout.root, "build", name);

describe("native-config", { skip: nativeTools }, () => {
  test("fresh configure and incremental rebuild work in a path with spaces", () => {
    const checkout = makeCheckout();
    const first = run(checkout, ["build", "debug"]);
    assert.equal(first.status, 0, first.output);
    assert.ok(fs.existsSync(path.join(buildDirectory(checkout), "CMakeCache.txt")));

    const noop = run(checkout, ["build", "debug"]);
    assert.equal(noop.status, 0, noop.output);
    assert.match(noop.output, /CMake cache compatible/);
    assert.match(noop.output, /no work to do/);

    fs.appendFileSync(path.join(checkout.source, "main.cpp"), "// changed\n");
    const incremental = run(checkout, ["build", "debug"]);
    assert.equal(incremental.status, 0, incremental.output);
    assert.match(incremental.output, /Building CXX object/);
  });

  test("a toolchain file keeps the cache across builds", () => {
    // CMake stores the toolchain as C:/...; comparing it to C:\... reset
    // the cache, and rebuilt everything, on every Windows build.
    const checkout = makeCheckout();
    const toolchain = path.join(checkout.root, "tool chain.cmake");
    fs.writeFileSync(toolchain, "# empty toolchain\n");
    const first = run(checkout, ["build", "debug"], { CMAKE_TOOLCHAIN_FILE: toolchain });
    assert.equal(first.status, 0, first.output);
    const again = run(checkout, ["build", "debug"], { CMAKE_TOOLCHAIN_FILE: toolchain });
    assert.equal(again.status, 0, again.output);
    assert.match(again.output, /CMake cache compatible/);
    assert.doesNotMatch(again.output, /toolchain file changed/);
  });

  test("each configuration gets its own build directory under build/", () => {
    const checkout = makeCheckout();
    for (const name of ["debug", "test", "release"]) {
      const result = run(checkout, ["configure", name]);
      assert.equal(result.status, 0, result.output);
    }
    const cache = (name) => fs.readFileSync(path.join(buildDirectory(checkout, name), "CMakeCache.txt"), "utf8");
    assert.match(cache("frontend-debug"), /CMAKE_BUILD_TYPE:STRING=Debug/);
    assert.match(cache("frontend-test"), /ARCHIVIST_BUILD_TESTS:BOOL=ON/);
    assert.match(cache("frontend-release"), /CMAKE_BUILD_TYPE:STRING=Release/);
    assert.equal(fs.existsSync(path.join(checkout.source, "CMakeCache.txt")), false, "no in-source build");
  });

  test("a cache from a moved checkout is reset and reconfigured", () => {
    const original = makeCheckout("original");
    assert.equal(run(original, ["configure", "debug"]).status, 0);
    const moved = makeCheckout("moved");
    fs.cpSync(path.join(original.root, "build"), path.join(moved.root, "build"), { recursive: true });

    const result = run(moved, ["configure", "debug", "--if-needed"]);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Resetting stale CMake cache .*configured for/);
    const cache = fs.readFileSync(path.join(buildDirectory(moved), "CMakeCache.txt"), "utf8");
    assert.ok(cache.includes(moved.source.replaceAll("\\", "/")) || cache.includes(moved.source));
  });

  test("a cache with another build type or generator is reset", () => {
    const checkout = makeCheckout();
    assert.equal(run(checkout, ["configure", "debug"]).status, 0);
    const cacheFile = path.join(buildDirectory(checkout), "CMakeCache.txt");
    fs.writeFileSync(cacheFile, fs.readFileSync(cacheFile, "utf8").replace("CMAKE_BUILD_TYPE:STRING=Debug", "CMAKE_BUILD_TYPE:STRING=Release"));
    const result = run(checkout, ["configure", "debug", "--if-needed"]);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Resetting stale CMake cache .*Release build, not Debug/);
  });

  test("a different compiler is configured in a fresh cache", {
    skip: has("g++") && has("clang++") ? false : "needs g++ and clang++",
  }, () => {
    const checkout = makeCheckout();
    assert.equal(run(checkout, ["configure", "debug"], { CXX: "g++" }).status, 0);
    const result = run(checkout, ["build", "debug"], { CXX: "clang++" });
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Resetting stale CMake cache .*compiler/);
    const cache = fs.readFileSync(path.join(buildDirectory(checkout), "CMakeCache.txt"), "utf8");
    assert.match(cache, /CMAKE_CXX_COMPILER_ID:INTERNAL=Clang|CMAKE_CXX_COMPILER:(?:FILEPATH|STRING|UNINITIALIZED)=.*clang/);
  });

  test("a prefix change reconfigures in place without deleting the build", () => {
    const checkout = makeCheckout();
    assert.equal(run(checkout, ["build", "debug"]).status, 0);
    const marker = path.join(buildDirectory(checkout), "keep-me");
    fs.writeFileSync(marker, "x");
    const prefix = fs.mkdtempSync(path.join(os.tmpdir(), "archivist qt prefix "));
    temporaryRoots.push(prefix);
    const result = run(checkout, ["configure", "debug", "--if-needed"], { ARCHIVIST_QT_PREFIX: prefix });
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Reconfiguring .*search prefixes/);
    assert.ok(fs.existsSync(marker), "build directory kept");
    assert.ok(fs.readFileSync(path.join(buildDirectory(checkout), "CMakeCache.txt"), "utf8").includes(prefix));
  });

  test("--fresh resets the cache", () => {
    const checkout = makeCheckout();
    assert.equal(run(checkout, ["configure", "debug"]).status, 0);
    const result = run(checkout, ["configure", "debug", "--fresh"]);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Resetting stale CMake cache .*--fresh/);
  });

  test("a failed configure says how to recover", () => {
    const checkout = makeCheckout();
    fs.writeFileSync(path.join(checkout.source, "CMakeLists.txt"), "cmake_minimum_required(VERSION 3.24)\nproject(Broken NONE)\nmessage(FATAL_ERROR \"broken\")\n");
    const result = run(checkout, ["configure", "debug"]);
    assert.notEqual(result.status, 0);
    assert.match(result.output, /configure debug --fresh/);
    assert.match(result.output, /npm run doctor/);
  });
});

describe("configure arguments", () => {
  test("explicit Qt prefix, CMAKE_PREFIX_PATH and toolchain are passed, in that order", () => {
    const config = resolveConfiguration("debug", {
      root: "/repo",
      env: {
        ARCHIVIST_QT_PREFIX: "/opt/Qt/6.8.3/gcc_64",
        CMAKE_PREFIX_PATH: ["/opt/sqlite", "/opt/other"].join(path.delimiter),
        CMAKE_TOOLCHAIN_FILE: "/opt/vcpkg/scripts/buildsystems/vcpkg.cmake",
        ARCHIVIST_NO_HOMEBREW: "1",
      },
    });
    const args = configureArguments(config);
    assert.ok(args.includes(`-DCMAKE_PREFIX_PATH=${[
      path.resolve("/opt/Qt/6.8.3/gcc_64"),
      path.resolve("/opt/sqlite"),
      path.resolve("/opt/other"),
    ].join(";")}`));
    assert.ok(args.includes(`-DCMAKE_TOOLCHAIN_FILE=${path.resolve("/opt/vcpkg/scripts/buildsystems/vcpkg.cmake")}`));
    assert.ok(args.includes("-DCMAKE_BUILD_TYPE=Debug"));
    assert.equal(config.buildDirectory, path.join("/repo", "build", "frontend-debug"));
  });

  test("multi-config generators get configuration types and --config", () => {
    const config = resolveConfiguration("release", {
      root: "/repo",
      env: { ARCHIVIST_CMAKE_GENERATOR: "Visual Studio 17 2022", ARCHIVIST_NO_HOMEBREW: "1" },
    });
    assert.ok(configureArguments(config).includes("-DCMAKE_CONFIGURATION_TYPES=Release"));
    assert.deepEqual(buildArguments(config, ["archivist-qt"]).slice(2), ["--config", "Release", "--target", "archivist-qt"]);
  });

  test("no machine-specific path is added without input", () => {
    const config = resolveConfiguration("test", { root: "/repo", env: { ARCHIVIST_NO_HOMEBREW: "1" } });
    assert.deepEqual(config.prefixes, []);
    assert.equal(configureArguments(config).some((arg) => arg.startsWith("-DCMAKE_PREFIX_PATH")), false);
    assert.ok(configureArguments(config).includes("-DARCHIVIST_BUILD_TESTS=ON"));
  });
});

test("native tools on Windows never see npm's node_modules/.bin shims", () => {
  const env = { Path: "D:\\a\\repo\\node_modules\\.bin;C:\\Windows\\system32;D:\\a\\repo\\frontend\\node_modules\\.bin\\;C:\\Tools", OTHER: "x" };
  assert.deepEqual(toolEnvironment(env, "win32"), { Path: "C:\\Windows\\system32;C:\\Tools", OTHER: "x" });
  const posix = { PATH: "/repo/node_modules/.bin:/usr/bin" };
  assert.equal(toolEnvironment(posix, "darwin"), posix);
});

test("a compiler cache on PATH is used on macOS and Linux, and only when named on Windows", () => {
  const find = (name) => (name === "ccache" ? "/usr/bin/ccache" : "");
  assert.equal(compilerLauncher({}, "Ninja", find, "darwin"), "/usr/bin/ccache");
  assert.equal(compilerLauncher({}, "Ninja", find, "win32"), "");
  assert.equal(compilerLauncher({ ARCHIVIST_COMPILER_LAUNCHER: "ccache" }, "Ninja", find, "win32"), "/usr/bin/ccache");
  assert.equal(compilerLauncher({ ARCHIVIST_COMPILER_LAUNCHER: "none" }, "Ninja", find, "linux"), "");
  assert.equal(compilerLauncher({}, "Visual Studio 17 2022", find, "linux"), "");
  const config = { ...resolveConfiguration("debug", { root: "/repo", env: { ARCHIVIST_NO_HOMEBREW: "1" } }), launcher: "/usr/bin/ccache" };
  assert.ok(configureArguments(config).includes("-DCMAKE_CXX_COMPILER_LAUNCHER=/usr/bin/ccache"));
  assert.ok(configureArguments(config).includes("-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>"));
});

test("Forge uses its own project and keeps deployment guards confined to packages", () => {
  const checkout = makeCheckout();
  const forge = resolveConfiguration("forge", { root: checkout.root });
  const app = resolveConfiguration("package", { root: checkout.root });
  assert.equal(forge.sourceDirectory, path.join(checkout.root, "forge"));
  assert.equal(forge.buildDirectory, buildDirectory(checkout, "forge-release"));
  assert.equal(forge.definitions.FORGE_BUILD_TESTS, "ON");
  assert.equal(app.sourceDirectory, checkout.source);
  assert.equal(app.buildDirectory, buildDirectory(checkout, "frontend-package"));
  assert.equal(app.definitions.ARCHIVIST_INSTALLATION_GUARD, "ON");
  assert.equal(app.definitions.ARCHIVIST_DEPLOY_RUNTIME, "ON");
  assert.equal(app.definitions.ARCHIVIST_USE_REPOSITORY_PATHS, "OFF");
  assert.equal(resolveConfiguration("release").definitions.ARCHIVIST_INSTALLATION_GUARD, undefined);
});
