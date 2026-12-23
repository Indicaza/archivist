// Verifies one exact commit in a persistent worktree, with an incremental
// build, without touching this checkout's working tree. For agents and
// people checking a branch on a Mac or Windows PC (AGENTS.md#verify-on-a-machine).
//
//   node scripts/verify.mjs <commit|branch> [-R <regex>] [--full] [--slot <name>]
//
//   -R <regex>   run only matching native tests, building only their programs
//   --full       the app and all tests in one build directory, the QML type
//                check and the desktop smoke (what CI's native job runs)
//   --slot name  worktree to use (default "verify"); each slot keeps its own
//                build/ folder, so the next run of any commit rebuilds only
//                what changed
//
// The worktree lives next to this checkout, in ../archivist-worktrees/<slot>,
// and only one run uses a slot at a time (a second one is refused).
// It fetches origin, checks out the commit detached, confirms HEAD is that
// exact SHA, reinstalls npm packages only when package-lock.json changed,
// and runs builds and tests at low priority with no console windows. The
// log is runtime/logs/verify.log in the worktree; the last lines printed are
// the commit, the platform, each command with its time, and pass or fail.
import { spawn, spawnSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const scriptPath = fileURLToPath(import.meta.url);
const checkout = path.resolve(path.dirname(scriptPath), "..");
const npm = process.platform === "win32" ? "npm.cmd" : "npm";

export function parseArguments(argv) {
  const options = { ref: "", filter: "", full: false, slot: "verify" };
  for (let index = 0; index < argv.length; index += 1) {
    const argument = argv[index];
    if (argument === "--full") {
      options.full = true;
    } else if (argument === "-R" || argument === "--slot") {
      const value = argv[index + 1];
      if (!value) throw new Error(`${argument} needs a value.`);
      if (argument === "-R") options.filter = value;
      else options.slot = value;
      index += 1;
    } else if (!argument.startsWith("-") && !options.ref) {
      options.ref = argument;
    } else {
      throw new Error(`Unknown option: ${argument}`);
    }
  }
  if (!options.ref) throw new Error("Name the commit or branch to verify.");
  if (!/^[\w.-]+$/.test(options.slot)) throw new Error("--slot takes a plain name.");
  if (options.full && options.filter) throw new Error("--full runs every test; drop -R or --full.");
  return options;
}

// What to run in the worktree, in order.
export function plan(options) {
  const node = process.execPath;
  if (!options.full) {
    return [[node, "scripts/native-test.mjs", ...(options.filter ? ["-R", options.filter] : [])]];
  }
  return [
    [npm, "run", "build:ide:cached"],
    [node, "scripts/native-test.mjs", "--with-app"],
    [node, "scripts/qml-types.mjs", "--check", "--build-dir", "build/frontend-test"],
    [node, "scripts/smoke.mjs", "--build-dir", "build/frontend-test"],
  ];
}

function git(args, cwd = checkout) {
  const result = spawnSync("git", args, { cwd, encoding: "utf8", windowsHide: true });
  if (result.status !== 0) {
    throw new Error(`git ${args.join(" ")}: ${(result.stderr || result.stdout).trim()}`);
  }
  return result.stdout.trim();
}

// Runs a command at low priority without a console window, teeing its
// output to the log. Resolves to its exit status.
function run(command, args, cwd, log) {
  return new Promise((resolve) => {
    log(`\n$ ${[path.basename(command), ...args].join(" ")}\n`);
    const child = spawn(command, args, {
      cwd,
      windowsHide: true,
      shell: process.platform === "win32" && command.endsWith(".cmd"),
      env: { ...process.env, QT_QPA_PLATFORM: process.env.QT_QPA_PLATFORM ?? "offscreen" },
    });
    try {
      os.setPriority(child.pid, os.constants.priority.PRIORITY_BELOW_NORMAL);
    } catch {
      // Not permitted here: run at normal priority.
    }
    child.stdout.on("data", (chunk) => log(chunk.toString()));
    child.stderr.on("data", (chunk) => log(chunk.toString()));
    child.on("error", (error) => {
      log(`${error.message}\n`);
      resolve(1);
    });
    child.on("close", (code) => resolve(code ?? 1));
  });
}

function hash(file) {
  try {
    return crypto.createHash("sha256").update(fs.readFileSync(file)).digest("hex");
  } catch {
    return "";
  }
}

// One run per slot at a time: two sessions sharing a worktree would check
// out over each other's build. A lock left by a process that has exited is
// taken over. Returns a function that releases it.
export function lockSlot(lockFile, pid = process.pid) {
  fs.mkdirSync(path.dirname(lockFile), { recursive: true });
  for (let attempt = 0; attempt < 2; attempt += 1) {
    try {
      fs.writeFileSync(lockFile, String(pid), { flag: "wx" });
      return () => fs.rmSync(lockFile, { force: true });
    } catch (error) {
      if (error.code !== "EEXIST") throw error;
      const owner = Number.parseInt(fs.readFileSync(lockFile, "utf8"), 10);
      let alive = false;
      try {
        process.kill(owner, 0);
        alive = true;
      } catch (probe) {
        alive = probe.code === "EPERM";
      }
      if (alive) {
        throw new Error(`slot ${path.basename(lockFile, ".lock")} is in use by process ${owner}; pass --slot <name> to verify in another worktree.`);
      }
      fs.rmSync(lockFile, { force: true });
    }
  }
  throw new Error(`could not lock ${lockFile}`);
}

async function main() {
  const options = parseArguments(process.argv.slice(2));
  const worktree = path.resolve(checkout, "..", "archivist-worktrees", options.slot);
  const release = lockSlot(`${worktree}.lock`);
  try {
    return await verify(options, worktree);
  } finally {
    release();
  }
}

async function verify(options, worktree) {

  git(["fetch", "--quiet", "origin"]);
  // A branch name means origin's copy, so a stale local branch never wins.
  let sha;
  try {
    sha = git(["rev-parse", "--verify", "--quiet", `origin/${options.ref}^{commit}`]);
  } catch {
    sha = git(["rev-parse", "--verify", `${options.ref}^{commit}`]);
  }
  if (fs.existsSync(path.join(worktree, ".git"))) {
    if (git(["status", "--porcelain", "--untracked-files=no"], worktree)) {
      throw new Error(`${worktree} has uncommitted changes; verify will not overwrite them.`);
    }
    git(["checkout", "--quiet", "--detach", sha], worktree);
  } else {
    fs.mkdirSync(path.dirname(worktree), { recursive: true });
    git(["worktree", "add", "--quiet", "--detach", worktree, sha]);
  }
  const head = git(["rev-parse", "HEAD"], worktree);
  if (head !== sha) {
    throw new Error(`worktree HEAD is ${head}, expected ${sha}`);
  }

  const logDirectory = path.join(worktree, "runtime", "logs");
  fs.mkdirSync(logDirectory, { recursive: true });
  const logFile = path.join(logDirectory, "verify.log");
  const stream = fs.createWriteStream(logFile);
  const log = (text) => stream.write(text);
  const platform = `${process.platform} ${os.release()} ${process.arch}`;
  log(`verify ${sha} on ${platform}\n`);

  const steps = [];
  const lockHash = hash(path.join(worktree, "package-lock.json"));
  const stamp = path.join(worktree, "node_modules", ".archivist-lock-hash");
  if (!fs.existsSync(stamp) || fs.readFileSync(stamp, "utf8") !== lockHash) {
    steps.push([npm, "ci", "--no-audit", "--no-fund"]);
  }
  steps.push(...plan(options));

  const results = [];
  let ok = true;
  for (const [command, ...args] of steps) {
    const started = Date.now();
    const status = await run(command, args, worktree, log);
    const label = [path.basename(command), ...args].join(" ").replace(/^node(\.exe)? /, "node ");
    results.push({ label, status, seconds: Math.round((Date.now() - started) / 1000) });
    if (args[0] === "ci" && status === 0) {
      fs.writeFileSync(stamp, lockHash);
    }
    if (status !== 0) {
      ok = false;
      break;
    }
  }
  await new Promise((resolve) => stream.end(resolve));

  const text = fs.readFileSync(logFile, "utf8");
  const summary = text.match(/^Native tests: .*$/m)?.[0];
  const failures = [...text.matchAll(/^ {2}failed: .*$/gm)].map((match) => match[0]);
  console.log(`verify ${sha}`);
  console.log(`platform ${platform}`);
  console.log(`worktree ${worktree}`);
  for (const result of results) {
    console.log(`${result.status === 0 ? "PASS" : "FAIL"} ${String(result.seconds).padStart(5)} s  ${result.label}`);
  }
  if (summary) console.log(summary);
  failures.forEach((line) => console.log(line));
  if (!ok) {
    console.log(`\nLast output:\n${text.trimEnd().split("\n").slice(-40).join("\n")}`);
  }
  console.log(`log ${logFile}`);
  console.log(ok ? "VERIFY PASSED" : "VERIFY FAILED");
  return ok ? 0 : 1;
}

if (process.argv[1] && fs.realpathSync(path.resolve(process.argv[1])) === fs.realpathSync(scriptPath)) {
  main().then((code) => {
    process.exitCode = code;
  }, (error) => {
    console.error(`verify: ${error.message}`);
    process.exitCode = 1;
  });
}
