import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { claim, create, git, plan } from "./claim.mjs";
import { backlog, references, summarize } from "./github.mjs";

const connection = (...nodes) => ({ nodes, pageInfo: { hasNextPage: false } });
const raw = {
  number: 71, state: "OPEN", labels: connection({ name: "Ready" }),
  assignees: connection(), blockedBy: connection(), closedByPullRequestsReferences: connection(),
};

test("only ready, open, unowned, unblocked issues without active PRs qualify", () => {
  const open = { state: "OPEN", url: "blocked" };
  assert.equal(summarize(raw, []).available, true);
  for (const change of [
    { state: "CLOSED" }, { labels: connection() },
    { labels: connection({ name: "ready" }, { name: "blocked" }) },
    { labels: connection({ name: "ready" }, { name: "validation" }) },
    { assignees: connection({ login: "other" }) }, { blockedBy: connection(open) },
    { issueDependenciesSummary: { blockedBy: 1 } },
    { closedByPullRequestsReferences: connection(open) },
  ]) assert.equal(summarize({ ...raw, ...change }, []).available, false);
  assert.equal(summarize({ ...raw, blockedBy: connection({ state: "CLOSED" }) }, []).available, true);
  assert.equal(summarize(raw, [{ body: "Refs #71", url: "pr" }]).available, false);
  assert.equal(summarize(raw, [{ body: "", headRefName: "issue/71", url: "pr" }]).available, false);
  assert.throws(() => summarize({ ...raw, labels: { pageInfo: { hasNextPage: true } } }, []), /Too many/);
});

test("manual PR references allow multiple local links and reject unrelated numbers", () => {
  assert.ok(references("Refs #4, #71", 71));
  assert.ok(references("refs Indicaza/archivist#71", 71));
  assert.ok(!references("Refs #710, other/repo#71", 71));
});

function fixture(overrides = {}) {
  const calls = [];
  const issue = { ...summarize(raw, []), viewer: "alice" };
  return {
    calls, issue,
    inspect: () => issue,
    plan: () => ({ branch: "issue/71" }),
    fetch: () => "abc",
    assign(number, login) {
      calls.push([number, login]);
      issue.owners.push(login);
    },
    sync() { calls.push("sync"); return true; },
    create() { calls.push("create"); },
    ...overrides,
  };
}

test("dry run and read-only access leave the checkout alone", () => {
  const ops = fixture({ assign() { throw new Error("read only"); } });
  assert.equal(claim(71, { "dry-run": true }, ops).login, "alice");
  assert.throws(() => claim(71, {}, ops), /read only/);
  assert.deepEqual(ops.calls, []);
});

test("default viewer and explicit collaborator, no replacement", () => {
  const ops = fixture();
  claim(71, {}, ops);
  assert.deepEqual(ops.calls, [[71, "alice"], "sync", "create"]);
  assert.throws(() => claim(71, { assignee: "bob" }, { ...ops, collaborator: name => name }), /conflict/);
  const other = fixture({ collaborator: name => name });
  claim(71, { assignee: "bob" }, other);
  assert.deepEqual(other.calls[0], [71, "bob"]);
});

test("race before or during assignment stops before starting work", () => {
  const before = fixture({ fetch() { this.issue.owners.push("bob"); } });
  assert.throws(() => claim(71, {}, before), /conflict/);
  assert.deepEqual(before.calls, []);
  const during = fixture({ assign() { this.issue.owners.push("bob", "alice"); } });
  assert.throws(() => claim(71, {}, during), /conflict/);
  assert.deepEqual(during.issue.owners, ["bob", "alice"]);
  assert.deepEqual(during.calls, []);
  assert.throws(() => claim(71, {}, fixture({ assign() {} })), /not confirmed/);
});

test("retries after interruption preserve assignment and tolerate missing project scope", () => {
  const ops = fixture({ sync: () => false });
  assert.throws(() => claim(71, {}, { ...ops, create() { throw new Error("interrupted"); } }), /interrupted/);
  assert.match(claim(71, {}, ops).project, /pending/);
  assert.deepEqual(ops.calls, [[71, "alice"], "create"]);
});

test("worktrees use an exact base, reject collisions and resume without touching edits", () => {
  const original = process.cwd();
  const temp = fs.mkdtempDisposableSync(path.join(os.tmpdir(), "archivist-claim-"));
  try {
    fs.mkdirSync(path.join(temp.path, "clone"));
    process.chdir(path.join(temp.path, "clone"));
    git("init", "-b", "main");
    git("-c", "user.name=Test", "-c", "user.email=test@example.invalid", "-c", "commit.gpgsign=false", "commit", "--allow-empty", "-m", "base");
    git("remote", "add", "origin", "https://github.com/Indicaza/archivist.git");
    const issue = fixture().issue;
    const target = plan(issue);
    const base = git("rev-parse", "HEAD");
    create(target, base);
    assert.equal(git("-C", target.worktree, "rev-parse", "HEAD"), base);
    assert.throws(() => plan(issue), /Existing/);
    fs.writeFileSync(path.join(target.worktree, "keep"), "edits");
    issue.owners = ["alice"];
    const resumed = plan(issue);
    assert.equal(resumed.reuse, true);
    assert.equal(fs.readFileSync(path.join(resumed.worktree, "keep"), "utf8"), "edits");
    assert.equal(git("branch", "--show-current"), "main");
  } finally {
    process.chdir(original);
    temp.remove();
  }
});

test("missing gh does not silently produce an empty backlog", () => {
  const previous = process.env.PATH;
  try {
    process.env.PATH = "";
    assert.throws(() => backlog(), /GitHub CLI/);
  } finally {
    process.env.PATH = previous;
  }
});

function cli(...args) {
  return spawnSync(process.execPath, ["scripts/dev/cli.mjs", ...args], {
    encoding: "utf8", windowsHide: true, env: { ...process.env, GH_TOKEN: "secret-sentinel" },
  });
}

test("offline and handoff output exclude credentials and reject invalid input before any request", () => {
  const result = cli("onboard", "--offline", "--json");
  assert.equal(result.status, 0, result.stderr);
  assert.equal(JSON.parse(result.stdout).github, "offline by request");
  assert.ok(!result.stdout.includes("secret-sentinel"));
  assert.equal(JSON.parse(cli("handoff", "71", "--json").stdout).verification, "");
  assert.notEqual(cli("claim", "-1").status, 0);
  assert.notEqual(cli("claim", "71", "--assignee", "../bad").status, 0);
});
