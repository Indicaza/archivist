import { spawnSync } from "node:child_process";
import { repo } from "../project/github.mjs";

export { repo };

function gh(...args) {
  const result = spawnSync("gh", ["api", "--hostname", "github.com", ...args], {
    encoding: "utf8", windowsHide: true, timeout: 30000, maxBuffer: 8 * 1024 * 1024,
    env: { ...process.env, GH_PROMPT_DISABLED: "1" },
  });
  if (result.error?.code === "ENOENT") throw new Error("Install GitHub CLI (gh) to connect.");
  if (result.status !== 0) {
    throw new Error("GitHub request failed. Check connectivity, gh auth status and repository permissions.");
  }
  return JSON.parse(result.stdout);
}

function query(fields, cursor) {
  const variables = cursor === undefined ? "" : "($cursor:String)";
  const query = `query${variables} {
    viewer { login }
    repository(owner:"Indicaza", name:"archivist") { ${fields} }
  }`;
  const { data, errors } = gh("graphql", "-f", `query=${query}`, ...(cursor ? ["-f", `cursor=${cursor}`] : []));
  if (errors?.length || !data?.repository) throw new Error("Incomplete GitHub response. Check repository access.");
  return data;
}

const issueFields = `
  number title state milestone { title }
  labels(first:50) { nodes { name } pageInfo { hasNextPage } }
  assignees(first:20) { nodes { login } pageInfo { hasNextPage } }
  blockedBy(first:50) { nodes { state url } pageInfo { hasNextPage } }
  issueDependenciesSummary { blockedBy }
  closedByPullRequestsReferences(first:50, includeClosedPrs:false) {
    nodes { url state } pageInfo { hasNextPage }
  }`;

function list(connection) {
  if (connection.pageInfo.hasNextPage) throw new Error("Too many links to inspect safely. Review on GitHub.");
  return connection.nodes;
}

function pages(fields, name) {
  const nodes = [];
  let cursor = null;
  do {
    const page = query(fields, cursor).repository[name];
    nodes.push(...page.nodes);
    cursor = page.pageInfo.hasNextPage ? page.pageInfo.endCursor : null;
  } while (cursor);
  return nodes;
}

// "Refs #N" preserves a human acceptance step after merge, unlike "Closes #N".
export function references(body, number) {
  const lines = body.split(/\r?\n/).filter(line => /\brefs\b/i.test(line));
  return lines.some(line => new RegExp(`(?:^|\\s|,|\\()(?:Indicaza/archivist)?#${number}\\b`, "i").test(line));
}

function openPRs() {
  return pages(`pullRequests(first:50, after:$cursor, states:OPEN) {
    nodes { body url headRefName } pageInfo { hasNextPage endCursor }
  }`, "pullRequests");
}

export function summarize(issue, prs) {
  const labels = list(issue.labels).map(item => item.name.toLowerCase());
  const owners = list(issue.assignees).map(item => item.login);
  const dependencies = list(issue.blockedBy).filter(item => item.state === "OPEN").map(item => item.url);
  const linked = list(issue.closedByPullRequestsReferences).filter(item => item.state === "OPEN");
  const referenced = prs.filter(pr => pr.headRefName === `issue/${issue.number}` || references(pr.body, issue.number));
  const pulls = [...new Set([...linked, ...referenced].map(item => item.url))];
  const holds = [
    ...(issue.state === "OPEN" ? [] : ["closed"]),
    ...(labels.includes("ready") ? [] : ["needs ready label"]),
    ...labels.filter(label => ["blocked", "validation", "epic"].includes(label)),
    ...(issue.issueDependenciesSummary?.blockedBy > dependencies.length ? ["additional unresolved dependency"] : []),
    ...dependencies, ...pulls,
  ];
  return {
    number: issue.number, title: issue.title, milestone: issue.milestone?.title,
    owners, labels, holds, available: !owners.length && !holds.length,
  };
}

export function backlog() {
  const issues = pages(`issues(first:25, after:$cursor, states:OPEN) {
    nodes { ${issueFields} } pageInfo { hasNextPage endCursor }
  }`, "issues");
  const prs = openPRs();
  return issues.map(issue => summarize(issue, prs));
}

export function inspect(number) {
  const prs = openPRs();
  const { viewer, repository } = query(`
    issue(number:${number}) { ${issueFields} body }
    ref(qualifiedName:"refs/heads/issue/${number}") { name }
  `);
  if (!repository.issue) throw new Error("Issue not found.");
  return {
    ...summarize(repository.issue, prs), body: repository.issue.body,
    viewer: viewer.login, remoteBranch: Boolean(repository.ref),
  };
}

export function assign(number, login) {
  // Add only. Replacing all assignees could silently evict a concurrent claimant.
  gh(`repos/${repo}/issues/${number}/assignees`, "-X", "POST", "-f", `assignees[]=${login}`);
}

export function collaborator(login) {
  return gh(`repos/${repo}/collaborators/${login}/permission`).user.login;
}
