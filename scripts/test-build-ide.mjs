// IDE build cache (scripts/build-ide.mjs) and the root clean command.
//
// Runs against a disposable fixture checkout with a fake IDE build, so it
// never touches this checkout's frontend/dist/ide or node_modules.
//
//   node --test scripts/test-build-ide.mjs
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, describe, test } from "node:test";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const buildScript = path.join(repoRoot, "scripts/build-ide.mjs");
const cachedMessage = "Archivist IDE shell is unchanged; using cached build.";

const temporaryRoots = [];
function makeTemporaryDirectory(label) {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), `archivist-${label}-`));
  temporaryRoots.push(directory);
  return directory;
}
after(() => {
  for (const directory of temporaryRoots) {
    fs.rmSync(directory, { recursive: true, force: true });
  }
});

function write(root, relativePath, content) {
  const file = path.join(root, relativePath);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, content);
}

// A stand-in for `vite build`: writes index.html, a chunk and two workers,
// and counts how many times it ran.
const fakeBuild = `
import fs from "node:fs";
import path from "node:path";
const out = path.join("frontend", "dist", "ide");
fs.rmSync(out, { recursive: true, force: true });
fs.mkdirSync(path.join(out, "assets"), { recursive: true });
fs.writeFileSync(path.join(out, "index.html"), "<html></html>\\n");
fs.writeFileSync(path.join(out, "assets", "index-abc.js"), "chunk\\n");
fs.writeFileSync(path.join(out, "assets", "editor.worker-abc.js"), "worker\\n");
fs.writeFileSync(path.join(out, "assets", "ts.worker-abc.js"), "ts worker\\n");
fs.appendFileSync("build-count.txt", "x");
if (process.env.FAKE_BUILD_FAIL) process.exit(2);
`;

function makeFixture() {
  const root = makeTemporaryDirectory("ide-fixture");
  write(root, "frontend/qml/App/Workbench/IdeHost/Web/IdeHost.ts", "export {};\n");
  write(root, "frontend/qml/App/Workbench/IdeHost/Web/vite.config.ts", "export default {};\n");
  write(root, "frontend/package.json", "{}\n");
  write(root, "package.json", "{}\n");
  write(root, "package-lock.json", '{"lockfileVersion":3}\n');
  write(root, "scripts/build-ide.mjs", fs.readFileSync(buildScript));
  write(root, "fake-build.mjs", fakeBuild);
  return root;
}

function runBuild(root, args = [], env = {}) {
  const result = spawnSync(
    process.execPath,
    [path.join(root, "scripts/build-ide.mjs"), "--root", root, ...args],
    {
      encoding: "utf8",
      env: {
        ...process.env,
        ARCHIVIST_IDE_BUILD_COMMAND: JSON.stringify([process.execPath, "fake-build.mjs"]),
        ...env,
      },
    },
  );
  return result;
}

function buildCount(root) {
  try {
    return fs.readFileSync(path.join(root, "build-count.txt"), "utf8").length;
  } catch {
    return 0;
  }
}

function assertRebuilt(root, before, reason) {
  const result = runBuild(root);
  assert.equal(result.status, 0, result.stderr);
  assert.equal(buildCount(root), before + 1, `expected a rebuild\n${result.stdout}`);
  if (reason) {
    assert.match(result.stdout, reason);
  }
}

