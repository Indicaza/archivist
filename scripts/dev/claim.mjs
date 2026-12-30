import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import * as github from "./github.mjs";

export function git(...args) {
  const result = spawnSync("git", args, {
    encoding: "utf8", windowsHide: true, timeout: 60000,
    env: { ...process.env, GIT_TERMINAL_PROMPT: "0" },
  });
  if (result.status !== 0) throw new Error(`git ${args[0]} failed. Check repository access and local worktrees.`);
  return result.stdout.trim();
}

export function plan(issue) {
  if (!/^(?:https:\/\/github\.com\/|git@github\.com:|ssh:\/\/git@github\.com\/)Indicaza\/archivist(?:\.git)?\/?$/i.test(git("remote", "get-url", "origin"))) {
    throw new Error("Run claims in a direct clone of Indicaza/archivist with origin on github.com.");
  }
  const branch = `issue/${issue.number}`;
  const ref = `refs/heads/${branch}`;
  const existing = git("for-each-ref", "--format=%(refname)", ref).split("\n").includes(ref);
  if ((existing || issue.remoteBranch) && !issue.owners.length) {
    throw Error("Existing branch without an owner. Coordinate on the issue before resuming.");
  }
  if (existing) {
    const worktree = git("for-each-ref", "--format=%(worktreepath)", ref);
    if (worktree) {
      if (!fs.existsSync(worktree) || git("-C", worktree, "branch", "--show-current") !== branch)
        throw Error("Inspect git worktree list before resuming.");
      return { branch, worktree, reuse: true, local: true };
    }
  }
  const worktree = path.resolve("..", "archivist-worktrees", `issue-${issue.number}`);
  if (fs.existsSync(worktree)) throw Error("Existing directory. Inspect git worktree list.");
  return { branch, worktree, reuse: false, local: existing };
}

export function create({ worktree, branch, local }, sha) {
  if (local) git("worktree", "add", worktree, branch);
  else git("worktree", "add", "-b", branch, worktree, sha);
}

export function fetchBase(issue, target) {
  const name = issue.remoteBranch ? target.branch : "main";
  if (target.local && !issue.remoteBranch) return;
  const remote = "refs/remotes/origin/" + name;
  git("fetch", "--no-tags", "origin", `refs/heads/${name}:${remote}`);
  const sha = git("rev-parse", remote);
  if (issue.remoteBranch && sha !== issue.remoteSha) throw Error("Remote tip changed. Inspect before resuming.");
  if (target.local && git("merge-base", target.branch, sha) !== sha)
    throw Error("Local branch is behind or divergent. Review and reconcile it manually. No checkout changed.");
  return sha;
}

const operations = {
  ...github, plan, create, fetch: fetchBase,
  sync(number) {
    return spawnSync(process.execPath, ["scripts/project/sync.mjs", "--apply", "--issue", String(number)], {
      windowsHide: true, timeout: 120000, stdio: "ignore",
    }).status === 0;
  },
};

function check(issue, login, starting, requireOwner = false) {
  if (issue.owners.some(owner => owner.toLowerCase() !== login.toLowerCase())) {
    throw new Error(`Assignment conflict with ${issue.owners.join(", ")}. Coordinate on GitHub before working.`);
  }
  if (requireOwner && !issue.owners.length) throw new Error("Assignment was not confirmed. Check write access.");
  const resuming = starting && issue.owners.length;
  // An existing owner's own PR must not prevent resumption. Never guess at another branch.
  const ownPR = resuming && issue.remoteBranch && issue.pullBranches.length === 1
    && issue.pullBranches[0] === "issue/" + issue.number;
  const holds = issue.holds.filter(reason => !(ownPR && issue.pulls.includes(reason)));
  if (holds.length) throw Error("Unavailable: " + holds.join(", "));
  if (issue.remoteBranch && !issue.owners.length) throw Error("Existing remote work. Confirm ownership first.");
}

export function claim(number, options, ops = operations) {
  const first = ops.inspect(number);
  const login = options.assignee ? ops.collaborator(options.assignee) : first.viewer;
  const starting = !options.assignee;
  check(first, login, starting, options.resume);
  const target = starting ? ops.plan(first) : { assignmentOnly: true };
  if (options["dry-run"]) return { dryRun: true, login, ...target };

  const sha = starting ? ops.fetch(first, target) : null;
  function refresh(requireOwner) {
    const issue = ops.inspect(number);
    if (issue.viewer !== first.viewer) throw Error("GitHub identity changed. Check gh auth status.");
    if (issue.remoteSha !== first.remoteSha || issue.remoteBranch !== first.remoteBranch)
      throw Error("Remote branch changed. Inspect origin before retrying.");
    check(issue, login, starting, requireOwner);
    return issue;
  }
  const current = refresh(Boolean(first.owners.length));
  if (!current.owners.length) ops.assign(number, login);
  // GitHub only supports additive assignment, not compare-and-swap.
  refresh(true);
  const synced = ops.sync(number);
  if (starting && !target.reuse) ops.create(target, sha);
  return {
    login, ...target,
    project: synced ? "synced" : `Sync pending. Retry node scripts/project/sync.mjs --apply --issue ${number}`,
    issue: first.url, pulls: first.pulls,
    next: starting ? `In the worktree read AGENTS.md, then run npm run context -- ${number}.`
      : `Assignment only. Share the issue and npm run issue:resume -- ${number} with ${login}.`,
  };
}
