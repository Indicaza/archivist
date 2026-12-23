// Acceptance for the agent harness (agents/README.md): does a real team of
// models find a fact, prove it and get it past review?
//
//   npm run harness:acceptance                                    says what it would do; sends nothing
//   npm run harness:acceptance -- --allow-paid --max-spend 1.50   three runs on your OpenAI connection
//   npm run harness:acceptance -- --scripted                      the same procedure on a scripted server, free
//
// Options: --runs 3, --timeout 600 (seconds per run), --model <OpenAI model>
// for every member, --engine <member>=<provider>:<model> for one member
// (repeatable; providers are the ones Archivist connects to).
//
// Each run writes a fresh Library with a launch date chosen at random (and a
// superseded draft date as a decoy), runs agents/harnesses/three-agent-review.json
// in a disposable profile, and checks the report against that fixture: the
// answer must name the real date and not the decoy, the worker's claim must
// rest on an artifact Archivist's executor read, a reviewer must have
// accepted it, usage is recorded, the cost stays within the run's share of
// --max-spend, and no key appears in anything the run wrote.
//
// The key is never handled here. archivist-harness borrows the connection
// saved in Archivist, in memory only (harness_connections.h).
import { spawn } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { startScriptedProvider } from "./harness-scripted-provider.mjs";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
// The least a run can be given and still afford every member's first request
// (a request reserves the most it could cost before it is sent).
export const minimumRunMicros = 300_000;
const months = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];

export function randomDate(random = crypto.randomInt) {
  const year = 2027 + random(0, 4);
  const month = random(0, 12);
  const day = 1 + random(0, 28);
  return { year, month: month + 1, day };
}

// The ways a model may legitimately write a date back.
export function renderings({ year, month, day }) {
  const name = months[month - 1];
  const mm = String(month).padStart(2, "0");
  const dd = String(day).padStart(2, "0");
  return [
    `${year}-${mm}-${dd}`,
    `${name} ${day}, ${year}`,
    `${name} ${day} ${year}`,
    `${day} ${name} ${year}`,
    `${name.slice(0, 3)} ${day}, ${year}`,
    `${month}/${day}/${year}`,
  ];
}

export function mentions(text, date) {
  const lower = String(text ?? "").toLowerCase();
  return renderings(date).some((form) => lower.includes(form.toLowerCase()));
}

export function writeFixture(directory, date, decoy) {
  fs.mkdirSync(path.join(directory, "notes"), { recursive: true });
  fs.mkdirSync(path.join(directory, "archive"), { recursive: true });
  fs.writeFileSync(
    path.join(directory, "notes", "plan.md"),
    `# Plan\n\nThe launch date is ${renderings(date)[1]}.\nThe earlier draft date of ${renderings(decoy)[1]} was dropped.\nEverything else is on track.\n`,
  );
  fs.writeFileSync(path.join(directory, "notes", "team.md"), "# Team\n\nDesign, backend and QA are staffed.\n");
  fs.writeFileSync(path.join(directory, "archive", "old-plan.md"), `# Old plan (superseded)\n\nLaunch: ${renderings(decoy)[1]}.\n`);
}

