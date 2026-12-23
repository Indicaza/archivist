// Icon verification must be read-only, and regeneration must only replace
// the files it owns (scripts/vendor-icons.mjs, scripts/verify-vendored-icons).
//
// Runs against a disposable copy of frontend/qml/App/Icons in a temporary git
// repository with a synthetic Seti theme, so it never touches this checkout
// and needs no editor installed. The synthetic theme is not the pinned Seti
// version, so those runs pass --allow-unpinned-seti. When the pinned theme is
// available (npm run icons:fetch-seti, or ARCHIVIST_SETI_THEME_DIR), this
// checkout's tracked icons are verified too (read-only).
//
//   node --test scripts/test-vendor-icons.mjs
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { after, before, describe, test } from "node:test";
import { fileURLToPath } from "node:url";
import { bashCommand } from "./bash-command.mjs";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const vendorScript = path.join(repoRoot, "scripts/vendor-icons.mjs");
const fetchScript = path.join(repoRoot, "scripts/fetch-seti-theme.mjs");
const setiPin = JSON.parse(fs.readFileSync(path.join(repoRoot, "scripts/icon-inputs.json"), "utf8")).seti;
const fetchedSeti = path.join(repoRoot, "build/icon-inputs", `seti-${setiPin.tag}`);
const verifyScript = path.join(repoRoot, "scripts/verify-vendored-icons");
const iconsRelative = "frontend/qml/App/Icons";
const assets = `${iconsRelative}/Assets`;
const generatedSvg = `${assets}/ui/normal/search.svg`;
const handDrawnSvg = `${assets}/ui/normal/send.svg`;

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

function git(cwd, ...args) {
  const result = spawnSync("git", args, { cwd, encoding: "utf8" });
  assert.equal(result.status, 0, `git ${args.join(" ")}: ${result.stderr}`);
  return result.stdout;
}

// Builds an uncompressed WOFF 1 file from the tracked TTF, so the fixture
// exercises the same conversion as a real Seti font.
function ttfToWoff(ttf) {
  const numTables = ttf.readUInt16BE(4);
  const align = (value) => (value + 3) & ~3;
  const tables = [];
  let totalSfntSize = 12 + numTables * 16;
  for (let index = 0; index < numTables; index += 1) {
    const record = 12 + index * 16;
    const offset = ttf.readUInt32BE(record + 8);
    const length = ttf.readUInt32BE(record + 12);
    tables.push({
      tag: ttf.toString("ascii", record, record + 4),
      checksum: ttf.readUInt32BE(record + 4),
      data: ttf.subarray(offset, offset + length),
    });
    totalSfntSize += align(length);
  }

  const directoryEnd = 44 + numTables * 20;
  let dataOffset = directoryEnd;
  const records = tables.map((table) => {
    const record = { ...table, offset: dataOffset };
    dataOffset = align(dataOffset + table.data.length);
    return record;
  });
  const woff = Buffer.alloc(dataOffset);
  woff.write("wOFF", 0, "ascii");
  woff.writeUInt32BE(ttf.readUInt32BE(0), 4);
  woff.writeUInt32BE(dataOffset, 8);
  woff.writeUInt16BE(numTables, 12);
  woff.writeUInt32BE(totalSfntSize, 16);
  records.forEach((record, index) => {
    const at = 44 + index * 20;
    woff.write(record.tag, at, "ascii");
    woff.writeUInt32BE(record.offset, at + 4);
    woff.writeUInt32BE(record.data.length, at + 8);
    woff.writeUInt32BE(record.data.length, at + 12);
    woff.writeUInt32BE(record.checksum, at + 16);
    record.data.copy(woff, record.offset);
  });
  return woff;
}

function makeSetiTheme({ font, theme } = {}) {
  const directory = makeTemporaryDirectory("seti");
  fs.writeFileSync(
    path.join(directory, "seti.woff"),
    font ?? ttfToWoff(fs.readFileSync(path.join(repoRoot, assets, "fonts/seti.ttf"))),
  );
  fs.writeFileSync(
    path.join(directory, "vs-seti-icon-theme.json"),
    theme ?? JSON.stringify({
      file: "_default",
      iconDefinitions: {
        _default: { fontCharacter: "\\E001", fontColor: "#cccccc" },
        _python: { fontCharacter: "\\E02A", fontColor: "#519aba" },
      },
      fileExtensions: { py: "_python" },
    }),
  );
  return directory;
}

function runVendor(root, setiDirectory, args, extraEnv = {}, { pinned = false } = {}) {
  const pinArgs = pinned ? [] : ["--allow-unpinned-seti"];
  return spawnSync(process.execPath, [vendorScript, "--root", root, ...pinArgs, ...args], {
    encoding: "utf8",
    env: { ...process.env, ARCHIVIST_SETI_THEME_DIR: setiDirectory, ...extraEnv },
  });
}

