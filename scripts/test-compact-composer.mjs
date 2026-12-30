// The workspace's chat composer follows Home's rule for new conversations:
// with no project open a conversation starts with no folder. Evaluates the
// composer's own blockedReason binding and send() against fake stores.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import test from "node:test";
import vm from "node:vm";

const composer = readFileSync(
  new URL("../frontend/qml/App/Workbench/CompactChat/CompactChatComposer.qml", import.meta.url),
  "utf8",
);

function blockedReason({ hasChat = false, aiReady = true, projectOpen = false, libraryId = "" }) {
  const body = composer.match(/readonly property string blockedReason: (\{[^]*?\n    \})/)?.[1];
  assert.ok(body, "blockedReason is a binding block");
  return vm.runInNewContext(`(function () ${body})()`, { hasChat, aiReady, projectOpen, libraryId });
}

test("with no project open a new conversation starts without a folder", () => {
  assert.equal(blockedReason({}), "");
});

test("an open project does not require a folder or silently select one", () => {
  assert.equal(blockedReason({ projectOpen: true }), "");
  assert.match(composer, /property string libraryId: ""/);
  assert.doesNotMatch(composer, /LibraryStore.selectedLibraryId/);
  assert.equal(blockedReason({ projectOpen: true, libraryId: "lib-1" }), "");
});

test("without AI the draft is kept and nothing is sent", () => {
  assert.match(blockedReason({ aiReady: false }), /Connect AI to send/);
  const started = [];
  const send = composer.match(/    function send\(text, files\) \{[^]*?\n    \}/)[0];
  const context = vm.createContext({
    targetPending: false, hasChat: false, libraryId: "", agentId: "", starting: false,
    blockedReason: blockedReason({ aiReady: false }),
    ChatStore: { responding: false, mutating: false, assigningAgent: false, startChat: (...a) => started.push(a) },
  });
  vm.runInContext(send + "\nsend('hello', ['file:///one.txt'])", context);
  assert.deepEqual(started, []);
});

test("a folderless conversation is started with an empty folder id", () => {
  const started = [];
  const send = composer.match(/    function send\(text, files\) \{[^]*?\n    \}/)[0];
  const context = vm.createContext({
    targetPending: false, hasChat: false, libraryId: "", agentId: "agent-1", starting: false,
    blockedReason: "", root: {},
    ChatStore: { responding: false, mutating: false, assigningAgent: false, startChat: (...a) => started.push(a) },
  });
  vm.runInContext(send + "\nsend('hello', ['file:///one.txt'])", context);
  assert.deepEqual(JSON.parse(JSON.stringify(started)), [["", "agent-1", "hello", ["file:///one.txt"]]]);
});

const home = readFileSync(
  new URL("../frontend/qml/App/Workbench/Home/HomeComposer.qml", import.meta.url),
  "utf8",
);

test("only an exact, unique Library name opens the attachment review", () => {
  const manage = home.match(/    function manage\(text\) \{[^]*?\n    \}/)[0];
  const proposed = [];
  const context = vm.createContext({
    libraries: [{ id: "1", name: "Thresh lore" }, { id: "2", name: "Thresh lore" }],
    choose: (item) => proposed.push(item.id),
    notice: "",
  });
  vm.runInContext(manage, context);
  assert.equal(context.manage("Bring in my Thresh lore library."), true);
  assert.deepEqual(proposed, []);
  assert.match(context.notice, /unique/);
  context.libraries.pop();
  assert.equal(context.manage("@library:Thresh lore"), true);
  assert.deepEqual(proposed, ["1"]);
  assert.equal(context.manage("Explain why I might attach my Thresh lore library."), false);
});

test("project movement waits for approval and never links a Library", () => {
  const manage = home.match(/    function manage\(text\) \{[^]*?\n    \}/)[0];
  const updates = [];
  let approve;
  const context = vm.createContext({
    hatChatId: "chat",
    root: { hatChatId: "chat" },
    field: { clear() {} },
    CollectionStore: { collections: [{ id: "project", name: "Archivist", libraryIds: ["private"] }] },
    ChatStore: { updateChat: (...args) => updates.push(args) },
    propose: (_title, _detail, action) => { approve = action; },
  });
  vm.runInContext(manage, context);
  assert.equal(context.manage("Save this conversation under Archivist."), true);
  assert.deepEqual(updates, []);
  approve();
  assert.deepEqual(JSON.parse(JSON.stringify(updates)), [["chat", { projectId: "project" }]]);
});
