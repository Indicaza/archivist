#!/usr/bin/env node
// Stands in for the Archivist binary in smoke harness tests. FAKE_SMOKE_MODE
// picks the behaviour; by default it does what a healthy start does: logs
// the IDE address, serves /api/health and /ide/, creates the profile's
// database with the fixture Library, and writes the UI Lab report.
import { spawn } from "node:child_process";
import { createHash } from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import { DatabaseSync } from "node:sqlite";

const mode = process.env.FAKE_SMOKE_MODE || "pass";
const profile = process.env.ARCHIVIST_PROFILE_DIR;
// The port the harness picked. It was free when picked but another process
// can take it before this one binds; the real IdeServer then falls back to a
// free port and logs that, so this does too (see listen below).
let port = Number(process.env.ARCHIVIST_IDE_PORT);
const credentials = Object.keys(process.env).filter((name) => /API_KEY|^OPENAI_|^ANTHROPIC_/.test(name));
console.log(`fake-app profile=${profile} cwd=${process.cwd()} credentials=${credentials.length ? credentials.join(",") : "none"} archivist=${Object.keys(process.env).filter((name) => name.startsWith("ARCHIVIST_")).sort().join(",")}`);

if (mode === "no-display") {
  console.error('qt.qpa.plugin: Could not load the Qt platform plugin "xcb" in "" even though it was found.');
  console.error("This application failed to start because no Qt platform plugin could be initialized.");
  process.exit(134);
}
// A tiny bundle shaped like Vite's output: the entry imports the panels,
// Monaco names its workers, the Terminal panel imports xterm.
const chunks = {
  "index-AbCd1234.js": 'import("./MonacoEditor-Mm11Nn22.js");import("./Terminal-Tt33Uu44.js");',
  "monaco-Zz99Yy88.js": 'new Worker(new URL("editor.worker-Ww55Xx66.js", import.meta.url));',
  "MonacoEditor-Mm11Nn22.js": 'import "./monaco-Zz99Yy88.js";',
  "Terminal-Tt33Uu44.js": 'import "./terminal-Qq77Rr88.js";',
  "editor.worker-Ww55Xx66.js": "self.onmessage = () => {};",
  "terminal-Qq77Rr88.js": "export class Terminal {}",
};