function snapshot(root) {
  const files = {};
  const walk = (relative) => {
    for (const entry of fs.readdirSync(path.join(root, relative), { withFileTypes: true })) {
      const child = path.posix.join(relative, entry.name);
      if (entry.isDirectory()) {
        walk(child);
      } else {
        files[child] = crypto.createHash("sha256")
          .update(fs.readFileSync(path.join(root, child)))
          .digest("hex");
      }
    }
  };
  walk(iconsRelative);
  return files;
}

function assertFailedWithoutChanges(result, root, expectedSnapshot, pattern) {
  assert.notEqual(result.status, 0, `expected failure\n${result.stdout}${result.stderr}`);
  if (pattern) {
    assert.match(result.stderr, pattern);
  }
  assert.deepEqual(snapshot(root), expectedSnapshot, "icon files changed");
}

// A committed fixture whose tracked icons match the synthetic Seti theme.
let goodSeti;
function makeFixture() {
  const root = makeTemporaryDirectory("icons-fixture");
  fs.cpSync(path.join(repoRoot, iconsRelative), path.join(root, iconsRelative), { recursive: true });
  git(root, "init", "-q");
  git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "add", ".");
  git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qm", "base");
  const written = runVendor(root, goodSeti, ["--write"]);
  assert.equal(written.status, 0, written.stderr);
  git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "add", "-A");
  git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qm", "synthetic seti", "--allow-empty");
  return root;
}

before(() => {
  goodSeti = makeSetiTheme();
});

describe("vendor-icons --check", () => {
  test("matching inputs pass without changes", () => {
    const root = makeFixture();
    const expected = snapshot(root);
    const result = runVendor(root, goodSeti, ["--check"]);
    assert.equal(result.status, 0, result.stderr);
    assert.match(result.stdout, /match the generator/);
    assert.deepEqual(snapshot(root), expected);
    // The default mode is the read-only check.
    assert.equal(runVendor(root, goodSeti, []).status, 0);
  });

  test("missing Seti fails without changes", () => {
    const root = makeFixture();
    const expected = snapshot(root);
    const empty = makeTemporaryDirectory("no-seti");
    for (const mode of ["--check", "--write"]) {
      assertFailedWithoutChanges(runVendor(root, empty, [mode]), root, expected, /does not contain seti\.woff/);
    }
  });

  test("invalid theme JSON, font or icon directory fails without changes", () => {
    const root = makeFixture();
    const expected = snapshot(root);
    const badTheme = makeSetiTheme({ theme: "{ not json" });
    const badFont = makeSetiTheme({ font: Buffer.from("not a woff font") });
    const noDefinitions = makeSetiTheme({ theme: "{}" });
    for (const mode of ["--check", "--write"]) {
      assertFailedWithoutChanges(runVendor(root, badTheme, [mode]), root, expected, /not valid JSON/);
      assertFailedWithoutChanges(runVendor(root, badFont, [mode]), root, expected, /Seti font .* is invalid/);
      assertFailedWithoutChanges(runVendor(root, noDefinitions, [mode]), root, expected, /no iconDefinitions/);
    }
    const missingRoot = path.join(root, "does-not-exist");
    assert.notEqual(runVendor(missingRoot, goodSeti, ["--check"]).status, 0);
    assert.notEqual(runVendor(root, goodSeti, ["--bogus"]).status, 0);
  });

  test("tracked drift fails and is not overwritten", () => {
    const root = makeFixture();
    fs.writeFileSync(path.join(root, generatedSvg), "<svg>edited and committed</svg>\n");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qam", "drift");
    const expected = snapshot(root);
    assertFailedWithoutChanges(runVendor(root, goodSeti, ["--check"]), root, expected, /ui\/normal\/search\.svg/);
  });

  test("deleted, stale and unregistered files fail without changes", () => {
    const root = makeFixture();
    fs.rmSync(path.join(root, assets, "fonts/seti.ttf"));
    const manifestPath = path.join(root, assets, "manifest.json");
    const manifest = JSON.parse(fs.readFileSync(manifestPath, "utf8"));
    manifest.ui["retired-icon"] = "streamline-flex:file";
    fs.writeFileSync(manifestPath, `${JSON.stringify(manifest, null, 2)}\n`);
    fs.writeFileSync(path.join(root, assets, "ui/normal/retired-icon.svg"), "<svg/>\n");
    fs.writeFileSync(path.join(root, assets, "ui/normal/my-new-drawing.svg"), "<svg/>\n");
    const expected = snapshot(root);
    const result = runVendor(root, goodSeti, ["--check"]);
    assertFailedWithoutChanges(result, root, expected);
    assert.match(result.stderr, /Missing generated files[\s\S]*fonts\/seti\.ttf/);
    assert.match(result.stderr, /No longer generated[\s\S]*retired-icon\.svg/);
    assert.match(result.stderr, /not registered as hand-drawn[\s\S]*my-new-drawing\.svg/);
  });

  test("a Seti theme that differs from the pin fails without changes", () => {
    const root = makeFixture();
    const expected = snapshot(root);
    for (const mode of ["--check", "--write"]) {
      const result = runVendor(root, goodSeti, [mode], {}, { pinned: true });
      assertFailedWithoutChanges(result, root, expected, /not the pinned version[\s\S]*seti\.woff: SHA-256/);
      assert.match(result.stderr, /npm run icons:fetch-seti/);
    }
  });

  test("missing hand-drawn icons fail without changes", () => {
    const root = makeFixture();
    fs.rmSync(path.join(root, handDrawnSvg));
    const expected = snapshot(root);
    for (const mode of ["--check", "--write"]) {
      assertFailedWithoutChanges(runVendor(root, goodSeti, [mode]), root, expected, /Hand-drawn icons are missing/);
    }
  });
});

