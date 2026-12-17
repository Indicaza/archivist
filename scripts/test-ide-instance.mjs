// M1 9a: scripts/ide-instance.mjs finds this checkout's IDE host, or says
// accurately why it can't. Fake hosts on free loopback ports stand in for
// Archivist apps; each case gets its own checkout folders.
import assert from "node:assert/strict";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import { spawn } from "node:child_process";
import { findIdeInstance, loggedIdeUrl } from "./ide-instance.mjs";

const temp = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-ide-instance-"));
const servers = [];
const children = [];

function fakeHost(pid, port = 0) {
  return new Promise((resolve, reject) => {
    const server = http.createServer((request, response) => {
      if (request.url === "/api/health") {
        response.setHeader("Content-Type", "application/json");
        response.end(JSON.stringify({ ok: true, app: "Archivist IDE host", pid }));
        return;
      }
      response.statusCode = 404;
      response.end();
    });
    server.once("error", reject);
    server.listen(port, "127.0.0.1", () => {
      servers.push(server);
      resolve(server.address().port);
    });
  });
}

// A real process, so the PID file names something that is running.
function runningProcess() {
  const child = spawn(process.execPath, ["-e", "setInterval(() => {}, 1000)"], { stdio: "ignore" });
  children.push(child);
  return child.pid;
}

function exitedPid() {
  const child = spawn(process.execPath, ["-e", ""], { stdio: "ignore" });
  return new Promise((resolve) => child.on("exit", () => resolve(child.pid)));
}

let checkoutCount = 0;
function checkout({ logPort = null, pid = null, log = undefined } = {}) {
  const root = path.join(temp, `checkout-${checkoutCount += 1}`);
  fs.mkdirSync(path.join(root, "runtime", "logs"), { recursive: true });
  const text = log ?? (logPort === null
    ? "[Core] something\n"
    : `[IDE] Web bundle: /x\n[IDE] Host listening at http://127.0.0.1:${logPort}/ide/\n`);
  fs.writeFileSync(path.join(root, "runtime", "logs", "frontend.log"), text);
  if (pid !== null) {
    fs.writeFileSync(path.join(root, "runtime", "qt-dev-frontend.pid"), `${pid}\n`);
  }
  return root;
}

const cleanEnv = Object.fromEntries(
  Object.entries(process.env).filter(([name]) => !name.startsWith("ARCHIVIST_")),
);
const find = (options) => findIdeInstance({ env: cleanEnv, timeoutMs: 1000, ...options });

