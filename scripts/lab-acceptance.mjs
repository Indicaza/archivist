// The Intelligence Lab's acceptance demo: scenarios that must hold before
// anyone trusts a verdict (src/Core/Domains/Lab/LAB.md, "Acceptance demo").
//
//   npm run lab:acceptance            every scenario
//   npm run lab:acceptance -- 3 7     only scenarios 3 and 7
//
// Scripted models only: no API key, no paid request. Each scenario gets its
// own temporary Lab folder and profile, so nothing touches a real profile.
// These check the pipeline (what the Lab records and concludes), not a real
// model's intelligence. Scenario 9, a person running an experiment in the
// app, is checked by the UI Lab test and by screenshots, not here.
import { spawn, spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { labBinary } from "./lab.mjs";

const repository = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function workspace(name) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), `archivist-lab-${name}-`));
  return {
    root,
    env: { ...process.env, LC_ALL: "C.UTF-8", ARCHIVIST_LAB_DIR: path.join(root, "lab"), ARCHIVIST_PROFILE_DIR: path.join(root, "profile") },
  };
}

function lab(binary, space, args) {
  const result = spawnSync(binary, [...args, "--json"], { env: space.env, encoding: "utf8", maxBuffer: 256 * 1024 * 1024 });
  let envelope = null;
  try {
    envelope = JSON.parse(result.stdout);
  } catch {
    envelope = { ok: false, error: { message: (result.stderr || result.stdout || "").slice(0, 400) } };
  }
  return { status: result.status, ...envelope };
}

function write(space, name, text) {
  const file = path.join(space.root, name);
  fs.writeFileSync(file, text);
  return file;
}

function experiment({ id, dataset = "archivist-memory", version = 2, repetitions = 1, candidates, limits = "", judge = "", cases = "" }) {
  return `schema: archivist.experiment
schemaVersion: 1
id: ${id}
title: ${id}
hypothesis: Acceptance scenario ${id}.
dataset:
  id: ${dataset}
  version: ${version}
  split: dev
${cases}repetitions: ${repetitions}
seed: 11
baseline:
  label: Today's defaults
candidates:
${candidates}
${judge}limits:
  maxSpendUsd: 0
${limits}`;
}

const recall = `  - id: recall
    label: Recall across chats
    changes:
      context.config.recallScope: all-chats
`;

const runOf = (envelope) => envelope.result?.run ?? envelope.result ?? {};
const verdicts = (envelope) => Object.fromEntries((envelope.result?.comparisons ?? []).map((c) => [c.candidateId, c]));

async function detached(binary, space, file) {
  const started = lab(binary, space, ["run", file, "--detach"]);
  if (!started.ok) {
    throw new Error(`run --detach failed: ${started.error?.message}`);
  }
  return runOf(started).runId;
}

async function waitFor(binary, space, runId, predicate, timeoutMs = 120000) {
  const until = Date.now() + timeoutMs;
  for (;;) {
    const run = runOf(lab(binary, space, ["status", runId]));
    if (predicate(run)) {
      return run;
    }
    if (Date.now() > until) {
      throw new Error(`timed out waiting on ${runId} (status ${run.status})`);
    }
    await sleep(150);
  }
}

