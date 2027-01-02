#!/usr/bin/env node
// A recording proxy between Archivist and an OpenAI-compatible server, for
// answering "what did the model actually receive?" on a DISPOSABLE profile.
//
//   node scripts/observatory/provider-capture.mjs --upstream http://127.0.0.1:8091/v1 \
//        [--port 8190] [--out runtime/logs/provider-capture]
//
// Point the app at it (OPENAI_BASE_URL or ARCHIVIST_LOCAL_AI_URL =
// http://127.0.0.1:<port>/v1). Each POST is written to <out>/NNNN-request.json
// with a short summary (instructions size, message roles, tool names) in
// <out>/index.jsonl, and the streamed answer to NNNN-response.txt.
//
// Unlike ai-provider.mjs (counts only), this keeps whole bodies: everything
// the app sends, including retrieved files and memories. Use it only with
// synthetic data. It never adds credentials; it forwards the app's own
// Authorization header unchanged.
import fs from "node:fs";
import http from "node:http";
import path from "node:path";

function option(name, fallback) {
  const index = process.argv.indexOf(`--${name}`);
  return index > 0 && process.argv[index + 1] ? process.argv[index + 1] : fallback;
}

export function summarize(body) {
  const input = Array.isArray(body.input) ? body.input : Array.isArray(body.messages) ? body.messages : [];
  const text = (item) => {
    if (typeof item?.content === "string") return item.content;
    if (Array.isArray(item?.content)) return item.content.map((part) => part?.text ?? "").join("");
    return typeof item?.output === "string" ? item.output : "";
  };
  return {
    model: body.model,
    instructionsChars: typeof body.instructions === "string" ? body.instructions.length : 0,
    items: input.map((item) => `${item.role ?? item.type}:${text(item).length}`),
    inputChars: input.reduce((sum, item) => sum + text(item).length, 0),
    tools: (body.tools ?? []).map((tool) => tool.name ?? tool.function?.name),
  };
}

// Only a server on this computer: the capture keeps whole request bodies.
export function isLocalUpstream(upstream) {
  try {
    const url = new URL(upstream);
    return url.protocol === "http:" && ["127.0.0.1", "localhost", "[::1]"].includes(url.hostname);
  } catch {
    return false;
  }
}

export function startCapture({ upstream, port = 8190, out }) {
  if (!isLocalUpstream(upstream)) {
    throw new Error("provider-capture: --upstream must be a local server (http://127.0.0.1:...). It records whole request bodies.");
  }
  fs.mkdirSync(out, { recursive: true });
  const target = new URL(upstream.endsWith("/") ? upstream : `${upstream}/`);
  let sequence = 0;
  const server = http.createServer((request, response) => {
    const chunks = [];
    request.on("data", (chunk) => chunks.push(chunk));
    request.on("end", () => {
      const raw = Buffer.concat(chunks);
      const relative = request.url.replace(/^\/v1\/?/, "");
      const url = new URL(relative, target);
      let number = null;
      if (request.method === "POST" && raw.length) {
        number = String(++sequence).padStart(4, "0");
        try {
          const body = JSON.parse(raw.toString("utf8"));
          fs.writeFileSync(path.join(out, `${number}-request.json`), JSON.stringify(body, null, 2));
          fs.appendFileSync(path.join(out, "index.jsonl"), `${JSON.stringify({ n: number, path: url.pathname, at: new Date().toISOString(), ...summarize(body) })}\n`);
        } catch {
          fs.writeFileSync(path.join(out, `${number}-request.raw`), raw);
        }
      }
      const headers = { ...request.headers, host: url.host };
      delete headers["content-length"];
      const upstreamRequest = http.request(url, { method: request.method, headers: { ...headers, "content-length": raw.length } }, (upstreamResponse) => {
        response.writeHead(upstreamResponse.statusCode ?? 502, upstreamResponse.headers);
        const sink = number ? fs.createWriteStream(path.join(out, `${number}-response.txt`)) : null;
        upstreamResponse.on("data", (chunk) => {
          sink?.write(chunk);
          response.write(chunk);
        });
        upstreamResponse.on("end", () => {
          sink?.end();
          response.end();
        });
      });
      upstreamRequest.on("error", (error) => {
        response.writeHead(502, { "content-type": "application/json" });
        response.end(JSON.stringify({ error: { message: `provider-capture: ${error.message}` } }));
      });
      upstreamRequest.end(raw);
    });
  });
  return new Promise((resolve) => server.listen(port, "127.0.0.1", () => resolve(server)));
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const upstream = option("upstream", "");
  if (!isLocalUpstream(upstream)) {
    console.error("provider-capture: --upstream must be a local server (http://127.0.0.1:...). It records whole request bodies.");
    process.exit(2);
  }
  const port = Number(option("port", "8190"));
  const out = path.resolve(option("out", "runtime/logs/provider-capture"));
  await startCapture({ upstream, port, out });
  console.log(`provider-capture: http://127.0.0.1:${port}/v1 → ${upstream}, bodies in ${out}`);
}