try {
  // The log parser takes the last address, ignoring unrelated lines.
  assert.equal(loggedIdeUrl("[IDE] Host listening at http://127.0.0.1:3334/ide/\nx\n[IDE] Host listening at http://127.0.0.1:4100/ide/\n"), "http://127.0.0.1:4100");
  assert.equal(loggedIdeUrl("nothing here"), null);

  // Default: the app is on its default port (a free port stands in for 3334).
  {
    const pid = runningProcess();
    const port = await fakeHost(pid);
    const result = await find({ root: checkout({ logPort: port, pid }), defaultPort: port });
    assert.equal(result.ok, true, result.error);
    assert.equal(result.port, port);
    assert.equal(result.pid, pid);
    assert.equal(result.source, "this checkout's log");
  }

  // Default with no log (started outside npm run dev): the default port, with a caveat.
  {
    const port = await fakeHost(424242);
    const result = await find({ root: checkout({ log: "" }), defaultPort: port });
    assert.equal(result.ok, true, result.error);
    assert.equal(result.source, "default port");
    assert.match(result.notes.join(" "), /may belong to another checkout/);
  }

  // Overridden: --port and ARCHIVIST_IDE_PORT win over the log, and a dead override is an error.
  {
    const pid = runningProcess();
    const logged = await fakeHost(pid);
    const override = await fakeHost(pid);
    const root = checkout({ logPort: logged, pid });
    const byArgument = await find({ root, port: override });
    assert.equal(byArgument.port, override);
    assert.equal(byArgument.source, "--port");
    const byEnv = await find({ root, env: { ...cleanEnv, ARCHIVIST_IDE_PORT: String(override) } });
    assert.equal(byEnv.port, override);
    assert.equal(byEnv.source, "ARCHIVIST_IDE_PORT");
    const closed = await new Promise((resolve) => {
      const probe = http.createServer().listen(0, "127.0.0.1", () => {
        const { port } = probe.address();
        probe.close(() => resolve(port));
      });
    });
    const dead = await find({ root, port: closed });
    assert.equal(dead.ok, false);
    assert.match(dead.error, new RegExp(`No Archivist IDE host on port ${closed} \\(from --port\\)`));
    const bad = await find({ root, env: { ...cleanEnv, ARCHIVIST_IDE_PORT: "eighty" } });
    assert.equal(bad.ok, false);
    assert.match(bad.error, /ARCHIVIST_IDE_PORT is not a port: eighty/);
  }

  // Occupied: another Archivist holds the default port, so this app took a free one and logged it.
  {
    const other = runningProcess();
    const busyDefault = await fakeHost(other);
    const pid = runningProcess();
    const free = await fakeHost(pid);
    const result = await find({ root: checkout({ logPort: free, pid }), defaultPort: busyDefault });
    assert.equal(result.ok, true, result.error);
    assert.equal(result.port, free);
    assert.equal(result.pid, pid);
  }

  // Multiple checkouts: each finds its own host, never the other's.
  {
    const pidA = runningProcess();
    const pidB = runningProcess();
    const portA = await fakeHost(pidA);
    const portB = await fakeHost(pidB);
    const a = await find({ root: checkout({ logPort: portA, pid: pidA }), defaultPort: portA });
    const b = await find({ root: checkout({ logPort: portB, pid: pidB }), defaultPort: portA });
    assert.equal(a.pid, pidA);
    assert.equal(b.pid, pidB);
    assert.equal(b.port, portB);

    // B's log is stale (its address now belongs to A) and B's host is gone: an error, not A.
    const stale = await find({ root: checkout({ logPort: portA, pid: pidB }), defaultPort: portA });
    assert.equal(stale.ok, false);
    assert.match(stale.error, new RegExp(`app \\(pid ${pidB}\\) is running, but its IDE host was not found`));
    assert.match(stale.notes.join(" "), new RegExp(`now belongs to another app \\(pid ${pidA}\\)`));
  }

  // Stopped: the PID file is stale and nothing answers.
  {
    const gone = await exitedPid();
    const closedPort = await new Promise((resolve) => {
      const probe = http.createServer().listen(0, "127.0.0.1", () => {
        const { port } = probe.address();
        probe.close(() => resolve(port));
      });
    });
    const result = await find({ root: checkout({ logPort: closedPort, pid: gone }), defaultPort: closedPort });
    assert.equal(result.ok, false);
    assert.match(result.error, /app is not running\. Start it with npm run dev, or pass --port/);
    assert.match(result.notes.join(" "), /stale/);

    // Stopped here while another checkout's app holds the default port:
    // still an error, with the other host named, never silently used.
    const other = await fakeHost(runningProcess());
    const elsewhere = await find({ root: checkout({ logPort: closedPort }), defaultPort: other });
    assert.equal(elsewhere.ok, false);
    assert.match(elsewhere.error, /app is not running/);
    assert.match(elsewhere.notes.join(" "), new RegExp(`answers on port ${other}; pass --port ${other}`));

    const noLog = await find({ root: path.join(temp, "never-ran"), defaultPort: closedPort });
    assert.equal(noLog.ok, false);
    assert.match(noLog.notes.join(" "), /No app log at/);
  }

  console.log("IDE instance discovery test: PASS");
} finally {
  for (const server of servers) server.close();
  for (const child of children) child.kill();
  fs.rmSync(temp, { recursive: true, force: true });
}
