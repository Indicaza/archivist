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

// Organising (new project, move, Libraries) is the assistant's job through
// its chats tools, proposed and applied by a person; the composer never
// pattern-matches the message for commands.
test("the composer sends what was typed, with the chat's staged files", () => {
  assert.doesNotMatch(home, /function manage\(/);
  assert.doesNotMatch(home, /RegExp|\/\^\(\?:/);
  const submit = home.match(/    function submit\(\) \{[^]*?\n    \}/)[0];
  const sent = [];
  const context = vm.createContext({
    canSend: true,
    hatChatId: "chat-1",
    field: { text: "  Move this chat to Archivist  " },
    ChatDrafts: { attachmentPaths: (chatId) => (chatId === "chat-1" ? ["/notes.md"] : []) },
    submitRequested: (...args) => sent.push(args),
  });
  vm.runInContext(submit + "\nsubmit()", context);
  assert.deepEqual(JSON.parse(JSON.stringify(sent)), [["Move this chat to Archivist", ["/notes.md"]]]);
});

test("sending in a chat clears its staged files; a failed send restores them", () => {
  const send = composer.match(/    function send\(text, files\) \{[^]*?\n    \}/)[0];
  const calls = [];
  const context = vm.createContext({
    targetPending: false, hasChat: true, chatId: "chat-1", libraryId: "", agentId: "", starting: false,
    blockedReason: "", root: {},
    composer: { input: { text: "hello" } },
    ChatDrafts: { clearAttachments: (id) => calls.push(["clear", id]) },
    ChatStore: { responding: false, mutating: false, assigningAgent: false, sendMessage: (...a) => calls.push(["send", ...a]) },
  });
  vm.runInContext(send + "\nsend('hello', ['/notes.md'])", context);
  assert.deepEqual(JSON.parse(JSON.stringify(calls)), [["send", "hello", ["/notes.md"]], ["clear", "chat-1"]]);
  assert.equal(context.composer.input.text, "");
  const shell = readFileSync(new URL("../frontend/qml/App/Workbench/WorkbenchShell/WorkbenchShell.qml", import.meta.url), "utf8");
  assert.match(shell, /function onSendFailed\(chatId, content, files, error\) \{\s*ChatDrafts\.restoreUnsent\(chatId, content, files\)/);
});
