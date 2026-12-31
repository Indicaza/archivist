// Repository checks that run the same from PowerShell, cmd and POSIX shells.
//
//   node scripts/check.mjs fast      npm run check:fast    (no desktop build)
//   node scripts/check.mjs pre-pr    npm run check:pre-pr  (fast + native build, tests and desktop smoke)
//
// Options:
//   --follow        stream each step's output as well as writing the report
//   --base <ref>    also check committed changes since the merge base with
//                   <ref> (default: ARCHIVIST_CHECK_BASE, else origin/main
//                   when it exists)
//   --only <name>   run only steps whose name contains <name> (repeatable)
//
// Steps run in order and the command stops at the first failure. Every
// step must leave tracked files unchanged; a step that changes them fails.
// The summary lists skipped steps and skipped tests with their reasons.
// The full output is written to runtime/logs/check-<mode>.log.
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { logsDirectory } from "./runtime-paths.mjs";

const scriptPath = fileURLToPath(import.meta.url);
let root = path.resolve(path.dirname(scriptPath), "..");
const node = process.execPath;
const npm = process.platform === "win32" ? "npm.cmd" : "npm";

// Each "not ok" line in TAP output, with the error message under it.
function failureLines(output, limit = 20) {
  const lines = output.split("\n");
  const found = [];
  lines.forEach((line, index) => {
    if (!/^\s*not ok \d+ - /.test(line)) return;
    const window = lines.slice(index + 1, index + 40);
    const at = window.findIndex((next) => /^\s*error: /.test(next));
    // A multi-line error is a YAML block ("error: |-") with the text below.
    let message = at < 0 ? "" : window[at].trim().replace(/^error:\s*/, "");
    if (/^[|>]-?$/.test(message)) message = (window.slice(at + 1).find((next) => next.trim()) ?? "").trim();
    found.push(message ? `${line.trim()}\n    ${message}` : line.trim());
  });
  return found.slice(0, limit).join("\n");
}

const scriptTests = [
  "scripts/test-vendor-icons.mjs",
  "scripts/test-build-ide.mjs",
  "scripts/test-typography-audit.mjs",
  "scripts/test-doctor.mjs",
  "scripts/test-legacy-test-map.mjs",
  "scripts/test-native-config.mjs",
  "scripts/test-native-test.mjs",
  "scripts/test-app-launcher.mjs",
  "scripts/test-runtime-paths.mjs",
  "scripts/test-dev-profiles.mjs",
  "scripts/test-qml-services.mjs",
  "scripts/test-qml-masks.mjs",
  "scripts/test-ai-connection-panel.mjs",
  "scripts/test-welcome-flow.mjs",
  "scripts/test-explorer-open-folder.mjs",
  "scripts/test-compact-composer.mjs",
  "scripts/test-ide-instance.mjs",
  "scripts/test-contributor-guides.mjs",
  "scripts/test-layer-imports.mjs",
  "scripts/test-readme.mjs",
  "scripts/test-retrieval-boundary.mjs",
  "scripts/test-doc-commands.mjs",
  "scripts/test-governance.mjs",
  "scripts/dev/test.mjs",
  "scripts/dev/sources.test.mjs",
  "scripts/project/test.mjs",
  "scripts/test-explorer-tree.mjs",
  "scripts/test-workspace-assets.mjs",
  "scripts/test-check.mjs",
  "scripts/test-smoke.mjs",
  "scripts/test-compile-errors.mjs",
  "scripts/test-check-migrations.mjs",
  "scripts/test-diagnose-preparation.mjs",
  "scripts/test-harness-acceptance.mjs",
  "scripts/test-check-tutorials.mjs",
  "scripts/test-tutorial-player.mjs",
  "scripts/test-ci-scope.mjs",
  "scripts/test-verify.mjs",
];

