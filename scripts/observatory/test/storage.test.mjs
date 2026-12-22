import assert from "node:assert/strict";
import { readdir, readFile, writeFile } from "node:fs/promises";
import path from "node:path";
import test from "node:test";
import { createRunDir, listRunIds, makeRunId, observatoryRoot, readSummary, retryTransient, writeJsonAtomic } from "../storage.mjs";
import { tempDir } from "./helpers.mjs";

test("the environment variable overrides the default location", () => {
  assert.equal(observatoryRoot({ ARCHIVIST_OBSERVATORY_DIR: "/tmp/obs" }, "darwin", "/Users/x"), path.resolve("/tmp/obs"));
  assert.equal(observatoryRoot({}, "darwin", "/Users/x"), "/Users/x/Library/Application Support/Archivist/Observatory");
  assert.equal(observatoryRoot({}, "linux", "/home/x"), "/home/x/.local/share/archivist/observatory");
});

test("run ids are unique and sort by time even within one millisecond", () => {
  const date = new Date("2026-10-30T04:00:00.123Z");
  const ids = new Set(Array.from({ length: 200 }, () => makeRunId("build", date)));
  assert.equal(ids.size, 200);
  assert.match([...ids][0], /^20261030T040000-123Z-build-[0-9a-f]{6}$/);
});

test("rapid runs each get their own directory and never reuse one", async () => {
  const root = await tempDir();
  const runs = await Promise.all(Array.from({ length: 20 }, () => createRunDir(root, "build")));
  assert.equal(new Set(runs.map((run) => run.runId)).size, 20);
  await writeFile(path.join(runs[0].dir, "summary.json"), "{\"first\":true}");
  await createRunDir(root, "build");
  assert.equal(await readFile(path.join(runs[0].dir, "summary.json"), "utf8"), "{\"first\":true}");
  assert.equal((await listRunIds(root)).length, 21);
});

test("summaries are written atomically and leave no temporary files", async () => {
  const root = await tempDir();
  const { runId, dir } = await createRunDir(root, "build");
  const summary = { schemaVersion: 1, runId, phases: [{ name: "configure", durationMs: 12.5 }] };
  await writeJsonAtomic(path.join(dir, "summary.json"), summary);
  await writeJsonAtomic(path.join(dir, "summary.json"), { ...summary, status: "success" });
  assert.deepEqual(await readdir(dir), ["summary.json"]);
  assert.deepEqual((await readSummary(root, runId)).summary, { ...summary, status: "success" });
});

test("listing an observatory that does not exist yet is empty", async () => {
  assert.deepEqual(await listRunIds(path.join(await tempDir(), "missing")), []);
});

test("a Windows sharing error is retried, other errors and other platforms are not", async () => {
  const busy = (code) => Object.assign(new Error(code), { code });
  let calls = 0;
  const value = await retryTransient(async () => {
    calls += 1;
    if (calls < 3) throw busy("EPERM");
    return "ok";
  }, { platform: "win32", delayMs: 1 });
  assert.equal(value, "ok");
  assert.equal(calls, 3);

  calls = 0;
  await assert.rejects(retryTransient(async () => { calls += 1; throw busy("EPERM"); }, { platform: "darwin", delayMs: 1 }), /EPERM/);
  assert.equal(calls, 1, "only Windows retries");
  calls = 0;
  await assert.rejects(retryTransient(async () => { calls += 1; throw busy("ENOENT"); }, { platform: "win32", delayMs: 1 }), /ENOENT/);
  assert.equal(calls, 1, "a missing file is not transient");
  calls = 0;
  await assert.rejects(retryTransient(async () => { calls += 1; throw busy("EBUSY"); }, { platform: "win32", attempts: 4, delayMs: 1 }), /EBUSY/);
  assert.equal(calls, 4, "gives up after its attempts");
});
