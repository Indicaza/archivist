// Configures the test build, builds the test executables and runs CTest,
// without Bash. `npm run test:native` runs this.
//
//   node scripts/native-test.mjs [-R <regex>] [--with-app] [-j <n>] [--timeout <s>]
//
//   -R <regex>     run only matching tests, and build only the executables
//                  they run (not every test), so a focused run is fast
//   --with-app     also build archivist-qt in the same build directory, so
//                  CI and check:pre-pr compile the app and tests once
//                  (qml-types and smoke take --build-dir build/frontend-test)
//   -j <n>         tests run in parallel (default: CPU count, or
//                  ARCHIVIST_TEST_PARALLEL); every test uses its own
//                  disposable profile
//   --timeout <s>  per-test limit for tests without their own TIMEOUT
//                  (default 300, or ARCHIVIST_TEST_TIMEOUT), so a hung test
//                  fails instead of holding the run
//
// Fails when configure or build fails, when CTest lists no tests, or when
// any test fails, times out or is not run. Prints pass/fail/skip counts and
// the names of skipped tests, read from CTest's JUnit report.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { buildArguments, buildEnvironment, configure, resolveConfiguration } from "./native-config.mjs";

const scriptPath = fileURLToPath(import.meta.url);

const positiveInteger = (value, fallback) => {
  const number = Number.parseInt(value ?? "", 10);
  return Number.isInteger(number) && number > 0 ? number : fallback;
};

function parseArguments(argv, env = process.env) {
  const options = {
    filter: "",
    root: undefined,
    source: undefined,
    withApp: false,
    parallel: positiveInteger(env.ARCHIVIST_TEST_PARALLEL, os.availableParallelism?.() ?? os.cpus().length),
    timeout: positiveInteger(env.ARCHIVIST_TEST_TIMEOUT, 300),
  };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    const value = argv[index + 1];
    if (argument === "--with-app") {
      options.withApp = true;
      continue;
    }
    if ((argument === "-j" || argument === "--parallel") && value) {
      options.parallel = positiveInteger(value, options.parallel);
    } else if (argument === "--timeout" && value) {
      options.timeout = positiveInteger(value, options.timeout);
    } else if (argument === "-R" && value) {
      options.filter = value;
    } else if (argument === "--root" && value) {
      options.root = path.resolve(value);
    } else if (argument === "--source" && value) {
      options.source = value;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
    index += 1;
  }
  return options;
}

function run(command, args, options = {}) {
  const result = spawnSync(command, args, { stdio: "inherit", env: buildEnvironment(), ...options });
  if (result.error) {
    throw new Error(result.error.code === "ENOENT"
      ? `${command} was not found on PATH. Run npm run doctor for setup help.`
      : result.error.message);
  }
  return result.status ?? 1;
}

function ctestArguments(config, extra) {
  const args = ["--test-dir", config.buildDirectory];
  if (config.multiConfig) {
    args.push("-C", config.buildType);
  }
  return [...args, ...extra];
}

function listedTests(config, filter) {
  const result = spawnSync(
    "ctest",
    ctestArguments(config, ["--show-only=json-v1", ...(filter ? ["-R", filter] : [])]),
    { encoding: "utf8", maxBuffer: 64 * 1024 * 1024 },
  );
  if (result.error || result.status !== 0) {
    throw new Error(`ctest could not list tests: ${result.error?.message ?? result.stderr.trim()}`);
  }
  return JSON.parse(result.stdout).tests.map((test) => test.name);
}

// Each test's command line, read from the CTestTestfile.cmake that
// configure writes (CTest itself omits commands whose program is not built
// yet). Tests whose command it can't read get none.
export function ctestCommands(text) {
  const commands = new Map();
  // CMake writes the name as [=[name]=] up to 3.x and as "name" from 4.x.
  const unescape = (value) => value.replace(/\\(.)/g, "$1");
  for (const match of text.matchAll(/^add_test\((?:\[=\[(.+?)\]=\]|"((?:[^"\\]|\\.)*)")\s+(.*)\)\s*$/gm)) {
    const name = match[1] ?? unescape(match[2]);
    commands.set(name, [...match[3].matchAll(/"((?:[^"\\]|\\.)*)"/g)].map((part) => unescape(part[1])));
  }
  return commands;
}

function testDetails(config, names) {
  let commands = new Map();
  try {
    commands = ctestCommands(fs.readFileSync(path.join(config.buildDirectory, "CTestTestfile.cmake"), "utf8"));
  } catch {
    // No test file: the caller builds everything.
  }
  return names.map((name) => ({ name, command: commands.get(name) ?? [] }));
}

