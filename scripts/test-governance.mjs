import assert from "node:assert/strict";
import fs from "node:fs";
import { parse } from "yaml";

const read = path => fs.readFileSync(new URL("../" + path, import.meta.url), "utf8");
const yaml = path => parse(read(".github/" + path + ".yml"));
for (const doc of ["README", "VISION", "ROADMAP", "FEATURES", "GLOSSARY", "ARCHITECTURE", "project", "assistants", "engineering/README"]) {
  assert.match(read("docs/" + doc + ".md"), /^# /);
}
const decisions = fs.readdirSync(new URL("../docs/decisions/", import.meta.url)).filter(name => /^\d+.*\.md$/.test(name));
assert.ok(decisions.length);
for (const file of decisions) {
  assert.match(read("docs/decisions/" + file), /^Status: (Accepted|Rejected|Proposed|Superseded)$/m, file);
}
for (const task of ["onboarding", "triage", "plan-issue", "implement-issue", "verify", "review", "handoff"]) {
  const name = "archivist-" + task;
  const source = read(".agents/skills/" + name + "/SKILL.md").replaceAll("\r\n", "\n");
  const match = /^---\n([^]*?)\n---\n([^]+)$/.exec(source);
  assert.ok(match, name);
  const metadata = parse(match[1]);
  assert.equal(metadata.name, name);
  assert.ok(metadata.description?.trim());
  assert.match(match[2], /AGENTS\.md/);
}
for (const kind of ["feature", "bug", "investigation", "epic", "debt"]) {
  const form = yaml("ISSUE_TEMPLATE/" + kind);
  assert.ok(form.name && form.description && form.labels.length);
  assert.equal(new Set(form.body.map(item => item.id)).size, form.body.length);
  assert.ok(form.body.every(item => item.type === "textarea" && item.attributes.label));
  assert.ok(form.body.filter(item => item.validations?.required).length >= 2);
}
assert.match(read(".github/PULL_REQUEST_TEMPLATE.md"), /Tested commit/);
const ci = yaml("workflows/ci");
assert.deepEqual(ci.on.pull_request.branches, ["main"]);
assert.deepEqual(ci.permissions, { contents: "read" });
assert.equal(ci.jobs.result.if, "always()");
assert.deepEqual(ci.jobs.result.needs, ["scope", "portable", "native"]);
assert.match(ci.jobs.native.if, /workflow_dispatch/);
const project = yaml("workflows/project");
assert.ok(project.on.pull_request_target.types.includes("synchronize"));
assert.ok(project.on.issues.types.includes("reopened"));
assert.ok(project.on.schedule.length);
assert.match(project.jobs.reconcile.if, /ARCHIVIST_PROJECT_SYNC/);
assert.deepEqual(project.permissions, { contents: "read" });
const steps = project.jobs.reconcile.steps;
assert.equal(steps.length, 2);
assert.equal(steps[0].with.ref, "refs/heads/main");
assert.equal(steps[0].with["persist-credentials"], false);
assert.match(steps[0].uses, /^actions\/checkout@[a-f0-9]{40}$/);
assert.doesNotMatch(steps[1].run, /\$\{\{|npm|checkout/);
console.log("Decisions, skills, issue forms, PR template and workflows OK.");