// Each step: a name, the commands to run in order, and optionally a
// function deciding whether to skip it (returning the reason).
function steps(mode, options) {
  // Test hook: a JSON file of { name, commands } steps replaces the plan.
  if (process.env.ARCHIVIST_CHECK_PLAN) {
    const plan = JSON.parse(fs.readFileSync(process.env.ARCHIVIST_CHECK_PLAN, "utf8"));
    return [
      ...plan.map((step) => ({ ...step, commands: step.commands.map(([command, ...args]) => [command === "node" ? node : command, ...args]) })),
      { name: "Diff hygiene (working tree)", run: () => diffHygiene([]) },
      {
        name: "Diff hygiene (committed changes)",
        skip: () => committedBase(options).reason,
        run: () => diffHygiene([committedBase(options).mergeBase, "HEAD"]),
      },
    ];
  }

  const fast = [
    { name: "Node version", commands: [[node, "scripts/check-node-version.mjs"]] },
    { name: "IDE typecheck", commands: [[npm, "run", "check:ide", "-w", "frontend"]] },
    {
      // Fails only for missing managed npm tools; native language servers
      // are optional and reported in the log.
      name: "Language tools (npm tools required, native optional)",
      commands: [[node, "scripts/language-tools.mjs", "doctor"]],
    },
    {
      name: "Vendored icons",
      commands: [
        [node, "scripts/fetch-seti-theme.mjs"],
        [node, "scripts/vendor-icons.mjs", "--check"],
      ],
    },
    { name: "Typography", commands: [[node, "scripts/typography-audit.mjs", "--check"]] },
    {
      name: "Script tests",
      commands: [[node, "--test", "--test-reporter=tap", ...scriptTests.filter((file) => fs.existsSync(path.join(root, file)))]],
    },
    { name: "Observatory tests", commands: [[node, "--test", "--test-reporter=tap", ...globTests("scripts/observatory/test")]] },
    { name: "Chat workspace", commands: [[node, "scripts/test-chat-workspace.mjs"]] },
    { name: "Gravity wells", commands: [[node, "scripts/test-gravity-wells.mjs"]] },
    { name: "Migrations", commands: [[node, "scripts/check-migrations.mjs"]] },
    { name: "Tutorials", commands: [[node, "scripts/check-tutorials.mjs"]] },
    { name: "IDE production build", commands: [[node, "scripts/build-ide.mjs"]] },
    { name: "Diff hygiene (working tree)", run: () => diffHygiene([]) },
    {
      name: "Diff hygiene (committed changes)",
      skip: () => committedBase(options).reason,
      run: () => diffHygiene([committedBase(options).mergeBase, "HEAD"]),
    },
  ];
  // One build directory for the app and the tests, so nothing compiles twice.
  const native = [
    { name: "Native build and tests", commands: [[node, "scripts/native-test.mjs", "--with-app"]] },
    { name: "QML service metadata", commands: [[node, "scripts/qml-types.mjs", "--check", "--build-dir", "build/frontend-test"]] },
    { name: "Desktop smoke", commands: [[node, "scripts/smoke.mjs", "--build-dir", "build/frontend-test"]] },
  ];
  return mode === "pre-pr" ? [...fast, ...native] : fast;
}

function globTests(directory) {
  return fs.readdirSync(path.join(root, directory))
    .filter((name) => name.endsWith(".test.mjs"))
    .sort()
    .map((name) => path.posix.join(directory, name));
}

function git(args) {
  return spawnSync("git", args, { windowsHide: true, cwd: root, encoding: "utf8" });
}

let cachedBase;
function committedBase(options) {
  if (cachedBase) {
    return cachedBase;
  }
  const requested = options.base || process.env.ARCHIVIST_CHECK_BASE || "";
  const ref = requested || (git(["rev-parse", "--verify", "--quiet", "origin/main"]).status === 0 ? "origin/main" : "");
  if (!ref) {
    cachedBase = { reason: "no base branch: pass --base <ref> or fetch origin/main" };
    return cachedBase;
  }
  const mergeBase = git(["merge-base", ref, "HEAD"]);
  if (mergeBase.status !== 0) {
    cachedBase = { reason: `no merge base with ${ref} (shallow clone? fetch more history)` };
    return cachedBase;
  }
  cachedBase = { mergeBase: mergeBase.stdout.trim(), ref };
  return cachedBase;
}

