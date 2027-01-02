import assert from "node:assert/strict";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";

import { isLocalUpstream, startCapture, summarize } from "../provider-capture.mjs";

const listen = (server) => new Promise((resolve) => server.listen(0, "127.0.0.1", () => resolve(server.address().port)));

test("only a server on this computer can be captured", () => {
  assert.equal(isLocalUpstream("http://127.0.0.1:8091/v1"), true);
  assert.equal(isLocalUpstream("http://localhost:8091/v1"), true);
  assert.equal(isLocalUpstream("https://api.openai.com/v1"), false);
  assert.equal(isLocalUpstream("http://127.0.0.1.example.com/v1"), false);
  assert.throws(() => startCapture({ upstream: "https://api.openai.com/v1", out: os.tmpdir() }), /local server/);
});

test("summaries name roles, sizes and tools for both request shapes", () => {
  assert.deepEqual(summarize({ model: "m", messages: [{ role: "system", content: "abc" }, { role: "user", content: "hi" }], tools: [{ function: { name: "list_directory" } }] }), {
    model: "m", instructionsChars: 0, items: ["system:3", "user:2"], inputChars: 5, tools: ["list_directory"],
  });
  assert.deepEqual(summarize({ model: "m", instructions: "four", input: [{ role: "user", content: [{ text: "hey" }] }], tools: [{ name: "search_library" }] }).items, ["user:3"]);
});

test("a request and its streamed answer are recorded and passed through", async (t) => {
  const upstream = http.createServer((request, response) => {
    let body = "";
    request.on("data", (chunk) => { body += chunk; });
    request.on("end", () => {
      response.writeHead(200, { "content-type": "text/event-stream" });
      response.end(`data: ${JSON.stringify({ echoed: JSON.parse(body).model, path: request.url })}\n\n`);
    });
  });
  const upstreamPort = await listen(upstream);
  const out = fs.mkdtempSync(path.join(os.tmpdir(), "provider-capture-"));
  const capture = await startCapture({ upstream: `http://127.0.0.1:${upstreamPort}/v1`, port: 0, out });
  t.after(() => { capture.close(); upstream.close(); fs.rmSync(out, { recursive: true, force: true }); });

  const port = capture.address().port;
  const answer = await fetch(`http://127.0.0.1:${port}/v1/chat/completions`, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify({ model: "qwen3-4b.gguf", messages: [{ role: "user", content: "hello" }] }),
  }).then((response) => response.text());

  assert.match(answer, /"echoed":"qwen3-4b.gguf"/);
  assert.match(answer, /"path":"\/v1\/chat\/completions"/);
  const index = fs.readFileSync(path.join(out, "index.jsonl"), "utf8").trim().split("\n").map((line) => JSON.parse(line));
  assert.equal(index.length, 1);
  assert.deepEqual(index[0].items, ["user:5"]);
  assert.equal(JSON.parse(fs.readFileSync(path.join(out, "0001-request.json"), "utf8")).messages[0].content, "hello");
  await new Promise((resolve) => setTimeout(resolve, 50));
  assert.match(fs.readFileSync(path.join(out, "0001-response.txt"), "utf8"), /echoed/);
});
