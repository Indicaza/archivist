// Real-model acceptance for the agent harness (agents/README.md).
// `npm run harness:acceptance -- [--runs 3] [--model llama3.2] [--timeout 600]`
//
// Each run writes a fresh Library with a launch date chosen at random (and a
// superseded draft date as a decoy), runs agents/harnesses/three-agent-review.json
// against the local model server in a disposable profile, and checks the
// report against that fixture: the answer must name the real date and not
// the decoy, the worker's claim must rest on an artifact Archivist's
// executor read, a reviewer must have accepted it, and usage is recorded.
//
// Only the local provider is used (archivist-harness refuses paid engines and
// removes OPENAI_API_KEY first). Nothing is sent to a paid service and no
// real profile is touched. The model server is ARCHIVIST_LOCAL_AI_URL, or
// Ollama at http://127.0.0.1:11434/v1.
import { spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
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
export function verify(report, { date, decoy }) {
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
  const sources = new Set();
  for (const task of tasks) {
    for (const event of task.events ?? []) {
      if (event.eventType !== "task.usage") continue;
      inputTokens += Number(event.payload?.inputTokens ?? 0);
      outputTokens += Number(event.payload?.outputTokens ?? 0);
      sources.add(event.payload?.tokenSource ?? "unknown");
    }
  }
  if (inputTokens === 0) problems.push("no usage was recorded");
  return {
    problems,
    facts: {
      answer: String(answer).slice(0, 200),
      tasks: tasks.length,
      workerAttempts: workers.length,
      inputTokens,
      outputTokens,
      tokenSource: [...sources].join(","),
    },
  };
}

function option(args, name, fallback) {
  const index = args.indexOf(`--${name}`);
  return index >= 0 && index + 1 < args.length ? args[index + 1] : fallback;
}

async function reachable(baseUrl) {
  try {
    const response = await fetch(`${baseUrl.replace(/\/$/, "")}/models`, { signal: AbortSignal.timeout(3000) });
    return response.ok;
  } catch {
    return false;
  }
}

async function main(args) {
  const runs = Number(option(args, "runs", "3"));
  const model = option(args, "model", "llama3.2");
  const timeout = option(args, "timeout", "600");
  const baseUrl = process.env.ARCHIVIST_LOCAL_AI_URL || "http://127.0.0.1:11434/v1";
  if (!(await reachable(baseUrl))) {
    console.error(`harness:acceptance: no model server answered at ${baseUrl}. Start Ollama (ollama serve; ollama pull ${model}) or set ARCHIVIST_LOCAL_AI_URL.`);
    console.error("Validation remains outstanding: nothing was run.");
    process.exit(2);
  }

  const spec = JSON.parse(fs.readFileSync(path.join(root, "agents", "harnesses", "three-agent-review.json"), "utf8"));
  for (const member of spec.members) member.engine = { provider: "local", model };

  const results = [];
  for (let run = 1; run <= runs; run += 1) {
    const work = fs.mkdtempSync(path.join(os.tmpdir(), "archivist-acceptance-"));
    const library = path.join(work, "library");
    const date = randomDate();
    let decoy = randomDate();
    while (renderings(decoy)[0] === renderings(date)[0]) decoy = randomDate();
    writeFixture(library, date, decoy);
    const harnessFile = path.join(work, "harness.json");
    fs.writeFileSync(harnessFile, JSON.stringify(spec, null, 2));
    const reportFile = path.join(work, "report.json");

    const started = Date.now();
    const child = spawnSync(
      process.execPath,
      [path.join(root, "scripts", "harness.mjs"), "run", harnessFile, "--library", library, "--report", reportFile, "--timeout", timeout,
        "--personalities", path.join(root, "agents", "personalities")],
      { cwd: root, stdio: ["ignore", "ignore", "inherit"] },
    );
    const seconds = Math.round((Date.now() - started) / 100) / 10;
    const report = fs.existsSync(reportFile) ? JSON.parse(fs.readFileSync(reportFile, "utf8")) : null;
    const { problems, facts } = verify(report, { date, decoy });
    if (child.status !== 0 && problems.length === 0) problems.push(`archivist-harness exited ${child.status}`);
    results.push({ run, date: renderings(date)[0], seconds, passed: problems.length === 0, problems, ...facts, report: reportFile });
    console.log(`run ${run}/${runs}: ${problems.length === 0 ? "PASS" : "FAIL"} in ${seconds}s (launch ${renderings(date)[0]}, ${facts.inputTokens}+${facts.outputTokens} tokens, ${facts.tokenSource})`);
    for (const problem of problems) console.log(`  - ${problem}`);
    console.log(`  report: ${reportFile}`);
  }

  const passed = results.filter((result) => result.passed).length;
  console.log(`\n${passed}/${runs} runs passed with ${model} at ${baseUrl}.`);
  process.exit(passed === runs ? 0 : 1);
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  await main(process.argv.slice(2));
}