function diffHygiene(range) {
  const commands = range.length > 0
    ? [["diff", "--check", ...range]]
    : [["diff", "--check"], ["diff", "--cached", "--check"]];
  let output = "";
  let status = 0;
  for (const args of commands) {
    const result = git(args);
    output += `$ git ${args.join(" ")}\n${result.stdout}${result.stderr}`;
    if (result.status !== 0) {
      status = 1;
    }
  }
  return { status, output };
}

function trackedState() {
  const status = git(["status", "--porcelain=v1", "--untracked-files=no"]).stdout;
  const diff = git(["diff", "--binary", "HEAD"]).stdout;
  return { status, diff };
}

function changedFiles(before, after) {
  const lines = (text) => new Set(text.split("\n").filter(Boolean));
  const a = lines(before.status);
  return [...lines(after.status)].filter((line) => !a.has(line)).map((line) => line.slice(3));
}

function runCommand(command, args, env, follow, log) {
  const display = [command, ...args].map((part) => (/\s/.test(part) ? `"${part}"` : part)).join(" ");
  log(`$ ${display}\n`);
  const childEnv = { ...process.env, ...env };
  // A check started from inside node --test must still get plain TAP.
  delete childEnv.NODE_TEST_CONTEXT;
  const result = spawnSync(command, args, {
    windowsHide: true,
    cwd: root,
    env: childEnv,
    encoding: "utf8",
    maxBuffer: 256 * 1024 * 1024,
    shell: process.platform === "win32" && command.endsWith(".cmd"),
  });
  const output = `${result.stdout ?? ""}${result.stderr ?? ""}`;
  if (follow) {
    process.stdout.write(output);
  }
  log(output);
  if (result.error) {
    log(`${result.error.message}\n`);
    return { status: 1, output: `${output}${result.error.message}\n` };
  }
  return { status: result.status ?? 1, output };
}

// Skipped tests in node --test TAP output and native-test's summary.
function skippedTests(stepName, output) {
  const skipped = [];
  for (const match of output.matchAll(/^\s*ok \d+ - (.+?) # SKIP ?(.*)$/gm)) {
    skipped.push({ step: stepName, name: match[1], reason: match[2] || "no reason given" });
  }
  for (const match of output.matchAll(/^\s+skipped: (.+?)(?: \((.*)\))?$/gm)) {
    skipped.push({ step: stepName, name: match[1], reason: match[2] || "no reason given" });
  }
  return skipped;
}

function parseArguments(argv) {
  const options = { mode: "", follow: false, base: "", only: [] };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "fast" || argument === "pre-pr") {
      options.mode = argument;
    } else if (argument === "--follow") {
      options.follow = true;
    } else if (argument === "--base" && argv[index + 1]) {
      options.base = argv[index + 1];
      index += 1;
    } else if (argument === "--root" && argv[index + 1]) {
      // Test hook: check another checkout.
      root = path.resolve(argv[index + 1]);
      index += 1;
    } else if (argument === "--only" && argv[index + 1]) {
      options.only.push(argv[index + 1].toLowerCase());
      index += 1;
    } else if (argument === "-h" || argument === "--help") {
      options.help = true;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
  }
  return options;
}

