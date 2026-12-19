// Finds the native IDE host that belongs to this checkout (M1 9a).
//
// The app's IDE host listens on 127.0.0.1:3334, or ARCHIVIST_IDE_PORT, and
// takes a free port when that one is busy (IdeServer::start). So a fixed
// port can reach nothing, or another checkout's app. In order:
//
//   1. An explicit port (--port, or ARCHIVIST_IDE_PORT): that port or an error.
//   2. The address this checkout's app logged at its last start
//      ("[IDE] Host listening at …" in runtime/logs/frontend.log).
//   3. The default port, 3334.
//
// /api/health reports the host's pid. When this checkout's PID file
// (runtime/qt-dev-frontend.pid) names a running app, a host with another pid
// belongs to someone else and is not used.
import fs from "node:fs";
import path from "node:path";
import { runtimeDirectory } from "./runtime-paths.mjs";

export const DEFAULT_IDE_PORT = 3334;

const listeningPattern = /\[IDE\] Host listening at (http:\/\/127\.0\.0\.1:(\d+))\/?/g;

export function loggedIdeUrl(logText) {
  let last = null;
  for (const match of String(logText ?? "").matchAll(listeningPattern)) {
    last = match[1];
  }
  return last;
}

function readText(file) {
  try {
    return fs.readFileSync(file, "utf8");
  } catch {
    return null;
  }
}

function processAlive(pid) {
  if (!Number.isInteger(pid) || pid <= 0) {
    return false;
  }
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === "EPERM";
  }
}

async function probe(url, fetchImpl, timeoutMs) {
  try {
    const response = await fetchImpl(`${url}/api/health`, { signal: AbortSignal.timeout(timeoutMs) });
    if (!response.ok) {
      return { ok: false, reason: `HTTP ${response.status}` };
    }
    const body = await response.json();
    if (body?.app !== "Archivist IDE host") {
      return { ok: false, reason: "something else answers there" };
    }
    const pid = Number(body.pid);
    return { ok: true, pid: Number.isInteger(pid) && pid > 0 ? pid : null };
  } catch (error) {
    return { ok: false, reason: error?.cause?.code ?? error?.name ?? String(error) };
  }
}

function parsePort(value, label) {
  const text = String(value ?? "").trim();
  if (!text) {
    return { port: null };
  }
  const port = Number(text);
  if (!Number.isInteger(port) || port <= 0 || port >= 65536) {
    return { error: `${label} is not a port: ${text}` };
  }
  return { port };
}

// Returns { ok: true, url, port, pid, source, notes } or { ok: false, error, notes }.
export async function findIdeInstance({
  root,
  env = process.env,
  port: requestedPort = null,
  defaultPort = DEFAULT_IDE_PORT,
  fetchImpl = globalThis.fetch,
  timeoutMs = 1500,
} = {}) {
  const runtime = runtimeDirectory(root, env);
  const logFile = path.join(runtime, "logs", "frontend.log");
  const pidFile = path.join(runtime, "qt-dev-frontend.pid");
  const notes = [];

  const pidText = readText(pidFile);
  const appPid = pidText === null ? null : Number.parseInt(pidText.trim(), 10);
  const appRunning = processAlive(appPid);
  if (pidText !== null && !appRunning) {
    notes.push(`The PID file names ${pidText.trim()}, which is not running (stale).`);
  }

  const owned = (result) => !appRunning || result.pid === null || result.pid === appPid;
  const found = (url, result, source) => ({
    ok: true,
    url,
    port: Number(new URL(url).port),
    pid: result.pid,
    source,
    notes,
  });

  // 1. An explicit port wins, and is not second-guessed.
  const fromArgument = parsePort(requestedPort, "--port");
  const fromEnv = parsePort(env.ARCHIVIST_IDE_PORT, "ARCHIVIST_IDE_PORT");
  const explicitError = fromArgument.error ?? (fromArgument.port ? null : fromEnv.error);
  if (explicitError) {
    return { ok: false, error: explicitError, notes };
  }
  const explicit = fromArgument.port ?? fromEnv.port;
  if (explicit) {
    const source = fromArgument.port ? "--port" : "ARCHIVIST_IDE_PORT";
    const url = `http://127.0.0.1:${explicit}`;
    const result = await probe(url, fetchImpl, timeoutMs);
    if (result.ok) {
      if (!owned(result)) {
        notes.push(`It reports pid ${result.pid}; this checkout's app is pid ${appPid}.`);
      }
      return found(url, result, source);
    }
    return { ok: false, error: `No Archivist IDE host on port ${explicit} (from ${source}): ${result.reason}.`, notes };
  }

  // 2. Where this checkout's app said it was listening.
  const logText = readText(logFile);
  const logged = loggedIdeUrl(logText);
  if (logged) {
    const result = await probe(logged, fetchImpl, timeoutMs);
    if (result.ok && owned(result)) {
      return found(logged, result, "this checkout's log");
    }
    notes.push(result.ok
      ? `The logged address ${logged} now belongs to another app (pid ${result.pid}).`
      : `The logged address ${logged} does not answer (${result.reason}).`);
  } else {
    notes.push(logText === null
      ? `No app log at ${logFile}.`
      : "The app log has no \"[IDE] Host listening at\" line.");
  }

  // 3. The default port. Only when this checkout has no app of its own on
  // record: once its app has logged an address and stopped, a host on 3334
  // is someone else's, and is named in a note instead.
  const defaultUrl = `http://127.0.0.1:${defaultPort}`;
  const stoppedHere = logged !== null && !appRunning;
  if (defaultUrl !== logged) {
    const result = await probe(defaultUrl, fetchImpl, timeoutMs);
    if (result.ok && owned(result) && !stoppedHere) {
      if (!appRunning) {
        notes.push("It may belong to another checkout: this checkout has no running app on record.");
      }
      return found(defaultUrl, result, "default port");
    }
    if (result.ok) {
      notes.push(`Another Archivist (pid ${result.pid ?? "unknown"}) answers on port ${defaultPort}; pass --port ${defaultPort} to use it.`);
    }
  }

  const error = appRunning
    ? `This checkout's app (pid ${appPid}) is running, but its IDE host was not found.`
    : "This checkout's app is not running. Start it with npm run dev, or pass --port.";
  return { ok: false, error, notes };
}