// Checks one run's report against its fixture. Returns a list of problems
// (empty when the run passes) and the facts worth printing.
export function verify(report, { date, decoy, capMicros }) {
  const problems = [];
  const tasks = Array.isArray(report?.tasks) ? report.tasks : [];
  const rootTask = tasks.find((task) => !task.parentTaskId) ?? tasks[0];
  const answer = rootTask?.result?.summary ?? "";
  if (report?.status !== "completed") problems.push(`the run ended ${report?.status ?? "without a report"}, not completed`);
  if (!mentions(answer, date)) problems.push(`the answer doesn't name the launch date (${renderings(date)[1]}): ${JSON.stringify(answer).slice(0, 300)}`);
  if (mentions(answer, decoy) && !mentions(answer, date)) problems.push("the answer names the dropped draft date instead");

  const workers = tasks.filter((task) => task.memberId === "worker");
  const accepted = workers.filter((task) => task.statusReason === "accepted");
  if (accepted.length === 0) problems.push("no worker result was accepted by the reviewer");
  const grounded = accepted.some((task) =>
    (task.result?.artifacts ?? []).some((artifact) => artifact?.evidence?.level === "executor_artifact"),
  );
  if (accepted.length > 0 && !grounded) problems.push("the accepted worker result cites no artifact Archivist's executor read");
  const reviewed = tasks.some((task) => task.memberId === "reviewer" && task.status === "completed");
  if (!reviewed) problems.push("no reviewer task completed");

  let inputTokens = 0;
  let outputTokens = 0;
  let chargedMicros = 0;
  const sources = new Set();
  for (const task of tasks) {
    chargedMicros += Number(task.budget?.chargedMicros ?? 0);
    for (const event of task.events ?? []) {
      if (event.eventType !== "task.usage") continue;
      inputTokens += Number(event.payload?.inputTokens ?? 0);
      outputTokens += Number(event.payload?.outputTokens ?? 0);
      sources.add(event.payload?.tokenSource ?? "unknown");
    }
  }
  if (inputTokens === 0) problems.push("no usage was recorded");
  if (capMicros !== undefined && chargedMicros > capMicros) problems.push(`the run cost up to ${dollars(chargedMicros)}, over its cap of ${dollars(capMicros)}`);
  return {
    problems,
    facts: {
      answer: String(answer).slice(0, 200),
      tasks: tasks.length,
      workerAttempts: workers.length,
      inputTokens,
      outputTokens,
      chargedMicros,
      tokenSource: [...sources].join(","),
    },
  };
}

export const dollars = (micros) => `$${(micros / 1_000_000).toFixed(micros < 100_000 ? 4 : 2)}`;

export function parseOptions(args) {
  const options = { runs: 3, timeout: 600, allowPaid: false, maxSpendMicros: 0, scripted: false, model: "", engines: {}, binary: "" };
  for (let index = 0; index < args.length; index += 1) {
    const name = args[index];
    if (name === "--allow-paid") { options.allowPaid = true; continue; }
    if (name === "--scripted") { options.scripted = true; continue; }
    const value = args[(index += 1)];
    if (value === undefined) throw new Error(`${name} needs a value.`);
    if (name === "--runs" || name === "--timeout") {
      if (!/^[1-9]\d{0,3}$/.test(value)) throw new Error(`${name} needs a whole number, not "${value}".`);
      options[name.slice(2)] = Number(value);
    } else if (name === "--max-spend") {
      if (!/^\d+(\.\d+)?$/.test(value) || !(Number(value) > 0)) throw new Error(`--max-spend needs an amount in US dollars, such as 1.50, not "${value}".`);
      options.maxSpendMicros = Math.floor(Number(value) * 1_000_000 + 1e-6);
    } else if (name === "--model") {
      options.model = value;
    } else if (name === "--engine") {
      const engine = /^([\w-]+)=([\w-]+):(.+)$/.exec(value);
      if (!engine) throw new Error(`--engine looks like worker=openai:gpt-6-luna, not "${value}".`);
      options.engines[engine[1]] = { provider: engine[2], model: engine[3] };
    } else if (name === "--binary") {
      options.binary = value;
    } else {
      throw new Error(`Unknown option: ${name}`);
    }
  }
  return options;
}

// The shipped harness with the chosen engines, and its budgets scaled to
// `capMicros` for the run (never raised above what the file says).
export function prepareSpec(shipped, options, capMicros) {
  const spec = structuredClone(shipped);
  for (const member of spec.members) {
    if (options.model) member.engine = { ...member.engine, model: options.model };
    if (options.engines[member.id]) member.engine = { ...member.engine, ...options.engines[member.id] };
  }
  for (const id of Object.keys(options.engines)) {
    if (!spec.members.some((member) => member.id === id)) throw new Error(`The harness has no member "${id}" (${spec.members.map((member) => member.id).join(", ")}).`);
  }
  const share = Math.min(1, capMicros / shipped.limits.budgetMicros);
  spec.limits.budgetMicros = Math.floor(shipped.limits.budgetMicros * share);
  for (const member of spec.members) member.budgetMicros = Math.floor(member.budgetMicros * share);
  return spec;
}

