import { parseArgs } from "node:util";
import { graph, board, gh, repo } from "./github.mjs";
import { linked, status } from "./status.mjs";

const { values } = parseArgs({ options: { apply: { type: "boolean" }, issue: { type: "string" } } });
if (values.issue !== undefined && !/^[1-9]\d*$/.test(values.issue)) throw Error("Expected a positive issue number");
const { id, fields } = board();

function pages(connection, selection) {
  const rows = [];
  let after = null;
  do {
    const response = graph(`query($after:String){repository(owner:"Indicaza",name:"archivist"){
      list:${connection}(first:40,after:$after${connection === "pullRequests" ? ",states:OPEN" : ""}){
        pageInfo{hasNextPage endCursor} nodes{${selection}}
      }}} `, { after }).repository.list;
    rows.push(...response.nodes);
    after = response.pageInfo.hasNextPage ? response.pageInfo.endCursor : null;
  } while (after);
  return rows;
}

const issues = pages("issues", `id number state updatedAt parent{number}
  labels(first:50){nodes{name} pageInfo{hasNextPage}} assignees{totalCount}
  issueDependenciesSummary{blockedBy}
  closedByPullRequestsReferences(first:50,includeClosedPrs:false){nodes{id} pageInfo{hasNextPage}}
  projectItems(first:50,includeArchived:true){pageInfo{hasNextPage} nodes{id isArchived project{id}
    fieldValueByName(name:"Status"){... on ProjectV2ItemFieldSingleSelectValue{name}}}}`);
const prs = pages("pullRequests", `id number body headRefName state isDraft reviewDecision latestOpinionatedReviews(first:50){nodes{state}}
  commits(last:1){nodes{commit{statusCheckRollup{state}}}}`);

function update(issue, item, next) {
  const option = fields.Status.options.find(o => o.name === next);
  if (!option) throw Error("Missing Status option " + next);
  const itemId = item?.id ?? graph(`mutation($input:AddProjectV2ItemByIdInput!){
    addProjectV2ItemById(input:$input){item{id}}}`,
  { input: { projectId: id, contentId: issue.id } }).addProjectV2ItemById.item.id;
  graph(`mutation($input:UpdateProjectV2ItemFieldValueInput!){
    updateProjectV2ItemFieldValue(input:$input){clientMutationId}}`,
  { input: { projectId: id, itemId, fieldId: fields.Status.id, value: { singleSelectOptionId: option.id } } });
}

if (values.issue && !issues.some(i => i.number === Number(values.issue))) throw Error("Issue not found");
for (const issue of issues) {
  if (values.issue && issue.number !== Number(values.issue)) continue;
  if ([issue.labels, issue.projectItems, issue.closedByPullRequestsReferences].some(c => c.pageInfo.hasNextPage)) {
    throw Error(`Too many relationships on #${issue.number}. Inspect manually.`);
  }
  const item = issue.projectItems.nodes.find(i => i.project.id === id);
  if (item?.isArchived || (!item && issue.state === "CLOSED")) {
    if (issue.state === "OPEN") console.warn("Restore archived issue", issue.number);
    continue;
  }
  const pulls = prs.filter(pr => linked(issue, pr));
  const next = status(issue, pulls);
  const current = item?.fieldValueByName?.name;
  if (current !== next) {
    console.log(values.apply ? "Sync" : "Preview", issue.number, current ?? "missing", "→", next);
    if (values.apply) update(issue, item, next);
  }
  if (issue.state === "CLOSED") continue;
  if (issue.issueDependenciesSummary.blockedBy) console.log("Check dependencies", issue.number);
  if (!issue.parent && !issue.labels.nodes.some(l => l.name === "epic")) console.log("Check parent", issue.number);
  if (issue.assignees.totalCount && Date.now() - Date.parse(issue.updatedAt) > 14 * 86400000)
    console.log("Check assignment", issue.number);
}
if (!values.issue) {
  for (const pr of prs) console.log("PR", pr.number, pr.isDraft ? "draft" : pr.reviewDecision || "check review",
    pr.commits.nodes[0]?.commit.statusCheckRollup?.state ?? "no checks",
    issues.some(i => linked(i, pr)) ? "linked" : "check links");
  for (const branch of gh("api", "--paginate", "--slurp", `repos/${repo}/branches?per_page=100`).flat()) {
    if (branch.name !== "main" && !prs.some(pr => pr.headRefName === branch.name))
      console.log("Branch without open PR", JSON.stringify(branch.name));
  }
}