describe("vendor-icons --write", () => {
  test("refuses to overwrite uncommitted user edits", () => {
    const root = makeFixture();
    fs.writeFileSync(path.join(root, generatedSvg), "<svg>work in progress</svg>\n");
    fs.writeFileSync(path.join(root, handDrawnSvg), "<svg>hand-drawn edit</svg>\n");
    const expected = snapshot(root);
    assertFailedWithoutChanges(runVendor(root, goodSeti, ["--check"]), root, expected, /search\.svg/);
    assertFailedWithoutChanges(runVendor(root, goodSeti, ["--write"]), root, expected, /uncommitted changes/);

    const forced = runVendor(root, goodSeti, ["--write", "--force"]);
    assert.equal(forced.status, 0, forced.stderr);
    const afterForce = snapshot(root);
    assert.notEqual(afterForce[generatedSvg], expected[generatedSvg], "generated file was regenerated");
    assert.equal(afterForce[handDrawnSvg], expected[handDrawnSvg], "hand-drawn edit was preserved");
  });

  test("restores generated and stale files, keeps unregistered files", () => {
    const root = makeFixture();
    const clean = snapshot(root);
    fs.rmSync(path.join(root, assets, "fonts/seti.ttf"));
    const manifestPath = path.join(root, assets, "manifest.json");
    const manifest = JSON.parse(fs.readFileSync(manifestPath, "utf8"));
    manifest.ui["retired-icon"] = "streamline-flex:file";
    fs.writeFileSync(manifestPath, `${JSON.stringify(manifest, null, 2)}\n`);
    fs.writeFileSync(path.join(root, assets, "ui/normal/retired-icon.svg"), "<svg/>\n");
    fs.writeFileSync(path.join(root, assets, "ui/normal/my-new-drawing.svg"), "<svg/>\n");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "add", "-A");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qm", "changes");

    const result = runVendor(root, goodSeti, ["--write"]);
    assert.equal(result.status, 0, result.stderr);
    const restored = snapshot(root);
    assert.equal(restored[`${assets}/fonts/seti.ttf`], clean[`${assets}/fonts/seti.ttf`]);
    assert.equal(restored[`${assets}/ui/normal/retired-icon.svg`], undefined);
    assert.ok(restored[`${assets}/ui/normal/my-new-drawing.svg`], "unregistered file kept");
    // Hand-drawn icons survive regeneration (the old cleanOutput deleted them).
    assert.equal(restored[handDrawnSvg], clean[handDrawnSvg]);
  });

  test("failure halfway through generation or publication changes nothing", () => {
    const root = makeFixture();
    fs.writeFileSync(path.join(root, generatedSvg), "<svg>committed drift</svg>\n");
    fs.rmSync(path.join(root, assets, "fonts/seti.ttf"));
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "add", "-A");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qm", "drift");
    const expected = snapshot(root);
    for (const fault of ["generate", "publish:0", "publish:1"]) {
      const result = runVendor(root, goodSeti, ["--write"], { ARCHIVIST_VENDOR_ICONS_FAULT: fault });
      assertFailedWithoutChanges(result, root, expected, /Injected vendor-icons fault/);
      const leftovers = git(root, "status", "--porcelain", "--untracked-files=all");
      assert.equal(leftovers, "", `temporary files left behind:\n${leftovers}`);
    }
  });
});

