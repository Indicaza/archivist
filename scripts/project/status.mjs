import { references } from "../dev/github.mjs";

export function linked(issue, pr) {
  return issue.closedByPullRequestsReferences.nodes.some(p => p.id === pr.id)
    || pr.headRefName === "issue/" + issue.number || references(pr.body, issue.number);
}

export function status(issue, pulls) {
  if (issue.state === "CLOSED") return "Done";
  const labels = issue.labels.nodes.map(l => l.name);
  if (labels.includes("blocked") || issue.issueDependenciesSummary.blockedBy) return "Blocked";
  const active = pulls.filter(p => p.state === "OPEN");
  if (active.some(p => p.isDraft || p.reviewDecision === "CHANGES_REQUESTED" ||
      p.latestOpinionatedReviews?.nodes.some(r => r.state === "CHANGES_REQUESTED") ||
      ["FAILURE", "ERROR"].includes(p.commits.nodes[0]?.commit.statusCheckRollup?.state))) return "In progress";
  if (active.length) return "In review";
  if (labels.includes("validation")) return "Validation";
  if (issue.assignees.totalCount) return "In progress";
  return labels.includes("ready") && !labels.includes("epic") ? "Ready" : "Backlog";
}
