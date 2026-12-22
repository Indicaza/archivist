// Configures the test build, builds every registered test executable (the
// archivist-tests aggregate target) and runs CTest, without Bash.
// `npm run test:native` runs this.
//
//   node scripts/native-test.mjs [-R <regex>]
//
// Fails when configure or build fails, when CTest lists no tests, or when
// any test fails or is not run. Prints pass/fail/skip counts and the names
// of skipped tests, read from CTest's JUnit report.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { buildArguments, configure, resolveConfiguration, toolEnvironment } from "./native-config.mjs";

const scriptPath = fileURLToPath(import.meta.url);

function parseArguments(argv) {
  const options = { filter: "", root: undefined, source: undefined };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    const value = argv[index + 1];
    if (argument === "-R" && value) {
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
  const result = spawnSync(command, args, { stdio: "inherit", env: toolEnvironment(), ...options });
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

  status = run("cmake", buildArguments(config, ["archivist-tests"]));
  if (status !== 0) {
    console.error("native-test: building the test executables failed.");
    return status;
  }

  const junit = path.join(config.buildDirectory, "archivist-ctest-junit.xml");
  fs.rmSync(junit, { force: true });
  const ctestStatus = run("ctest", ctestArguments(config, [
    "--output-on-failure",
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