const scenarios = [
  {
    title: "A baseline with several candidates",
    async run(binary, space) {
      const file = path.join(repository, "lab/experiments/evidence-retrieval.yaml");
      const done = lab(binary, space, ["run", file, "--no-latency"]);
      const runId = runOf(done).runId;
      const compared = lab(binary, space, ["compare", runId]);
      const found = Object.keys(verdicts(compared));
      const complete = Object.values(verdicts(compared)).every((c) => c.complete && c.coverage?.evaluated === c.coverage?.planned);
      return {
        passed: runOf(lab(binary, space, ["status", runId])).status === "completed" && found.length === 3 && complete,
        detail: `${runId}: ${Object.values(verdicts(compared)).map((c) => `${c.candidateId} ${c.verdict}`).join(", ")}; every comparison fully covered: ${complete}`,
      };
    },
  },
  {
    title: "An inferior candidate is rejected",
    async run(binary, space) {
      const file = path.join(repository, "lab/experiments/evidence-retrieval.yaml");
      const runId = runOf(lab(binary, space, ["run", file, "--no-latency"])).runId;
      const broken = verdicts(lab(binary, space, ["compare", runId]))["no-evidence"] ?? {};
      return { passed: broken.verdict === "rejected", detail: `no-evidence: ${broken.verdict}. ${broken.summary ?? ""}` };
    },
  },
  {
    title: "An incomplete experiment declares no winner",
    async run(binary, space) {
      const file = write(space, "incomplete.yaml", experiment({ id: "incomplete", repetitions: 2, candidates: recall, limits: "  maxConcurrent: 2\n" }));
      const runId = await detached(binary, space, file);
      await waitFor(binary, space, runId, (run) => Number(run.progress?.done ?? 0) >= 6);
      lab(binary, space, ["cancel", runId]);
      lab(binary, space, ["status", runId, "--wait", "--timeout", "120"]);
      const all = Object.values(verdicts(lab(binary, space, ["compare", runId])));
      const proposal = lab(binary, space, ["propose", runId]);
      const noWinner = all.length > 0 && all.every((c) => c.verdict === "incomplete");
      return {
        passed: noWinner && !proposal.ok,
        detail: `${all.map((c) => `${c.candidateId} ${c.verdict} (${c.coverage?.evaluated} of ${c.coverage?.planned})`).join(", ")}; propose: ${proposal.ok ? "proposed a follow-up" : proposal.error?.message}`,
      };
    },
  },
  {
    title: "A memory isolation regression fails",
    async run(binary, space) {
      const file = path.join(repository, "lab/experiments/isolation-regression.yaml");
      const runId = runOf(lab(binary, space, ["run", file, "--no-latency"])).runId;
      const found = verdicts(lab(binary, space, ["compare", runId]));
      const leaked = (found["wrong-hat"]?.gates ?? []).some((g) => g.metric === "reliability.leaks" && g.passed === false);
      const cleanControl = (found.recall?.gates ?? []).every((g) => g.metric !== "reliability.leaks" || g.passed === true);
      return {
        passed: found["wrong-hat"]?.verdict === "rejected" && leaked && cleanControl,
        detail: `wrong-hat: ${found["wrong-hat"]?.verdict} (leak gate failed: ${leaked}); recall control: ${found.recall?.verdict} with no leak: ${cleanControl}`,
      };
    },
  },
  {
    title: "Concurrent exhaustion never overspends",
    async run(binary, space) {
      const file = write(space, "exhaust.yaml", experiment({ id: "exhaust", repetitions: 3, candidates: recall, limits: "  maxRequests: 25\n  maxConcurrent: 8\n" }));
      const runId = runOf(lab(binary, space, ["run", file])).runId;
      const run = runOf(lab(binary, space, ["status", runId]));
      const usage = run.usage ?? {};
      const within = Number(usage.requests ?? 0) <= 25 && Number(usage.spentMicros ?? 0) === 0;
      const all = Object.values(verdicts(lab(binary, space, ["compare", runId])));
      return {
        passed: within && Number(usage.refused ?? 0) > 0 && all.every((c) => c.verdict === "incomplete"),
        detail: `${usage.requests} requests sent of 25 allowed, ${usage.refused} refused at the limit, 8 at once, $${Number(usage.spentMicros ?? 0) / 1e6}; status ${run.status}; verdicts ${all.map((c) => c.verdict).join(", ")}`,
      };
    },
  },
  {
    title: "Cancelling during evaluation stops it",
    async run(binary, space) {
      const judge = "evaluation:\n  judge:\n    enabled: true\n    pairwise: true\n";
      const file = write(space, "judging.yaml", experiment({ id: "judging", repetitions: 2, candidates: recall, judge, limits: "  maxConcurrent: 4\n" }));
      const runId = await detached(binary, space, file);
      const evaluating = await waitFor(binary, space, runId, (run) => run.status === "evaluating" || !["queued", "preparing", "running", "evaluating"].includes(run.status));
      const before = Number(evaluating.usage?.judgeRequests ?? 0);
      const asked = Date.now();
      lab(binary, space, ["cancel", runId]);
      const stopped = runOf(lab(binary, space, ["status", runId, "--wait", "--timeout", "60"]));
      const tookMs = Date.now() - asked;
      return {
        passed: evaluating.status === "evaluating" && stopped.status === "cancelled" && tookMs < 10000,
        detail: `cancelled while ${evaluating.status} (${before} judge requests so far); stopped in ${tookMs} ms as ${stopped.status} with ${stopped.usage?.judgeRequests} judge requests`,
      };
    },
  },
  {
    title: "Crash recovery leaves no duplicates",
    async run(binary, space) {
      const file = write(space, "crash.yaml", experiment({ id: "crash", repetitions: 2, candidates: recall, limits: "  maxConcurrent: 2\n" }));
      const runId = await detached(binary, space, file);
      const running = await waitFor(binary, space, runId, (run) => Number(run.progress?.done ?? 0) >= 10);
      process.kill(Number(running.pid), "SIGKILL");
      const interrupted = await waitFor(binary, space, runId, (run) => run.status === "interrupted", 20000);
      lab(binary, space, ["resume", runId]);
      const finished = runOf(lab(binary, space, ["status", runId]));
      const trials = lab(binary, space, ["trials", runId]).result ?? [];
      const keys = trials.map((t) => `${t.variantId}/${t.caseId}/${t.repetition}`);
      const unique = new Set(keys).size === keys.length;
      return {
        passed: interrupted.status === "interrupted" && finished.status === "completed" && unique && keys.length === Number(finished.progress?.total),
        detail: `killed after ${running.progress?.done} trials; resumed to ${finished.status} with ${keys.length} of ${finished.progress?.total} trials, duplicates: ${!unique}`,
      };
    },
  },
  {
    title: "Matched comparisons reproduce",
    async run(binary, space) {
      const file = write(space, "repro.yaml", experiment({ id: "repro", repetitions: 2, candidates: recall }));
      const first = runOf(lab(binary, space, ["run", file, "--no-latency"])).runId;
      const second = runOf(lab(binary, space, ["run", file, "--no-latency"])).runId;
      const timing = /Ms$|latency|ttft/i;
      const byKey = (runId) => new Map((lab(binary, space, ["trials", runId]).result ?? []).map((t) => [
        `${t.variantId}/${t.caseId}/${t.repetition}`,
        JSON.stringify([t.answer, Object.entries(t.metrics ?? {}).filter(([k]) => !timing.test(k)).sort()]),
      ]));
      const a = byKey(first);
      const b = byKey(second);
      const differing = [...a.keys()].filter((key) => a.get(key) !== b.get(key));
      return { passed: a.size > 0 && a.size === b.size && differing.length === 0, detail: `${a.size} matched trials, ${differing.length} differ (timings aside)${differing.length ? `: ${differing.slice(0, 5).join(", ")}` : ""}` };
    },
  },
  {
    title: "A person runs an experiment in the app",
    manual: "Checked by the UI Lab test (ui-lab-test) and by screenshots of the real app, not by this script.",
  },
  {
    title: "An AI runs an experiment through the command line",
    async run(binary, space) {
      const file = write(space, "agent.yaml", experiment({ id: "agent", candidates: recall }));
      const checked = lab(binary, space, ["validate", file]);
      const runId = await detached(binary, space, file);
      const waited = lab(binary, space, ["status", runId, "--wait", "--timeout", "300"]);
      const compared = lab(binary, space, ["compare", runId]);
      const verdict = Object.values(verdicts(compared))[0] ?? {};
      const regression = (verdict.regressions ?? [])[0];
      const trialId = regression?.candidateTrials?.[0] ?? (lab(binary, space, ["trials", runId]).result ?? [])[0]?.trialId;
      const trial = lab(binary, space, ["trial", runId, trialId]);
      return {
        passed: checked.ok && waited.ok && runOf(waited).status === "completed" && Boolean(verdict.summary) && trial.ok,
        detail: `validate, run --detach, one status --wait, compare, trial ${trialId}: ${verdict.candidateId} ${verdict.verdict}. ${verdict.summary}`,
      };
    },
  },
];

