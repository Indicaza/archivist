// The native test runner (scripts/native-test.mjs) builds every registered
// test, runs CTest and fails on any failed, unbuilt or missing test. Uses a
// small fixture project with the same aggregate target as frontend/.
//
//   node --test scripts/test-native-test.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { summarizeJUnit } from "./native-test.mjs";

const script = path.join(path.dirname(fileURLToPath(import.meta.url)), "native-test.mjs");
const frontendLists = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "frontend", "CMakeLists.txt");
const has = (command) => spawnSync(command, ["--version"], { stdio: "ignore" }).status === 0;
const nativeTools = has("cmake") && has("ninja") && has("ctest") ? false : "needs CMake, CTest and Ninja";

const temporaryRoots = [];
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

// The aggregate block, copied from frontend/CMakeLists.txt so the fixture
// exercises the real thing.
function aggregateBlock() {
  const text = fs.readFileSync(frontendLists, "utf8");
  const start = text.indexOf("    # `archivist-tests` builds every executable");
  const end = text.indexOf("    endforeach()", start) + "    endforeach()".length;
  assert.ok(start > 0 && end > start, "aggregate block found in frontend/CMakeLists.txt");
  return text.slice(start, end);
}

function makeCheckout(tests) {
  const parent = fs.mkdtempSync(path.join(os.tmpdir(), "archivist native test "));
  temporaryRoots.push(parent);
  const root = path.join(parent, "checkout with spaces");
  const source = path.join(root, "frontend");
  fs.mkdirSync(source, { recursive: true });
  fs.writeFileSync(path.join(source, "app.cpp"), "int main() { return 0; }\n");
  const lines = [
    "cmake_minimum_required(VERSION 3.24)",
    "project(Fixture LANGUAGES CXX)",
    "add_executable(archivist-qt app.cpp)",
    "option(ARCHIVIST_BUILD_TESTS \"\" OFF)",
    "if(ARCHIVIST_BUILD_TESTS)",
    "    enable_testing()",
  ];
  for (const [name, body, properties] of tests) {
    fs.writeFileSync(path.join(source, `${name}.cpp`), `int main() { ${body} }\n`);
    lines.push(`    add_executable(${name} ${name}.cpp)`);
    lines.push(`    add_test(NAME ${name} COMMAND ${name})`);
    if (properties) {
      lines.push(`    set_tests_properties(${name} PROPERTIES ${properties})`);
    }
  }
  lines.push(aggregateBlock(), "endif()", "");
  fs.writeFileSync(path.join(source, "CMakeLists.txt"), lines.join("\n"));
  return { root, source };
}

function run(checkout, extra = []) {
  const result = spawnSync(process.execPath, [script, "--root", checkout.root, "--source", checkout.source, ...extra], {
    encoding: "utf8",
    env: { ...process.env, ARCHIVIST_NO_HOMEBREW: "1", CMAKE_PREFIX_PATH: "", CXX: "" },
  });
  return { status: result.status, output: result.stdout + result.stderr };
}

describe("native-test", { skip: nativeTools }, () => {
  test("builds and runs every registered test", () => {
    const checkout = makeCheckout([["alpha-test", "return 0;"], ["beta-test", "return 0;"]]);
    const result = run(checkout);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /Native tests: 2 passed, 0 failed, 0 skipped \(of 2 registered\)/);
    assert.doesNotMatch(result.output, /Not Run/);
  });

  test("a failing test fails the command and is named", () => {
    const checkout = makeCheckout([["alpha-test", "return 0;"], ["broken-test", "return 3;"]]);
    const result = run(checkout);
    assert.notEqual(result.status, 0);
    assert.match(result.output, /1 passed, 1 failed/);
    assert.match(result.output, /failed: broken-test/);
  });

  test("skipped tests are counted and named", () => {
    const checkout = makeCheckout([["alpha-test", "return 0;"], ["optional-test", "return 77;", "SKIP_RETURN_CODE 77"]]);
    const result = run(checkout);
    assert.equal(result.status, 0, result.output);
    assert.match(result.output, /1 passed, 0 failed, 1 skipped/);
    assert.match(result.output, /skipped: optional-test/);
  });

  test("a test that does not compile fails the command", () => {
    const checkout = makeCheckout([["alpha-test", "return 0;"], ["syntax-test", "this is not C++"]]);
    const result = run(checkout);
    assert.notEqual(result.status, 0);
    assert.match(result.output, /building the test executables failed/);
  });

  test("no registered tests fails the command", () => {
    const checkout = makeCheckout([]);
    const result = run(checkout);
    assert.equal(result.status, 1);
    assert.match(result.output, /CTest lists no tests/);
  });

  test("a filter that matches nothing fails instead of passing silently", () => {
    const checkout = makeCheckout([["alpha-test", "return 0;"]]);
    const result = run(checkout, ["-R", "nothing-matches"]);
    assert.equal(result.status, 1);
    assert.match(result.output, /lists no tests .*matching nothing-matches/);
  });
});

describe("JUnit summary", () => {
  test("counts passed, failed and skipped cases", () => {
    const summary = summarizeJUnit(`
      <testsuite>
        <testcase name="a" status="run"/>
        <testcase name="b" status="fail"><failure message="Failed"/></testcase>
        <testcase name="c" status="notrun"><skipped message="Disabled"/></testcase>
        <testcase name="d" status="run"></testcase>
      </testsuite>`);
    assert.equal(summary.pass, 2);
    assert.deepEqual(summary.fail, ["b"]);
    assert.deepEqual(summary.skip, [{ name: "c", reason: "Disabled" }]);
  });
});
