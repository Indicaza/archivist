// The Explorer's file tree (M1 10b): frontend/qml/App/Workbench/WorkbenchShell/
// ExplorerDock/ExplorerTree/ExplorerTree.js, run under Node.
//
// Each fixture in scripts/fixtures/explorer-tree/<name>.json is a Library
// catalog plus Git status and a list of views (expanded folders, filter,
// selection). <name>.expected.json holds the rows ExplorerDock.qml showed for
// each view before the logic moved out of it, so a change in what users see
// fails here. When a change is deliberate, run with --update and review the
// diff of the expected file.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const treePath = path.join(root, "frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerTree/ExplorerTree.js");
const identityPath = path.join(root, "frontend/qml/App/Files/FileIdentity.js");
const fixtureDir = path.join(root, "scripts/fixtures/explorer-tree");
const update = process.argv.includes("--update");

function loadLibrary(file) {
  const context = vm.createContext({});
  vm.runInContext(fs.readFileSync(file, "utf8").replace(/^\s*\.pragma library\s*$/m, ""), context, { filename: file });
  return context;
}

const Tree = loadLibrary(treePath);
const FileIdentity = loadLibrary(identityPath);
const iconIdFor = (options) => FileIdentity.iconIdFor(options);
const plain = (value) => JSON.parse(JSON.stringify(value));

// What ExplorerDock does on a rebuild: build, keep the expanded folders that
// still exist, carry the selection over, then lay out the rows.
function rebuild(source, view, previous = {}) {
  const tree = Tree.buildNodes(source, iconIdFor);
  const requested = { ...(previous.expanded ?? {}) };
  if (view.expandAll) {
    for (const node of tree.nodes) if (node.folder) requested[node.id] = true;
  }
  for (const id of view.expanded ?? []) requested[id] = true;
  const expanded = Tree.keptExpanded(requested, tree.folderIds);
  const selection = Tree.selectionAfterRebuild(tree.nodes, view.selectedNodeId ?? previous.selectedNodeId ?? "");
  const rows = Tree.visibleRows(tree, {
    expanded,
    query: view.query ?? "",
    selectedNodeId: selection.nodeId,
    activeFileId: view.activeFileId ?? "",
  });
  return {
    tree,
    state: { expanded, selectedNodeId: selection.nodeId },
    result: plain({
      rows,
      selectedNodeId: selection.nodeId,
      selectedNodePath: selection.path,
      expanded: Object.keys(expanded).sort(),
    }),
  };
}

// 1. The fixtures still yield the rows the view showed before.
const fixtures = fs.readdirSync(fixtureDir).filter((name) => name.endsWith(".json") && !name.endsWith(".expected.json"));
assert.ok(fixtures.length >= 2, "explorer tree fixtures are missing");
for (const name of fixtures) {
  const fixture = JSON.parse(fs.readFileSync(path.join(fixtureDir, name), "utf8"));
  const expectedPath = path.join(fixtureDir, name.replace(/\.json$/, ".expected.json"));
  const actual = Object.fromEntries(fixture.views.map((view) => [view.name, rebuild(fixture.source, view).result]));
  if (update) {
    fs.writeFileSync(expectedPath, JSON.stringify(actual, null, 1) + "\n");
    continue;
  }
  const expected = JSON.parse(fs.readFileSync(expectedPath, "utf8"));
  assert.deepEqual(Object.keys(actual), Object.keys(expected), `${name}: views and expected results differ`);
  for (const view of fixture.views) {
    assert.deepEqual(actual[view.name], expected[view.name], `${name}: "${view.name}" shows different rows`);
  }
}

// 2. Rebuilds keep the selection and expansion that still make sense.
const files = (paths) => paths.map(([id, relativePath, status = "available"]) => ({
  id, name: relativePath.split("/").pop(), relativePath, extension: path.extname(relativePath), status,
}));
const first = rebuild(
  { files: files([[1, "src/a.cpp"], [2, "src/b.cpp"], [3, "docs/guide.md"]]) },
  { expanded: ["folder:src", "folder:docs"], selectedNodeId: "file:2" },
);
assert.equal(first.result.selectedNodePath, "src/b.cpp");

// The selected file moves to another folder: still selected, at its new path.
const moved = rebuild(
  { files: files([[1, "src/a.cpp"], [2, "lib/b.cpp"], [3, "docs/guide.md"]]) },
  {},
  first.state,
);
assert.equal(moved.result.selectedNodeId, "file:2");
assert.equal(moved.result.selectedNodePath, "lib/b.cpp");
// docs stays open; lib is new and closed, so the selected row isn't visible
// until the view reveals it (that stays in ExplorerDock).
assert.deepEqual(moved.result.expanded, ["folder:docs", "folder:src"]);
assert.equal(moved.result.rows.some((row) => row.itemSelected), false);

// A rescan reports the file missing: it stays, muted, still selected.
const missing = rebuild(
  { files: files([[1, "src/a.cpp"], [2, "src/b.cpp", "missing"], [3, "docs/guide.md"]]) },
  {},
  first.state,
);
const missingRow = missing.result.rows.find((row) => row.nodeId === "file:2");
assert.deepEqual(
  [missingRow.itemSelected, missingRow.itemMuted, missingRow.itemWarning],
  [true, true, true],
);

// The file is deleted and its folder empties: the selection and the stale
// expanded folder both go.
const deleted = rebuild({ files: files([[3, "docs/guide.md"]]) }, {}, first.state);
assert.equal(deleted.result.selectedNodeId, "");
assert.equal(deleted.result.selectedNodePath, "");
assert.deepEqual(deleted.result.expanded, ["folder:docs"]);

// A filter shows the path to each match, expanded, without changing the
// stored expansion.
const filtered = rebuild(
  { files: files([[1, "a/b/c/needle.txt"], [2, "a/other.txt"]]) },
  { query: "needle" },
);
assert.deepEqual(
  filtered.result.rows.map((row) => `${row.itemDepth}:${row.itemTitle}`),
  ["0:a", "1:b", "2:c", "3:needle.txt"],
);
assert.deepEqual(filtered.result.expanded, []);

// 3. The view uses the library instead of carrying its own copy.
const dock = fs.readFileSync(path.join(root, "frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml"), "utf8");
assert.match(dock, /import "ExplorerTree\/ExplorerTree\.js" as ExplorerTree/);
assert.ok(dock.includes("function rebuildNodesFromFiles"), "ExplorerDock keeps rebuildNodesFromFiles as the rebuild entry point");
for (const call of ["ExplorerTree.buildNodes(", "ExplorerTree.visibleRows(", "ExplorerTree.selectionAfterRebuild("]) {
  assert.ok(dock.includes(call), `ExplorerDock should call ${call}`);
}
for (const gone of ["function placeholderGlyphForFile", "function dominantFolderStatus", "function appendVisibleChildren", "function subtreeMatches", "function aggregateFolderStatus"]) {
  assert.ok(!dock.includes(gone), `${gone} belongs in ExplorerTree.js, not ExplorerDock.qml`);
}
const cmake = fs.readFileSync(path.join(root, "frontend/CMakeLists.txt"), "utf8");
assert.match(cmake, /qml\/App\/Workbench\/WorkbenchShell\/ExplorerDock\/ExplorerTree\/ExplorerTree\.js/);

console.log(update ? "Explorer tree expectations updated." : `Explorer tree OK (${fixtures.length} fixtures).`);
