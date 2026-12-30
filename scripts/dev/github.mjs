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
  number title url state parent { number title } milestone { title }
  labels(first:50) { nodes { name } pageInfo { hasNextPage } }
  assignees(first:20) { nodes { login } pageInfo { hasNextPage } }
  blockedBy(first:50) { nodes { state url } pageInfo { hasNextPage } }
  issueDependenciesSummary { blockedBy }
  closedByPullRequestsReferences(first:50, includeClosedPrs:false) {
    nodes { url state headRefName } pageInfo { hasNextPage }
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

// The private project is optional. Only expose fields for this repository.
export function readCards(load = () => gh("--paginate", "--slurp", "graphql", "-f", `query=query($endCursor:String){
  user(login:"Indicaza"){projectV2(number:2){items(first:80,after:$endCursor){
    pageInfo{hasNextPage endCursor}
    nodes{content{... on Issue{number repository{nameWithOwner}}}
      priority:fieldValueByName(name:"Priority"){... on ProjectV2ItemFieldSingleSelectValue{name}}
      effort:fieldValueByName(name:"Effort"){... on ProjectV2ItemFieldSingleSelectValue{name}}
      status:fieldValueByName(name:"Status"){... on ProjectV2ItemFieldSingleSelectValue{name}}
    }}}}}`)) {
  const cards = new Map();
  try {
    for (const page of load()) {
      for (const card of page.data.user.projectV2.items.nodes) {
        if (card.content?.repository?.nameWithOwner === repo) cards.set(card.content.number, {
          priority: card.priority?.name, effort: card.effort?.name, projectStatus: card.status?.name,
        });
      }
    }
  } catch {
    return new Map(); // Missing scope or private board. Never infer priority from labels.
  }
  return cards;
}

export function summarize(issue, prs, branches = new Set()) {
  const labels = list(issue.labels).map(item => item.name.toLowerCase());
  const owners = list(issue.assignees).map(item => item.login);
  const dependencies = list(issue.blockedBy).filter(item => item.state === "OPEN").map(item => item.url);
  const linked = list(issue.closedByPullRequestsReferences).filter(item => item.state === "OPEN");
  const referenced = prs.filter(pr => pr.headRefName === `issue/${issue.number}` || references(pr.body, issue.number));
  const pulls = [...new Set([...linked, ...referenced].map(item => item.url))];
  const branch = "issue/" + issue.number;
  const remoteBranch = branches.has(branch);
  const pullBranches = [...new Set([...linked, ...referenced].map(p => p.headRefName).filter(Boolean))];
  const holds = [
    ...(issue.state === "OPEN" ? [] : ["closed"]),
    ...(labels.includes("ready") ? [] : ["needs ready label"]),
    ...labels.filter(label => ["blocked", "validation", "epic"].includes(label)),
    ...(issue.issueDependenciesSummary?.blockedBy > dependencies.length ? ["additional unresolved dependency"] : []),
    ...dependencies, ...pulls,
  ];
  return {
    number: issue.number, title: issue.title, milestone: issue.milestone?.title,
    url: issue.url, parent: issue.parent?.number, labels, owners, holds, dependencies, pulls, pullBranches,
    remoteBranch, branch: remoteBranch ? branch : null,
    available: !owners.length && !holds.length && !remoteBranch,
  };
}

export function backlog() {
  const issues = pages(`issues(first:25, after:$cursor, states:OPEN) {
    nodes { ${issueFields} } pageInfo { hasNextPage endCursor }
  }`, "issues");
  const prs = openPRs();
  const branches = new Set(pages(`refs(refPrefix:"refs/heads/", first:100, after:$cursor) {
    nodes { name } pageInfo { hasNextPage endCursor }
  }`, "refs").map(ref => ref.name));
  const cards = readCards();
  return rank(issues.map(issue => ({ ...summarize(issue, prs, branches), ...cards.get(issue.number) })));
}

export function rank(rows) {
  const sizes = ["XS", "S", "M", "L", "XL", undefined];
  for (const row of rows) {
    row.overlap = rows.filter(other => other !== row && (other.owners.length || other.pulls.length || other.remoteBranch)
      && other.labels.some(label => label.startsWith("area:") && row.labels.includes(label))).map(other => other.number);
  }
  return rows.sort((a, b) => (a.priority ?? "Z").localeCompare(b.priority ?? "Z", "en", { numeric: true })
    || a.overlap.length - b.overlap.length || sizes.indexOf(a.effort) - sizes.indexOf(b.effort) || a.number - b.number);
}

export function inspect(number) {
  const prs = openPRs();
  const { viewer, repository } = query(`
    issue(number:${number}) { ${issueFields} body comments(last:5){nodes{url body}} }
    ref(qualifiedName:"refs/heads/issue/${number}") { name target{oid} }
  `);
  if (!repository.issue) throw new Error("Issue not found.");
  return {
    ...summarize(repository.issue, prs, new Set([repository.ref?.name])), body: repository.issue.body,
    comments: repository.issue.comments.nodes, remoteSha: repository.ref?.target.oid,
    viewer: viewer.login, remoteBranch: Boolean(repository.ref),
  };
}

export function assign(number, login) {
  // Add only. Replacing all assignees could silently evict a concurrent claimant.
  gh(`repos/${repo}/issues/${number}/assignees`, "-X", "POST", "-f", `assignees[]=${login}`);
}

export function collaborator(login) {
  const result = gh(`repos/${repo}/collaborators/${login}/permission`);
  if (!result.permission || result.permission === "none") throw Error("No collaborator access");
  return result.user.login;
}