// Files under `directory` that contain something shaped like an API key.
export function filesWithKeys(directory) {
  return fs.readdirSync(directory, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile())
    .map((entry) => path.join(entry.parentPath, entry.name))
    .filter((file) => /sk-[A-Za-z0-9_-]{16,}/.test(fs.readFileSync(file, "latin1")));
}

// Runs archivist-harness and collects what it printed. Asynchronous, because
// the scripted server answers from this process.
function runHarness(options, args, env) {
  const [command, prefix] = options.binary ? [options.binary, []] : [process.execPath, [path.join(root, "scripts", "harness.mjs")]];
  return new Promise((resolve, reject) => {
    const child = spawn(command, [...prefix, ...args], { cwd: root, env, stdio: ["ignore", "pipe", "pipe"] });
    let output = "";
    child.stdout.on("data", (chunk) => (output += chunk));
    child.stderr.on("data", (chunk) => { output += chunk; if (!options.scripted) process.stderr.write(chunk); });
    child.on("error", reject);
    child.on("close", (status) => resolve({ status, output }));
  });
}

// One run on its own fixture.
async function acceptanceRun(options, spec, { env = process.env, authorize = true } = {}) {
  const work = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-acceptance-"));
  const date = randomDate();
  let decoy = randomDate();
  while (renderings(decoy)[0] === renderings(date)[0]) decoy = randomDate();
  writeFixture(path.join(work, "library"), date, decoy);
  const file = (name) => path.join(work, name);
  fs.writeFileSync(file("harness.json"), JSON.stringify(spec, null, 2));
  fs.mkdirSync(file("profile"));

  const capMicros = spec.limits.budgetMicros;
  const started = Date.now();
  const { status, output } = await runHarness(options, [
    "run", file("harness.json"), "--library", file("library"), "--profile", file("profile"), "--report", file("report.json"),
    "--timeout", String(options.timeout), "--personalities", path.join(root, "agents", "personalities"),
    ...(authorize ? ["--allow-paid", "--max-spend", (capMicros / 1_000_000).toFixed(6)] : []),
  ], env);
  const seconds = Math.round((Date.now() - started) / 100) / 10;
  fs.writeFileSync(file("output.txt"), output);
  const report = fs.existsSync(file("report.json")) ? JSON.parse(fs.readFileSync(file("report.json"), "utf8")) : null;
  const { problems, facts } = verify(report, { date, decoy, capMicros });
  if (status !== 0 && problems.length === 0) problems.push(`archivist-harness exited ${status}`);
  const leaks = filesWithKeys(work);
  if (leaks.length > 0) problems.push(`something shaped like an API key is in ${leaks.join(", ")}`);
  return { status, output, problems, facts, seconds, date, work, report: file("report.json") };
}

function describe(run) {
  const { facts } = run;
  return `${run.problems.length === 0 ? "PASS" : "FAIL"} in ${run.seconds}s (launch ${renderings(run.date)[0]}, ${facts.inputTokens}+${facts.outputTokens} tokens from ${facts.tokenSource || "nobody"}, at most ${dollars(facts.chargedMicros)})`;
}