function main() {
  const options = parseArguments(process.argv.slice(2));
  if (options.help || !options.mode) {
    console.log(fs.readFileSync(scriptPath, "utf8").split("\n").slice(0, 17).map((line) => line.replace(/^\/\/ ?/, "")).join("\n"));
    return options.help ? 0 : 2;
  }

  const logDirectory = logsDirectory(root);
  fs.mkdirSync(logDirectory, { recursive: true });
  const reportPath = path.join(logDirectory, `check-${options.mode}.log`);
  const report = fs.openSync(reportPath, "w");
  const log = (text) => fs.writeSync(report, text);
  const relativeReport = path.relative(root, reportPath);

  const branch = git(["branch", "--show-current"]).stdout.trim();
  const commit = git(["rev-parse", "--short", "HEAD"]).stdout.trim();
  console.log(`Archivist ${options.mode} checks · ${branch || "detached"} @ ${commit} · ${process.platform}`);
  log(`Archivist ${options.mode} checks\nStarted: ${new Date().toISOString()}\nBranch: ${branch}\nCommit: ${commit}\nPlatform: ${process.platform} ${process.arch}\n`);

  const skippedSteps = [];
  const skipped = [];
  let selected = steps(options.mode, options);
  if (options.only.length > 0) {
    const unselected = selected.filter((step) => !options.only.some((part) => step.name.toLowerCase().includes(part)));
    for (const step of unselected) {
      skippedSteps.push({ name: step.name, reason: "not selected by --only" });
    }
    selected = selected.filter((step) => !unselected.includes(step));
  }

  for (const step of selected) {
    process.stdout.write(`${step.name.padEnd(56)}`);
    log(`\n\n===== ${step.name} =====\n`);

    const skipReason = step.skip?.();
    if (skipReason) {
      console.log(`SKIP (${skipReason})`);
      log(`SKIP: ${skipReason}\n`);
      skippedSteps.push({ name: step.name, reason: skipReason });
      continue;
    }

    const before = trackedState();
    let result = { status: 0, output: "" };
    if (step.run) {
      result = step.run();
      log(result.output);
      if (options.follow) {
        process.stdout.write(`\n${result.output}`);
      }
    } else {
      if (options.follow) {
        process.stdout.write("\n");
      }
      for (const [command, ...args] of step.commands) {
        const commandResult = runCommand(command, args, step.env ?? {}, options.follow, log);
        result = { status: commandResult.status, output: result.output + commandResult.output };
        if (commandResult.status !== 0) {
          break;
        }
      }
    }
    skipped.push(...skippedTests(step.name, result.output));

    const after = trackedState();
    const changed = before.status !== after.status || before.diff !== after.diff;

    if (result.status !== 0 || changed) {
      console.log("FAIL");
      if (changed) {
        const files = changedFiles(before, after);
        const message = `${step.name} changed tracked files${files.length > 0 ? `: ${files.join(", ")}` : ""}. Checks must leave the working tree unchanged.`;
        console.log(`\n${message}`);
        log(`\n${message}\n`);
      }
      const tail = result.output.trimEnd().split("\n").slice(-30).join("\n");
      if (tail && !options.follow) {
        // TAP puts a failure's name and its assertion far above the summary,
        // so a CI log with only the tail can't say which test failed.
        const failures = failureLines(result.output);
        if (failures) console.log(`\nFailed tests:\n${failures}`);
        console.log(`\nLast output lines:\n${tail}`);
      }
      console.log(`\nFull report: ${relativeReport}`);
      log(`\n===== RESULT =====\nFAIL at ${step.name}\nCompleted: ${new Date().toISOString()}\n`);
      fs.closeSync(report);
      return result.status !== 0 ? result.status : 1;
    }
    console.log("PASS");
  }

  const lines = [];
  if (skippedSteps.length > 0) {
    lines.push(`Skipped steps (${skippedSteps.length}):`);
    lines.push(...skippedSteps.map((step) => `  ${step.name}: ${step.reason}`));
  }
  if (skipped.length > 0) {
    lines.push(`Skipped tests (${skipped.length}):`);
    lines.push(...skipped.map((entry) => `  [${entry.step}] ${entry.name}: ${entry.reason}`));
  }
  if (lines.length > 0) {
    console.log(`\n${lines.join("\n")}`);
    log(`\n${lines.join("\n")}\n`);
  }
  console.log(`\n${options.mode.toUpperCase()} CHECKS PASSED\nFull report: ${relativeReport}`);
  log(`\n===== RESULT =====\nPASS\nCompleted: ${new Date().toISOString()}\n`);
  fs.closeSync(report);
  return 0;
}

// Run as a program, also through a symlinked path (Node resolves its own
// path, so compare real paths; macOS temp folders are symlinks).
if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  try {
    process.exitCode = main();
  } catch (error) {
    console.error(`check: ${error.message}`);
    process.exitCode = 2;
  }
}
