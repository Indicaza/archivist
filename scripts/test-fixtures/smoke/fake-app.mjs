#!/usr/bin/env node
// Stands in for the Archivist binary in smoke harness tests. FAKE_SMOKE_MODE
// picks the behaviour; by default it does what a healthy start does: logs
// the IDE address, serves /api/health and /ide/, creates the profile's
// database with the fixture Library, and writes the UI Lab report.
import { spawn } from "node:child_process";
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import { DatabaseSync } from "node:sqlite";

const mode = process.env.FAKE_SMOKE_MODE || "pass";
const profile = process.env.ARCHIVIST_PROFILE_DIR;
const port = Number(process.env.ARCHIVIST_IDE_PORT);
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

if (mode === "missing-library") {
  console.error(`${process.argv[1]}: error while loading shared libraries: libQt6WebEngineQuick.so.6: cannot open shared object file: No such file or directory`);
  process.exit(127);
}
if (mode === "hang") {
  setInterval(() => {}, 1000);
} else {
  const server = http.createServer((request, response) => {
    if (request.url === "/api/health") {
      response.writeHead(200, { "content-type": "application/json" });
      response.end(JSON.stringify({ ok: true, app: "Archivist IDE host" }));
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
  server.listen(port, "127.0.0.1", () => {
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
      actions: [{ index: 0, phase: "setup", op: "seedChats", ok: true, error: null }],
    }));
    // Stay up a moment, as the real driver idles after ready.
    setTimeout(() => server.close(() => process.exit(0)), 300);
  });
}
