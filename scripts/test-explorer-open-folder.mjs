// Opening a folder from Home, or from the sidebar, when no project is open.
// Runs ExplorerDock.qml's own functions against fake stores, so the test
// exercises the real flow: the dialog opens, the opened folder becomes a
// project named after it, and that folder opens once the project exists.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const dock = readFileSync(
  new URL("../frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml", import.meta.url),
  "utf8",
);

const names = [
  "openLibraryFolderDialog",
  "projectNameForLibrary",
  "handleLibraryCreated",
  "handleCollectionCreated",
  "activatePendingCreatedLibrary",
];

function harness({ selectedCollectionId = "", scopeLibraryIds = [] } = {}) {
  const events = [];
  const CollectionStore = {
    selectedCollectionId,
    mutating: false,
    includesLibrary: (id) => scopeLibraryIds.includes(id),
    createCollection: (...args) => events.push(["createCollection", ...args]),
    addLibraryToCollection: (...args) => events.push(["addLibraryToCollection", ...args]),
  };
  const LibraryStore = {
    creatingLibrary: false,
    selectLibraryAndScan: (id) => events.push(["selectLibraryAndScan", id]),
  };
  const state = {
    pendingCreatedLibraryId: "",
    pendingCreatedCollectionId: "",
    pendingProjectFromFolder: false,
    libraryFolderDialog: { open: () => events.push(["dialog"]) },
  };
  const code = names.map((name) => {
    const body = dock.match(new RegExp(`    function ${name}\\([^]*?\\n    \\}`))?.[0];
    assert.ok(body, `${name} is defined in ExplorerDock.qml`);
    return body;
  }).join("\n");
  const context = vm.createContext({ CollectionStore, LibraryStore, String, ...state });
  vm.runInContext(code, context);
  return { context, events, CollectionStore, scopeLibraryIds };
}

test("Open a folder with no project open still opens the folder dialog", () => {
  const { context, events } = harness();
  context.openLibraryFolderDialog();
  assert.deepEqual(events, [["dialog"]]);
  assert.equal(context.pendingProjectFromFolder, true);
});

test("the opened folder becomes a project named after it, and its files open", () => {
  const { context, events, CollectionStore, scopeLibraryIds } = harness();
  context.openLibraryFolderDialog();
  context.handleLibraryCreated({ id: "lib-1", name: "", rootPath: "/Users/someone/Notes/" });
  assert.deepEqual(JSON.parse(JSON.stringify(events.at(-1))), ["createCollection", "Notes", "", ["lib-1"], [], [], ""]);
  assert.equal(context.pendingProjectFromFolder, false);

  context.handleCollectionCreated({ id: "col-9", libraryIds: ["lib-1"] });
  CollectionStore.selectedCollectionId = "col-9";
  scopeLibraryIds.push("lib-1");
  assert.equal(context.activatePendingCreatedLibrary(), true);
  assert.deepEqual(events.at(-1), ["selectLibraryAndScan", "lib-1"]);
});

test("a project someone else creates meanwhile does not take the folder", () => {
  const { context } = harness();
  context.openLibraryFolderDialog();
  context.handleLibraryCreated({ id: "lib-1", name: "Notes" });
  context.handleCollectionCreated({ id: "other", libraryIds: [] });
  assert.equal(context.pendingCreatedCollectionId, "");
});

test("with a project open the folder is added to that project instead", () => {
  const { context, events } = harness({ selectedCollectionId: "col-1" });
  context.openLibraryFolderDialog();
  assert.equal(context.pendingProjectFromFolder, false);
  context.handleLibraryCreated({ id: "lib-2", name: "Docs" });
  assert.deepEqual(events.at(-1), ["addLibraryToCollection", "col-1", "lib-2"]);
});

test("Windows paths and unnamed folders still get a sensible project name", () => {
  const { context } = harness();
  assert.equal(context.projectNameForLibrary({ rootPath: "C:\\Users\\someone\\Work\\" }), "Work");
  assert.equal(context.projectNameForLibrary({ rootPath: "" }), "My project");
});

test("with no project open the sidebar explains itself instead of showing empty pickers", () => {
  const state = dock.slice(dock.indexOf("id: emptyState"), dock.indexOf("id: openFolderButton"));
  assert.match(state, /"No folder open"/);
  assert.doesNotMatch(dock, /Create or select a Collection first/);
  const filter = dock.slice(dock.indexOf("Layout.preferredHeight: 34"), dock.indexOf("id: libraryFilter"));
  assert.match(filter, /visible: !root\.noProjectOpen/);
});

test("with no project open, a Library left selected earlier does not hide Open a folder", () => {
  // The tree, Git line and readiness line follow browsingLibrary, which needs
  // an open project; the empty state with "Open a folder" shows otherwise.
  assert.match(dock, /readonly property bool browsingLibrary: !noProjectOpen\s*&& LibraryStore\.selectedLibraryId\.length > 0/);
  const list = dock.slice(dock.indexOf("id: libraryList"), dock.indexOf("model: visibleTree"));
  assert.match(list, /visible: root\.browsingLibrary/);
  const state = dock.slice(dock.indexOf("id: emptyState"), dock.indexOf("id: openFolderButton"));
  assert.match(state, /visible: visibleTree\.count === 0 \|\| !root\.browsingLibrary/);
  assert.doesNotMatch(dock, /visible: LibraryStore\.selectedLibraryId\.length > 0/);
});

test("project and Library pickers never show an entry that isn't selected", () => {
  // ComboBox jumps to its first entry when its model changes, and a Binding
  // on currentIndex doesn't undo that: the project picker showed a project
  // while none was open, and the add-Library button stayed hidden.
  const files = [
    "../frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml",
    "../frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/WorkspaceNavigator.qml",
    "../frontend/qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/CollectionMembershipCard.qml",
  ];
  for (const file of files) {
    const source = readFileSync(new URL(file, import.meta.url), "utf8");
    const bindings = source.split('property: "currentIndex"').length - 1;
    assert.ok(bindings > 0, `${file} binds a picker's currentIndex`);
    assert.equal(source.split("onCountChanged: syncCurrentIndex()").length - 1, bindings, `${file} re-syncs when the model changes`);
    assert.equal(source.split("onCurrentIndexChanged: Qt.callLater(syncCurrentIndex)").length - 1, bindings, `${file} undoes a drift`);
  }
});