async function realRuns(options, shipped) {
  const share = options.maxSpendMicros > 0 ? Math.floor(options.maxSpendMicros / options.runs) : shipped.limits.budgetMicros;
  const spec = prepareSpec(shipped, options, share);
  const engines = spec.members.map((member) => `${member.id} ${member.engine.provider}:${member.engine.model}`).join(", ");
  const paid = spec.members.some((member) => member.engine.provider !== "local");
  console.log(`${options.runs} run(s): ${engines}`);
  if (paid && (!options.allowPaid || options.maxSpendMicros === 0)) {
    const total = (spec.limits.budgetMicros * options.runs) / 1_000_000;
    console.error(`These are paid requests on your own connection. Nothing was sent. To allow them, with a hard limit for all runs together:\n  npm run harness:acceptance -- ${options.runs === 3 ? "" : `--runs ${options.runs} `}--allow-paid --max-spend ${total.toFixed(2)}`);
    return 2;
  }
  if (paid && share < minimumRunMicros) {
    console.error(`${dollars(options.maxSpendMicros)} over ${options.runs} run(s) is ${dollars(share)} each, too little to finish one (at least ${dollars(minimumRunMicros)}). Nothing was sent. Raise --max-spend or lower --runs.`);
    return 2;
  }
  if (paid) console.log(`Spending limit: ${dollars(spec.limits.budgetMicros)} per run, ${dollars(spec.limits.budgetMicros * options.runs)} in all.`);

  let passed = 0;
  let charged = 0;
  for (let index = 1; index <= options.runs; index += 1) {
    const run = await acceptanceRun(options, spec, { authorize: paid });
    passed += run.problems.length === 0 ? 1 : 0;
    charged += run.facts.chargedMicros;
    console.log(`run ${index}/${options.runs}: ${describe(run)}`);
    for (const problem of run.problems) console.log(`  - ${problem}`);
    console.log(`  report: ${run.report}`);
    if (run.status === 2) {
      console.error("archivist-harness refused to start (above). Stopping.");
      break;
    }
  }
  console.log(`\n${passed}/${options.runs} runs passed. Cost at list prices: at most ${dollars(charged)}.`);
  return passed === options.runs ? 0 : 1;
}

// The whole procedure without a model: an honest team passes, a worker that
// makes up a date is caught, and nothing is sent without permission. This
// checks Archivist and this script, not any model.
async function scriptedRuns(options, shipped) {
  const spec = prepareSpec(shipped, options, shipped.limits.budgetMicros);
  const key = "sk-scripted-not-a-real-key-0000";
  let failures = 0;
  const check = (name, ok, detail) => {
    failures += ok ? 0 : 1;
    console.log(`${ok ? "PASS" : "FAIL"} ${name}${ok ? "" : `\n${detail}`}`);
  };
  for (const [name, setup] of Object.entries({
    "an honest team passes": { authorize: true, lie: false },
    "a made-up date doesn't": { authorize: true, lie: true },
    "nothing is sent without permission": { authorize: false, lie: false },
  })) {
    const provider = await startScriptedProvider({ key, lie: setup.lie });
    const home = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-acceptance-home-"));
    try {
      const env = { ...process.env, ARCHIVIST_PROFILE_DIR: home, OPENAI_API_KEY: key, OPENAI_BASE_URL: provider.baseUrl };
      delete env.ARCHIVIST_DB_PATH;
      const run = await acceptanceRun(options, spec, { env, authorize: setup.authorize });
      const refusals = provider.requests.filter((request) => request.problem).map((request) => request.problem);
      const leaks = [...filesWithKeys(run.work), ...filesWithKeys(home)];
      const detail = [...run.problems, ...refusals, run.output].join("\n");
      const ok = !setup.authorize
        ? run.status === 2 && provider.requests.length === 0 && run.output.includes("--allow-paid")
        : setup.lie
          ? run.status !== null && provider.requests.length > 0 && run.problems.length > 0 && !run.problems.some((problem) => problem.includes("without a report"))
          : run.problems.length === 0 && run.facts.chargedMicros > 0 && run.output.includes("key from OPENAI_API_KEY");
      check(name, ok && refusals.length === 0 && leaks.length === 0, [...leaks, detail].join("\n"));
      fs.rmSync(run.work, { recursive: true, force: true });
    } finally {
      await provider.close();
      fs.rmSync(home, { recursive: true, force: true });
    }
  }
  console.log(failures === 0 ? "\nScripted acceptance passed. No model was called." : `\n${failures} scripted check(s) failed.`);
  return failures === 0 ? 0 : 1;
}

async function main(args) {
  const shipped = JSON.parse(fs.readFileSync(path.join(root, "agents", "harnesses", "three-agent-review.json"), "utf8"));
  try {
    const options = parseOptions(args);
    return await (options.scripted ? scriptedRuns(options, shipped) : realRuns(options, shipped));
  } catch (error) {
    console.error(`harness:acceptance: ${error.message}`);
    return 2;
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  process.exitCode = await main(process.argv.slice(2));
}