export async function main(argv) {
  const only = argv.map(Number).filter((n) => n >= 1 && n <= scenarios.length);
  const binary = labBinary();
  if (!binary) {
    console.error("lab:acceptance: archivist-lab couldn't be built.");
    return 1;
  }
  let failures = 0;
  for (const [index, scenario] of scenarios.entries()) {
    const number = index + 1;
    if (only.length > 0 && !only.includes(number)) {
      continue;
    }
    if (scenario.manual) {
      console.log(`${String(number).padStart(2)}. MANUAL  ${scenario.title}\n      ${scenario.manual}`);
      continue;
    }
    const space = workspace(`scenario-${number}`);
    const started = Date.now();
    let outcome;
    try {
      outcome = await scenario.run(binary, space);
    } catch (error) {
      outcome = { passed: false, detail: String(error?.message ?? error) };
    }
    failures += outcome.passed ? 0 : 1;
    console.log(`${String(number).padStart(2)}. ${outcome.passed ? "PASS  " : "FAIL  "}  ${scenario.title} (${((Date.now() - started) / 1000).toFixed(1)} s)\n      ${outcome.detail}`);
    if (outcome.passed) {
      fs.rmSync(space.root, { recursive: true, force: true });
    } else {
      console.log(`      records kept in ${space.root}`);
    }
  }
  console.log(failures === 0 ? "\nACCEPTANCE PASSED" : `\nACCEPTANCE FAILED (${failures})`);
  return failures === 0 ? 0 : 1;
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? "").href) {
  process.exit(await main(process.argv.slice(2)));
}
