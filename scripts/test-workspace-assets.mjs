// Every file under Workbench/Workspace/ must have a row in
// docs/legacy-workspace.md saying who uses it (M1 8f), and every row must
// name a file that exists.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const workspaceDir = path.join(root, "frontend/qml/App/Workbench/Workspace");
const doc = fs.readFileSync(path.join(root, "docs/legacy-workspace.md"), "utf8");

function filesUnder(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const full = path.join(dir, entry.name);
    return entry.isDirectory() ? filesUnder(full) : [full];
  });
}

const onDisk = filesUnder(workspaceDir)
  .map((file) => path.relative(workspaceDir, file).split(path.sep).join("/"))
  .filter((file) => /\.(qml|js)$/.test(file))
  .sort();

const rows = [...doc.matchAll(/^\| `([^`]+\.(?:qml|js))` \| ([^|]+) \| ([^|]+) \|$/gm)].map((match) => ({
  file: match[1],
  usedBy: match[2].trim(),
  defaultApp: match[3].trim(),
}));
const listed = rows.map((row) => row.file).sort();

assert.deepEqual(
  onDisk.filter((file) => !listed.includes(file)),
  [],
  "Add a row to docs/legacy-workspace.md for each new file under Workbench/Workspace/.",
);
assert.deepEqual(
  listed.filter((file) => !onDisk.includes(file)),
  [],
  "docs/legacy-workspace.md lists a file that no longer exists.",
);
for (const row of rows) {
  assert.ok(row.usedBy.length > 0, `${row.file} needs a consumer`);
  assert.match(row.defaultApp, /^(yes|no, legacy only)$/, `${row.file}: say whether the default app uses it`);
}

// The legacy-only rows must really be legacy-only: the dock must not import them.
const dock = fs.readFileSync(path.join(root, "frontend/qml/App/Workbench/Dock/DockWorkspace.qml"), "utf8");
assert.doesNotMatch(dock, /^\s*Workspace \{/m, "DockWorkspace must not host the full-window Workspace");
assert.doesNotMatch(dock, /import "\.\.\/Workspace"\s*$/m, "DockWorkspace imports only ChatSurface from Workspace/");

console.log(`Workspace assets test: PASS (${rows.length} files, ${rows.filter((r) => r.defaultApp !== "yes").length} legacy only)`);
