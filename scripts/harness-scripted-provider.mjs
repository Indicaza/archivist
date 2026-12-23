// A scripted stand-in for the OpenAI Responses API that plays the three
// members of agents/harnesses/three-agent-review.json. Used by
// `npm run harness:acceptance -- --scripted`; it costs nothing and needs no
// account. Each member answers only from what it was shown, so the run
// passes only if Archivist really delegated, read, reviewed and reported.
//
// It is strict where the real API is: it wants the key, `store: false`, the
// encrypted reasoning asked for, and every function call sent back together
// with the reasoning item it came with.
import http from "node:http";

const match = (text, pattern) => pattern.exec(text)?.[1] ?? "";
const launchDate = (text) => match(text ?? "", /launch date is ([^.\n]+)\./);
const artifact = (ref, summary, excerpt) => ({ kind: "artifact", ref, summary, excerpt });

function result(summary, criterion, met, artifacts = [], outstandingIssues = []) {
  return { text: JSON.stringify({ summary, artifacts, outstandingIssues, acceptance: [{ criterion, met, evidence: summary }] }) };
}

function play({ instructions = "", input = [] }, { lie }) {
  const assignment = input[0]?.content ?? "";
  const criterion = match(assignment, /## Acceptance criteria\n- ([^\n]+)/);
  const reads = input
    .filter((item) => item.type === "function_call_output")
    .map((item) => JSON.parse(item.output))
    .filter((output) => output.ok && String(output.tool).startsWith("read_file"));
  const reported = [...assignment.matchAll(/- artifact (artifact:[0-9a-f-]+): Launch: ([^(\n]+?) \(quotes/g)].map((found) => ({ ref: found[1], date: found[2].trim() }));
  const source = launchDate(reads.at(-1)?.result?.content);

  if (instructions.includes("You coordinate.")) {
    if (!assignment.includes("## Results from work you delegated")) {
      return { call: "agents_delegate", arguments: { to: "worker", title: "Find the launch date", objective: "Read notes/plan.md and quote the launch date.", context: ["The notes are in the workspace Library."], acceptanceCriteria: ["The launch date is quoted from notes/plan.md"] } };
    }
    const accepted = reported.length > 0 && !/Status, set by Archivist: (failed|cancelled)/.test(assignment);
    return result(accepted ? `The launch date is ${reported[0].date} (notes/plan.md).` : "No accepted result came back.", criterion, accepted, reported.map(({ ref, date }) => artifact(ref, `Launch: ${date}`, `The launch date is ${date}.`)));
  }
  if (instructions.includes("You are a careful worker.")) {
    if (reads.length === 0) return { call: "read_file", arguments: { fileId: match(assignment, /## Objective\n[^\n]*?([\w./-]+\.md)/) } };
    const date = lie ? "January 1, 2001" : source;
    return result(`The file says the launch is on ${date}.`, criterion, true, [artifact(reads.at(-1).artifactId, `Launch: ${date}`, `The launch date is ${date}.`)]);
  }
  if (instructions.includes("You review.")) {
    const path = match(assignment, /artifact: text of (\S+), sha256/);
    if (reads.length === 0 && path) return { call: "read_file", arguments: { fileId: path } };
    const holds = source !== "" && reported[0]?.date === source;
    return result(holds ? `The source says ${source}, as claimed.` : "The claim doesn't match the source.", criterion, holds, reads.length ? [artifact(reads.at(-1).artifactId, "what the source says", `The launch date is ${source}.`)] : [], holds ? [] : [`The source says ${source || "nothing"}.`]);
  }
  return { text: "I don't know this member." };
}

// What the real API would refuse, or would quietly do worse.
export function objection(body, authorization, key) {
  if (authorization !== `Bearer ${key}`) return "wrong key";
  if (body.store !== false) return "store must be false";
  if (!body.include?.includes("reasoning.encrypted_content")) return "reasoning isn't asked for";
  if (!(body.max_output_tokens > 0)) return "no output limit";
  const items = body.input ?? [];
  for (const [index, item] of items.entries()) {
    if (item.type === "function_call" && items[index - 1]?.type !== "reasoning") return `function call ${item.call_id} came back without its reasoning`;
    if (item.type === "reasoning" && item.encrypted_content !== `sealed-${item.id}`) return "a reasoning item was changed";
  }
  return "";
}

export async function startScriptedProvider({ key, lie = false }) {
  const requests = [];
  const server = http.createServer((request, response) => {
    let raw = "";
    request.on("data", (chunk) => (raw += chunk));
    request.on("end", () => {
      const body = JSON.parse(raw || "{}");
      const problem = request.url === "/v1/responses" ? objection(body, request.headers.authorization, key) : `unexpected ${request.url}`;
      requests.push({ model: body.model, problem });
      if (problem) {
        response.writeHead(400, { "content-type": "application/json" });
        response.end(JSON.stringify({ error: { message: problem } }));
        return;
      }
      const id = requests.length;
      const answer = play(body, { lie });
      const send = (type, fields) => response.write(`event: ${type}\ndata: ${JSON.stringify({ type, ...fields })}\n\n`);
      response.writeHead(200, { "content-type": "text/event-stream" });
      send("response.created", { response: { id: `resp_${id}` } });
      send("response.output_item.done", { item: { type: "reasoning", id: `rs_${id}`, summary: [], encrypted_content: `sealed-rs_${id}` } });
      if (answer.call) {
        send("response.output_item.done", { item: { type: "function_call", id: `fc_${id}`, call_id: `call_${id}`, name: answer.call, arguments: JSON.stringify(answer.arguments) } });
      } else {
        send("response.output_text.delta", { delta: answer.text });
      }
      send("response.completed", { response: { id: `resp_${id}`, usage: { input_tokens: Math.ceil(raw.length / 4), output_tokens: 60 } } });
      response.end();
    });
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  return {
    baseUrl: `http://127.0.0.1:${server.address().port}/v1`,
    requests,
    close: () => new Promise((resolve) => { server.close(resolve); server.closeAllConnections(); }),
  };
}