describe("build-ide cache", () => {
  test("first build runs, then an unchanged checkout reuses it", () => {
    const root = makeFixture();
    assertRebuilt(root, 0, /no build inventory/);
    const manifest = JSON.parse(
      fs.readFileSync(path.join(root, "frontend/dist/ide/.archivist-build-manifest.json"), "utf8"),
    );
    assert.deepEqual(Object.keys(manifest.files).sort(), [
      "assets/editor.worker-abc.js",
      "assets/index-abc.js",
      "assets/ts.worker-abc.js",
      "index.html",
    ]);

    const cached = runBuild(root);
    assert.equal(cached.status, 0, cached.stderr);
    assert.match(cached.stdout, new RegExp(cachedMessage.replace(/[.;]/g, "\\$&")));
    assert.equal(buildCount(root), 1, "cache hit must not rebuild");
  });

  test("--force always rebuilds", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    const result = runBuild(root, ["--force"]);
    assert.equal(result.status, 0, result.stderr);
    assert.equal(buildCount(root), 2);
  });

  test("changing only the lockfile rebuilds", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    write(root, "package-lock.json", '{"lockfileVersion":3,"packages":{"node_modules/vite":{}}}\n');
    assertRebuilt(root, 1, /lockfile changed/);
  });

  test("deleting the lockfile rebuilds", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    fs.rmSync(path.join(root, "package-lock.json"));
    assertRebuilt(root, 1, /lockfile changed/);
  });

  test("changing the root package.json, frontend package.json or an IDE source rebuilds", () => {
    const root = makeFixture();
    let count = 0;
    assertRebuilt(root, count++);
    for (const file of [
      "package.json",
      "frontend/package.json",
      "frontend/qml/App/Workbench/IdeHost/Web/vite.config.ts",
    ]) {
      write(root, file, `{"changed":"${file}"}\n`);
      assertRebuilt(root, count++);
    }
  });

  test("a removed worker rebuilds", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    fs.rmSync(path.join(root, "frontend/dist/ide/assets/ts.worker-abc.js"));
    assertRebuilt(root, 1, /ts\.worker-abc\.js is missing/);
  });

  test("a modified or truncated chunk rebuilds", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    write(root, "frontend/dist/ide/assets/index-abc.js", "chunX\n");
    assertRebuilt(root, 1, /index-abc\.js changed/);
    write(root, "frontend/dist/ide/assets/editor.worker-abc.js", "");
    assertRebuilt(root, 2, /editor\.worker-abc\.js changed/);
  });

  test("a build from the old hash stamp is not reused", () => {
    const root = makeFixture();
    write(root, "frontend/dist/ide/index.html", "<html></html>\n");
    write(root, "frontend/dist/ide/.archivist-build-hash", "anything\n");
    assertRebuilt(root, 0, /no build inventory/);
    assert.equal(fs.existsSync(path.join(root, "frontend/dist/ide/.archivist-build-hash")), false);
  });

  test("a failed build fails and is not reused afterwards", () => {
    const root = makeFixture();
    assertRebuilt(root, 0);
    write(root, "frontend/package.json", '{"changed":true}\n');
    const failed = runBuild(root, [], { FAKE_BUILD_FAIL: "1" });
    assert.notEqual(failed.status, 0);
    assert.match(failed.stderr, /IDE build exited with code 2/);
    // The failed run wrote complete-looking output, but no inventory.
    assertRebuilt(root, 2, /no build inventory/);
  });
});

describe("npm run clean", () => {
  test("does not list any lockfile", () => {
    const pkg = JSON.parse(fs.readFileSync(path.join(repoRoot, "package.json"), "utf8"));
    assert.doesNotMatch(pkg.scripts.clean, /lock/i);
  });

  test("removes build output and dependencies but keeps package-lock.json", () => {
    const root = makeTemporaryDirectory("clean-fixture");
    const pkg = JSON.parse(fs.readFileSync(path.join(repoRoot, "package.json"), "utf8"));
    write(root, "package.json", JSON.stringify({ name: "clean-fixture", private: true, scripts: { clean: pkg.scripts.clean } }));
    const lockfile = '{"name":"clean-fixture","lockfileVersion":3}\n';
    write(root, "package-lock.json", lockfile);
    for (const directory of ["node_modules", "frontend/node_modules", "frontend/dist/ide", "build/qt-debug", "build/frontend-debug"]) {
      write(root, `${directory}/marker`, "x");
    }
    write(root, "build/frontend-test/marker", "kept");

    const binDirectory = path.join(repoRoot, "node_modules/.bin");
    const result = spawnSync("npm", ["run", "clean"], {
      cwd: root,
      encoding: "utf8",
      shell: process.platform === "win32",
      env: { ...process.env, PATH: `${binDirectory}${path.delimiter}${process.env.PATH}` },
    });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    assert.equal(fs.readFileSync(path.join(root, "package-lock.json"), "utf8"), lockfile);
    for (const directory of ["node_modules", "frontend/node_modules", "frontend/dist/ide", "build/qt-debug", "build/frontend-debug"]) {
      assert.equal(fs.existsSync(path.join(root, directory)), false, `${directory} removed`);
    }
  });
});
