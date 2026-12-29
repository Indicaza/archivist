import test from "node:test";
import assert from "node:assert/strict";
import { linked, status } from "./status.mjs";

const issue = { number: 2, state: "OPEN", labels: { nodes: [] }, assignees: { totalCount: 0 },
  closedByPullRequestsReferences: { nodes: [{ id: "native" }] }, issueDependenciesSummary: { blockedBy: 0 } };
const pr = { state: "OPEN", body: "Refs #2, #3", commits: { nodes: [] } };
test("links are exact and support several issues", () => {
  assert.ok(linked(issue, pr));
  assert.ok(linked({ ...issue, number: 3 }, pr));
  assert.ok(linked(issue, { body: "", id: "native" }));
  assert.ok(!linked(issue, { body: "Refs #22" }));
});
test("recompute from live facts on reopen, retry or competing events", () => {
  const labeled = (...labels) => ({ ...issue, labels: { nodes: labels.map(name => ({ name })) } });
  assert.equal(status(issue, []), "Backlog");
  assert.equal(status(labeled("ready"), []), "Ready");
  assert.equal(status(labeled("ready", "blocked"), [pr]), "Blocked");
  assert.equal(status({ ...issue, issueDependenciesSummary: { blockedBy: 1 } }, [pr]), "Blocked");
  assert.equal(status({ ...issue, assignees: { totalCount: 1 } }, []), "In progress");
  assert.equal(status(issue, [pr, pr]), "In review");
  for (const change of [{ isDraft: true }, { latestOpinionatedReviews: { nodes: [{ state: "CHANGES_REQUESTED" }] } }, { reviewDecision: "CHANGES_REQUESTED" },
    { commits: { nodes: [{ commit: { statusCheckRollup: { state: "FAILURE" } } }] } }])
    assert.equal(status(issue, [pr, { ...pr, ...change }]), "In progress");
  assert.equal(status(labeled("validation"), []), "Validation");
  assert.equal(status({ ...issue, state: "CLOSED" }, [pr]), "Done");
});