// The build targets a set of tests needs: every program in the build
// directory that a test's command runs or names (a Node test can pass one
// as an argument). Returns null when a test names none, so the caller
// builds everything instead of guessing.
export function targetsForTests(tests, buildDirectory) {
  // Real paths: Windows temp folders can be 8.3 short names (RUNNER~1)
  // while CMake writes the long form.
  const real = (file) => {
    try {
      return fs.realpathSync.native(file);
    } catch {
      try {
        return path.join(fs.realpathSync.native(path.dirname(file)), path.basename(file));
      } catch {
        return path.resolve(file);
      }
    }
  };
  const base = real(buildDirectory);
  const inside = (file) => {
    const relative = path.relative(base, real(file));
    return relative && !relative.startsWith("..") && !path.isAbsolute(relative);
  };
  const targets = new Set();
  for (const test of tests) {
    const programs = test.command
      .filter((part) => typeof part === "string" && path.isAbsolute(part) && inside(part))
      .map((part) => path.basename(part).replace(/\.exe$/i, ""));
    if (programs.length === 0) {
      return null;
    }
    programs.forEach((program) => targets.add(program));
  }
  return [...targets].sort();
}

export function summarizeJUnit(xml) {
  const cases = [...xml.matchAll(/<testcase\b([^>]*?)(\/>|>([\s\S]*?)<\/testcase>)/g)].map((match) => {
    const name = /\bname="([^"]*)"/.exec(match[1])?.[1] ?? "";
    const status = /\bstatus="([^"]*)"/.exec(match[1])?.[1] ?? "";
    const body = match[3] ?? "";
    const skipped = status === "notrun" || status === "disabled" || /<skipped\b/.test(body);
    const failed = !skipped && (status === "fail" || /<failure\b|<error\b/.test(body));
    const message = /<skipped\b[^>]*message="([^"]*)"/.exec(body)?.[1] ?? "";
    return { name, state: failed ? "fail" : skipped ? "skip" : "pass", message };
  });
  return {
    pass: cases.filter((entry) => entry.state === "pass").length,
    fail: cases.filter((entry) => entry.state === "fail").map((entry) => entry.name),
    skip: cases.filter((entry) => entry.state === "skip").map((entry) => ({ name: entry.name, reason: entry.message })),
  };
}

function main() {
  const options = parseArguments(process.argv.slice(2));
  const config = resolveConfiguration("test", { root: options.root, source: options.source });

  let status = configure(config);
  if (status !== 0) {
    return status;
  }

  const tests = listedTests(config, options.filter);
  if (tests.length === 0) {
    console.error(`native-test: CTest lists no tests in ${config.buildDirectory}${options.filter ? ` matching ${options.filter}` : ""}.`);
    return 1;
  }

  // A focused run builds only what its tests run; a full run builds the
  // aggregate, so no registered test can be left unbuilt.
  const focused = options.filter ? targetsForTests(testDetails(config, tests), config.buildDirectory) : null;
  const targets = [...(focused ?? ["archivist-tests"]), ...(options.withApp ? ["archivist-qt"] : [])];
  console.log(`native-test: building ${targets.join(", ")}`);
  status = run("cmake", buildArguments(config, targets));
  if (status !== 0) {
    console.error("native-test: building the test executables failed.");
    return status;
  }

  const junit = path.join(config.buildDirectory, "archivist-ctest-junit.xml");
  fs.rmSync(junit, { force: true });
  const ctestStatus = run("ctest", ctestArguments(config, [
    "--output-on-failure",
    "--parallel", String(options.parallel),
    "--timeout", String(options.timeout),
    "--output-junit", junit,
    ...(options.filter ? ["-R", options.filter] : []),
  ]));

  if (fs.existsSync(junit)) {
    const summary = summarizeJUnit(fs.readFileSync(junit, "utf8"));
    console.log(`\nNative tests: ${summary.pass} passed, ${summary.fail.length} failed, ${summary.skip.length} skipped (of ${tests.length} registered).`);
    for (const name of summary.fail) {
      console.log(`  failed: ${name}`);
    }
    for (const { name, reason } of summary.skip) {
      console.log(`  skipped: ${name}${reason ? ` (${reason})` : ""}`);
    }
  }
  return ctestStatus === 0 ? 0 : ctestStatus;
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  try {
    process.exitCode = main();
  } catch (error) {
    console.error(`native-test: ${error.message}`);
    process.exitCode = 1;
  }
}
