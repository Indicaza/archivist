// Which CI jobs a change gets (scripts/ci-scope.mjs).
//
//   node --test scripts/test-ci-scope.mjs
import assert from "node:assert/strict";
import { test } from "node:test";
import { classify } from "./ci-scope.mjs";

const pr = (files, contents = {}, labels = []) => classify({
  event: "pull_request",
  labels,
  files,
  contents: (file) => contents[file] ?? "",
});

test("documentation-only pull requests skip native and cross-platform jobs", () => {
  const decision = pr(["docs/development.md", "README.md", "scripts/test-readme.mjs"]);
  assert.equal(decision.native, false);
  assert.equal(decision.cross_platform, false);
  assert.equal(decision.platform_sensitive, false);
});

test("ordinary C++ and QML changes build natively on Ubuntu only", () => {
  const decision = pr(["frontend/src/Core/Domains/Agents/agent_repository.cpp", "frontend/qml/App/Home/Home.qml"]);
  assert.equal(decision.native, true);
  assert.equal(decision.cross_platform, false);
});

test("an unknown file always gets the native build", () => {
  assert.equal(pr(["assets/new-thing.bin"]).native, true);
});

test("platform-sensitive changes are flagged but never start hosted macOS or Windows jobs", () => {
  for (const file of [
    "frontend/src/App/Services/ui_lab_mac.mm",
    "frontend/src/Core/Domains/Ide/terminal_process_windows.cpp",
    "frontend/src/Core/Database/Migrations/0028_new.sql",
    "frontend/src/Core/Domains/Orchestration/agent_permissions.cpp",
    "frontend/src/Core/Support/secret_store.cpp",
    "frontend/CMakeLists.txt",
    ".github/workflows/ci.yml",
    "packaging/macos/Archivist.entitlements",
    "scripts/native-test.mjs",
    "package-lock.json",
  ]) {
    const decision = pr([file]);
    assert.equal(decision.platform_sensitive, true, file);
    assert.equal(decision.cross_platform, false, file);
    assert.equal(decision.native, true, file);
  }
});

test("a file that branches on the operating system is platform-sensitive", () => {
  const file = "frontend/src/Core/Domains/Libraries/library_store_x.cpp";
  assert.equal(pr([file], { [file]: "#ifdef Q_OS_WIN\n#endif\n" }).platform_sensitive, true);
  assert.equal(pr([file], { [file]: "int x = 1;\n" }).platform_sensitive, false);
  const script = "scripts/launch-thing.mjs";
  assert.equal(pr([script], { [script]: "if (process.platform === 'win32') {}" }).platform_sensitive, true);
});

test("only a manual run starts macOS and Windows; labels, pushes and schedules stay on Ubuntu", () => {
  const labelled = pr(["README.md"], {}, ["full-ci"]);
  assert.deepEqual([labelled.native, labelled.cross_platform], [true, false]);
  for (const event of ["push", "schedule"]) {
    const decision = classify({ event, files: [] });
    assert.equal(decision.native, true, event);
    assert.equal(decision.cross_platform, false, event);
  }
  const manual = classify({ event: "workflow_dispatch", files: [] });
  assert.deepEqual([manual.native, manual.cross_platform], [true, true]);
});
