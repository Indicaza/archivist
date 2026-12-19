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

test("inside a project a new conversation waits for a folder", () => {
  assert.match(blockedReason({ projectOpen: true }), /Choose a folder in the sidebar/);
  assert.equal(blockedReason({ projectOpen: true, libraryId: "lib-1" }), "");
});

test("without AI the draft is kept and nothing is sent", () => {
  assert.match(blockedReason({ aiReady: false }), /Connect AI to send/);
  const started = [];
  const send = composer.match(/    function send\(text\) \{[^]*?\n    \}/)[0];
  const context = vm.createContext({
    targetPending: false, hasChat: false, libraryId: "", agentId: "", starting: false,
    blockedReason: blockedReason({ aiReady: false }),
    ChatStore: { responding: false, mutating: false, assigningAgent: false, startChat: (...a) => started.push(a) },
  });
  vm.runInContext(send + "\nsend('hello')", context);
  assert.deepEqual(started, []);
});

test("a folderless conversation is started with an empty folder id", () => {
  const started = [];
  const send = composer.match(/    function send\(text\) \{[^]*?\n    \}/)[0];
  const context = vm.createContext({
    targetPending: false, hasChat: false, libraryId: "", agentId: "agent-1", starting: false,
    blockedReason: "", root: {},
    ChatStore: { responding: false, mutating: false, assigningAgent: false, startChat: (...a) => started.push(a) },
  });
  vm.runInContext(send + "\nsend('hello')", context);
  assert.deepEqual(JSON.parse(JSON.stringify(started)), [["", "agent-1", "hello"]]);
});
