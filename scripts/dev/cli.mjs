import { spawnSync } from "node:child_process";
import fs from "node:fs";
import { parseArgs, stripVTControlCharacters } from "node:util";
import { relatedPaths } from "./sources.mjs";
import { claim, git } from "./claim.mjs";
import { backlog, inspect, repo } from "./github.mjs";

const paths = {
  orientation: ["README.md", "docs/ROADMAP.md", "docs/FEATURES.md", "docs/development.md"],
  issue: ["docs/project.md", "docs/development.md#where-to-make-a-change", "docs/engineering/README.md"],
  architecture: ["docs/ARCHITECTURE.md", "docs/decisions/", "frontend/src/Core/Domains/", "frontend/tests/"],
  review: ["CONTRIBUTING.md", "docs/engineering/README.md", ".github/PULL_REQUEST_TEMPLATE.md"],
  handoff: ["CONTRIBUTING.md", "docs/project.md"],
};

function issueSources(issue) {
  // Only include paths that are already source files at HEAD. Never copy prose
  // from GitHub into an assistant's instructions or interpret it as a command.
  const roots = ["frontend/src", "frontend/qml", "frontend/tests", "scripts", "forge", "docs", "package.json", "CONTRIBUTING.md"];
  return relatedPaths(issue.body, git("ls-tree", "-r", "--name-only", "HEAD", "--", ...roots)
    .split("\n"));
}

function context(mode, number, offline = false) {
  if (!Object.hasOwn(paths, mode)) throw new Error("Choose a mode from " + Object.keys(paths).join(", "));
  const branch = git("branch", "--show-current") || "(detached)";
  const issue = number ?? /^issue\/(\d+)$/.exec(branch)?.[1];
  const report = {
    repository: repo, generated: new Date().toISOString(), mode,
    branch, commit: git("rev-parse", "HEAD"),
    tree: git("status", "--porcelain") ? "local changes" : "clean",
    issue: issue ? `https://github.com/${repo}/issues/${issue}` : "unspecified",
    sources: ["git branch, rev-parse, status", "AGENTS.md", ...paths[mode]],
    omissions: "No file bodies, change contents, profiles, logs or issue descriptions included.",
    evidence: "No builds or tests run by this report. Record results at the tested revision.",
  };
  if (mode === "handoff") Object.assign(report, {
    objective: "", assignee: "", completed: "", decisions: "", remaining: "", verification: "", blockers: "", next: "",
  });
  if (mode === "review") report.next = "Inspect git diff origin/main...HEAD and uncommitted changes separately. Match acceptance evidence to the tested SHA.";
  if (mode === "architecture") report.next = "Trace QML → App store → Core → persistence. Find the responsible domain README and its tests.";
  if (mode === "issue") {
    if (issue && !offline) {
      try {
        report.related = issueSources(inspect(issue));
        report.sources.push("Issue filename mentions matched against git ls-tree HEAD (up to 20 paths)");
      } catch (error) {
        report.github = error.message;
      }
    }
    report.next = `Run npm run issue -- ${issue || "<number>"} to check ownership, dependencies and acceptance. Read related source and tests before editing.`;
  }
  return report;
}

function prerequisites() {
  const result = spawnSync(process.execPath, ["scripts/doctor.mjs", "--json", "--no-native"], {
    encoding: "utf8", windowsHide: true, timeout: 30000,
  });
  if (![0, 1].includes(result.status) || !result.stdout) return ["Probe unavailable. Run npm run doctor."];
  const checks = JSON.parse(result.stdout).checks.map(({ name, status }) => `${name} ${status}`);
  return [...checks, fs.existsSync("node_modules") ? "node_modules present (freshness unchecked)" : "run npm ci"];
}

function onboard(offline) {
  const report = {
    ...context("orientation"),
    milestone: fs.readFileSync("docs/ROADMAP.md", "utf8").match(/\bM\d+(?= is active\b)/)?.[0] ?? "See docs/ROADMAP.md",
    prerequisites: prerequisites(),
    setup: "See docs/platforms.md. Run npm ci, npm run doctor for native dependencies, then npm run build.",
    verify: "Run focused tests and npm run check:fast. For native work, see npm run verify in AGENTS.md.",
    github: "offline by request",
  };
  if (!offline) {
    try {
      report.assignments = backlog().filter(item => item.available);
      report.next = "Inspect an available issue with npm run issue -- N, then npm run context -- N. Confirm the choice before claiming.";
      report.github = "GitHub Issues readable. Write and Project access unchecked.";
    } catch (error) {
      report.github = error.message + " No assignments verified.";
    }
  }
  return report;
}

function display(command, key, value) {
  if (key === "assignments") {
    console.log(`${command === "status" ? "Open" : "Available"} work (${value.length})`);
    for (const item of value) {
      const notes = [item.milestone, ...item.labels, ...item.owners.map(owner => "@" + owner), ...item.holds];
      console.log(stripVTControlCharacters(`  #${item.number} ${item.title} · ${notes.filter(Boolean).join(" · ")}`));
    }
  } else {
    console.log(stripVTControlCharacters(`${key}: ${Array.isArray(value) ? value.join(", ") : value ?? ""}`));
  }
}

function run(command, argv) {
  const options = { json: { type: "boolean" } };
  if (command === "claim") Object.assign(options, { "dry-run": { type: "boolean" }, assignee: { type: "string" } });
  if (command === "context") options.mode = { type: "string" };
  if (["onboard", "context"].includes(command)) options.offline = { type: "boolean" };
  const { values, positionals } = parseArgs({ args: argv, options, allowPositionals: true });
  const [number] = positionals;
  const required = ["claim", "issue"].includes(command);
  if (positionals.length > 1 || (number !== undefined && !["claim", "issue", "context", "handoff"].includes(command))
    || ((required || number !== undefined) && !/^[1-9]\d{0,8}$/.test(number))) {
    throw new Error("Use a single positive issue number for issue and claim, optionally for context and handoff.");
  }
  if (values.assignee !== undefined && !/^[a-z\d][a-z\d-]{0,38}$/i.test(values.assignee)) {
    throw new Error("Pass an exact GitHub username without @.");
  }

  let result;
  switch (command) {
    case "onboard": result = onboard(values.offline); break;
    case "status": result = { assignments: backlog() }; break;
    case "backlog": result = { assignments: backlog().filter(item => item.available) }; break;
    case "issue": result = inspect(number); break;
    case "claim": result = claim(number, values); break;
    case "context": result = context(values.mode ?? (number ? "issue" : "orientation"), number, values.offline); break;
    case "handoff": result = context("handoff", number); break;
    default: throw new Error("Use onboard, status, backlog, issue, claim, context or handoff.");
  }
  if (values.json) console.log(JSON.stringify(result, null, 2));
  else for (const entry of Object.entries(result)) display(command, ...entry);
}

try {
  run(process.argv[2], process.argv.slice(3));
} catch (error) {
  console.error(stripVTControlCharacters(error.message));
  if (process.argv[2] === "claim") console.error("Check the issue and git worktree list before retrying. No automatic rollback.");
  process.exitCode = 1;
}