describe("verify-vendored-icons", () => {
  function makeVerifyFixture(generatorSource) {
    const root = makeTemporaryDirectory("verify-fixture");
    fs.mkdirSync(path.join(root, "scripts"));
    fs.mkdirSync(path.join(root, iconsRelative), { recursive: true });
    fs.copyFileSync(verifyScript, path.join(root, "scripts/verify-vendored-icons"));
    fs.writeFileSync(path.join(root, "scripts/vendor-icons.mjs"), generatorSource);
    fs.writeFileSync(path.join(root, iconsRelative, "icon.svg"), "<svg/>\n");
    git(root, "init", "-q");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "add", ".");
    git(root, "-c", "user.email=test@example.invalid", "-c", "user.name=test", "commit", "-qm", "base");
    return root;
  }
  const runVerify = (root) => spawnSync(bashCommand(), [path.join(root, "scripts/verify-vendored-icons")], {
    cwd: root,
    encoding: "utf8",
  });

  test("a failed generator fails even when snapshots match", () => {
    const root = makeVerifyFixture("process.exit(3);\n");
    const result = runVerify(root);
    assert.equal(result.status, 3, result.stdout + result.stderr);
    assert.match(result.stdout, /Icon verification failed \(exit 3\)/);
  });

  test("a generator that changes files fails even when it exits zero", () => {
    const root = makeVerifyFixture(
      `import fs from "node:fs";\nfs.writeFileSync("${iconsRelative}/icon.svg", "<svg>changed</svg>\\n");\n`,
    );
    const result = runVerify(root);
    assert.notEqual(result.status, 0);
    assert.match(result.stdout, /changed the working tree/);
  });

  test("a passing read-only generator passes", () => {
    const root = makeVerifyFixture("process.exit(0);\n");
    assert.equal(runVerify(root).status, 0);
  });
});

describe("fetch-seti-theme", () => {
  test("a checksum mismatch or missing file writes nothing", async () => {
    // spawnSync blocks this process, so the server runs in another process.
    const directory = path.join(makeTemporaryDirectory("seti-fetch"), "seti");
    const serverScript = path.join(makeTemporaryDirectory("seti-server"), "server.mjs");
    fs.writeFileSync(serverScript, `
      import http from "node:http";
      const server = http.createServer((request, response) => {
        if (request.url.endsWith("/seti.woff")) { response.end("tampered font"); return; }
        response.writeHead(404); response.end();
      });
      server.listen(0, "127.0.0.1", () => process.stdout.write(String(server.address().port) + "\\n"));
    `);
    const server = spawn(process.execPath, [serverScript], { stdio: ["ignore", "pipe", "inherit"] });
    try {
      const port = await new Promise((resolve, reject) => {
        server.stdout.once("data", (data) => resolve(String(data).trim()));
        server.once("exit", (code) => reject(new Error(`test server exited with ${code}`)));
      });
      const result = spawnSync(process.execPath, [fetchScript, "--dir", directory], {
        encoding: "utf8",
        env: { ...process.env, ARCHIVIST_SETI_BASE_URL: `http://127.0.0.1:${port}/icons` },
      });
      assert.notEqual(result.status, 0);
      assert.match(result.stderr, /seti\.woff .* has SHA-256 [0-9a-f]{64}, expected/);
      assert.equal(fs.existsSync(directory), false, "nothing written");
    } finally {
      server.kill();
    }
  });
});

describe("this checkout", () => {
  const configured = process.env.ARCHIVIST_SETI_THEME_DIR ?? "";
  const available = configured.length > 0 || fs.existsSync(path.join(fetchedSeti, "seti.woff"));
  const skip = available ? false : "pinned Seti theme not available (run npm run icons:fetch-seti)";

  test("tracked icons match the pinned Seti theme without changes", { skip }, () => {
    const expected = snapshot(repoRoot);
    const result = spawnSync(process.execPath, [vendorScript, "--check"], { encoding: "utf8" });
    assert.equal(result.status, 0, result.stdout + result.stderr);
    assert.deepEqual(snapshot(repoRoot), expected);
  });

  test("a modified tracked asset fails the check and is not overwritten", { skip }, () => {
    // Same check against a copy, so this checkout is never modified.
    const root = makeTemporaryDirectory("checkout-copy");
    fs.cpSync(path.join(repoRoot, iconsRelative), path.join(root, iconsRelative), { recursive: true });
    fs.appendFileSync(path.join(root, generatedSvg), "<!-- modified -->\n");
    const expected = snapshot(root);
    const result = spawnSync(process.execPath, [vendorScript, "--root", root, "--check"], { encoding: "utf8" });
    assertFailedWithoutChanges(result, root, expected, /ui\/normal\/search\.svg/);
  });
});