if (mode === "no-svg") {
  console.error("qrc:/qt/qml/Archivist/qml/App/Icons/AppIcon.qml:25:5: QML QQuickImage: Error decoding: qrc:/qt/qml/Archivist/qml/App/Icons/Assets/ui/muted/file.svg: Unsupported image format");
}
if (mode === "escaped-exception") {
  console.error("[Crash guard] An exception escaped an event handler and was dropped: database is locked");
}
if (mode === "missing-library") {
  console.error(`${process.argv[1]}: error while loading shared libraries: libQt6WebEngineQuick.so.6: cannot open shared object file: No such file or directory`);
  process.exit(127);
}
if (mode === "hang") {
  setInterval(() => {}, 1000);
} else {
  const server = http.createServer((request, response) => {
    if (request.url === "/api/health") {
      // busy-start: the real host shares the GUI thread, which is still
      // loading the window when the first request arrives.
      setTimeout(() => {
        response.writeHead(200, { "content-type": "application/json" });
        response.end(JSON.stringify({ ok: true, app: "Archivist IDE host" }));
      }, mode === "busy-start" ? 6000 : 0);
    } else if (request.url === "/ide/" && mode !== "no-bundle") {
      response.writeHead(200, { "content-type": "text/html; charset=utf-8" });
      response.end('<!doctype html><html><head><script type="module" src="/ide/assets/index-AbCd1234.js"></script><link rel="modulepreload" href="/ide/assets/monaco-Zz99Yy88.js"></head><body>IDE</body></html>');
    } else if (request.url.startsWith("/ide/assets/") && mode !== "no-bundle" && chunks[request.url.slice(12)] !== undefined && !(mode === "no-xterm" && request.url.includes("terminal-"))) {
      response.writeHead(200, { "content-type": "text/javascript; charset=utf-8" });
      response.end(chunks[request.url.slice(12)]);
    } else {
      response.writeHead(404, { "content-type": "application/json" });
      response.end(JSON.stringify({ ok: false, error: "Not found." }));
    }
  });
  // The terminal socket: a minimal RFC 6455 server, enough for one text
  // conversation. FAKE_SMOKE_MODE=no-shell answers ready, then exits early.
  server.on("upgrade", (request, socket) => {
    const url = new URL(request.url, "http://127.0.0.1");
    if (url.pathname !== "/api/terminals/socket" || request.headers.origin !== `http://127.0.0.1:${port}` || !url.searchParams.get("libraryId")) {
      socket.end("HTTP/1.1 403 Forbidden\r\n\r\n");
      return;
    }
    const accept = createHash("sha1").update(`${request.headers["sec-websocket-key"]}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest("base64");
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
    const sendText = (value) => {
      const payload = Buffer.from(JSON.stringify(value));
      const header = payload.length < 126 ? Buffer.from([0x81, payload.length]) : Buffer.from([0x81, 126, payload.length >> 8, payload.length & 255]);
      socket.write(Buffer.concat([header, payload]));
    };
    let buffered = Buffer.alloc(0);
    socket.on("data", (chunk) => {
      buffered = Buffer.concat([buffered, chunk]);
      while (buffered.length >= 6) {
        const opcode = buffered[0] & 15;
        let length = buffered[1] & 127;
        let offset = 2;
        if (length === 126) {
          length = buffered.readUInt16BE(2);
          offset = 4;
        }
        if (buffered.length < offset + 4 + length) return;
        const mask = buffered.subarray(offset, offset + 4);
        const data = Buffer.from(buffered.subarray(offset + 4, offset + 4 + length).map((byte, index) => byte ^ mask[index % 4]));
        buffered = buffered.subarray(offset + 4 + length);
        if (opcode === 8) {
          socket.end();
          return;
        }
        const message = JSON.parse(data.toString());
        if (message.type === "input" && message.data.startsWith("echo ")) {
          sendText({ type: "output", data: message.data.replace("$((6*7))", mode === "no-shell" ? "" : "42") });
          if (mode === "no-shell") sendText({ type: "exit", exitCode: 127 });
        } else if (message.type === "input" && message.data.startsWith("exit")) {
          sendText({ type: "exit", exitCode: 0 });
        }
      }
    });
    sendText({ type: "ready", sessionId: url.searchParams.get("sessionId"), shell: "/bin/fake-sh", cwd: path.join(profile, "ui-lab-library") });
  });
  server.on("error", (error) => {
    if (error.code !== "EADDRINUSE" || server.listening) throw error;
    console.warn(`[IDE] Port ${port} is taken; using a free port.`);
    server.listen(0, "127.0.0.1");
  });
  server.listen(port, "127.0.0.1");
  server.once("listening", () => {
    port = server.address().port;
    console.log(`[IDE] Host listening at http://127.0.0.1:${port}`);
    const database = new DatabaseSync(process.env.ARCHIVIST_DB_PATH);
    database.exec("CREATE TABLE IF NOT EXISTS libraries (id TEXT PRIMARY KEY, root_path TEXT NOT NULL UNIQUE); CREATE TABLE IF NOT EXISTS chats (id TEXT PRIMARY KEY); PRAGMA user_version = 42;");
    const libraryRoot = path.join(profile, "ui-lab-library");
    fs.mkdirSync(libraryRoot, { recursive: true });
    database.prepare("INSERT INTO libraries VALUES (?, ?)").run(`lib-${process.pid}`, libraryRoot);
    database.prepare("INSERT INTO chats VALUES (?)").run(`chat-${process.pid}`);
    database.close();
    if (mode === "touch-home") {
      fs.writeFileSync(process.env.FAKE_SMOKE_HOME_FILE, "changed by a test run\n");
    }
    if (mode === "leftover") {
      spawn(process.execPath, ["-e", "setTimeout(() => {}, 60000)"], { stdio: "ignore" }).unref();
    }
    fs.writeFileSync(process.env.ARCHIVIST_UI_LAB_OUTPUT, JSON.stringify({
      schema: "archivist.ui-lab.events",
      status: "passed",
      readyMs: 850,
      error: null,
      isolation: { ok: true, profileDir: profile, checks: [{ name: "database", path: process.env.ARCHIVIST_DB_PATH, insideProfile: true }] },
      actions: [
        { index: 0, phase: "setup", op: "seedChats", ok: true, error: null },
        mode === "busy-idle"
          ? { index: 2, phase: "measure", op: "noop", label: "idle after ready", ok: true, error: null, settleTimedOut: true, settledMs: null, frames: { count: 190 }, runningAnimations: [{ type: "QQuickSequentialAnimation", file: "Spinner.qml", property: "opacity", itemVisible: false }] }
          : { index: 2, phase: "measure", op: "noop", label: "idle after ready", ok: true, error: null, settleTimedOut: false, settledMs: 140, frames: { count: 6 } },
      ],
    }));
    // Stay up until the harness says its checks are done, as the real
    // driver's hold step does (bounded, like the driver's action timeout).
    const doneFile = path.join(profile, "smoke-probes-done");
    const started = Date.now();
    const wait = setInterval(() => {
      if (fs.existsSync(doneFile) || Date.now() - started > 10000) {
        clearInterval(wait);
        server.close();
        process.exit(0);
      }
    }, 50);
  });
}
