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
  if (existing && issue.owners.length) {
    const worktree = git("for-each-ref", "--format=%(worktreepath)", ref);
    if (worktree && fs.existsSync(worktree) && git("-C", worktree, "branch", "--show-current") === branch) {
      return { branch, worktree, reuse: true };
    }
  }
  const worktree = path.resolve("..", "archivist-worktrees", `issue-${issue.number}`);
  if (existing || issue.remoteBranch || fs.existsSync(worktree)) {
    throw new Error(`Existing branch or directory for ${branch}. Inspect git worktree list and origin before resuming.`);
  }
  return { branch, worktree, reuse: false };
}

export function create({ worktree, branch }, sha) {
  git("worktree", "add", "-b", branch, worktree, sha);
}

const operations = {
  ...github, plan, create,
  fetch() {
    git("fetch", "--no-tags", "origin", "refs/heads/main:refs/remotes/origin/main");
    return git("rev-parse", "refs/remotes/origin/main");
  },
  sync(number) {
    return spawnSync(process.execPath, ["scripts/project/sync.mjs", "--apply", "--issue", String(number)], {
      windowsHide: true, timeout: 120000, stdio: "ignore",
    }).status === 0;
  },
};

function check(issue, login, requireOwner = false) {
  if (issue.holds.length) throw new Error(`Unavailable: ${issue.holds.join(", ")}.`);
  if (issue.owners.some(owner => owner.toLowerCase() !== login.toLowerCase())) {
    throw new Error(`Assignment conflict with ${issue.owners.join(", ")}. Coordinate on GitHub before working.`);
  }
  if (requireOwner && !issue.owners.length) throw new Error("Assignment was not confirmed. Check write access.");
}

export function claim(number, options, ops = operations) {
  const first = ops.inspect(number);
  const login = options.assignee ? ops.collaborator(options.assignee) : first.viewer;
  check(first, login);
  const target = ops.plan(first);
  if (options["dry-run"]) return { dryRun: true, login, ...target };

  const sha = target.reuse ? null : ops.fetch();
  const current = ops.inspect(number);
  check(current, login);
  if (!target.reuse && current.remoteBranch) throw new Error("A branch appeared during preflight. Inspect origin.");
  if (current.viewer !== first.viewer) throw new Error("GitHub identity changed. Retry after checking gh auth status.");
  if (!current.owners.length) ops.assign(number, login);
  // GitHub does not offer a conditional assignee add. Never undo a competing claim.
  check(ops.inspect(number), login, true);
  const synced = ops.sync(number);
  if (!target.reuse) ops.create(target, sha);
  return {
    login, ...target,
    project: synced ? "synced" : `Sync pending. Retry node scripts/project/sync.mjs --apply --issue ${number}`,
    next: `In the worktree, read AGENTS.md and run npm run issue -- ${number}, then npm run context -- ${number}.`,
  };
}
