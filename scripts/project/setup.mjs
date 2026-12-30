// Reconcile only missing resources. The live project is linked to Indicaza/archivist.
import { gh, graph, api, repo, board } from "./github.mjs";

const apply = process.argv.includes("--apply");
function ensure(exists, name, create) {
  if (exists) return;
  console.log(apply ? "Creating" : "Would create", name);
  if (apply) create();
}

const labels = {
  ready: "Acceptance and verification defined. Check dependencies before claiming",
  blocked: "External impediment. Explain in a comment",
  validation: "Hands-on evidence required before closing",
  epic: "Parent outcome spanning several changes",
  investigation: "Answer a question with reproducible evidence",
  debt: "Maintainability or infrastructure improvement",
};
for (const area of "dev chat knowledge attachments tools reliability forge workflow intelligence agents".split(" ")) {
  labels["area:" + area] = "Development area • " + area;
}
const existing = gh("api", "--paginate", "--slurp", `repos/${repo}/labels?per_page=100`).flat();
for (const [name, description] of Object.entries(labels)) {
  ensure(existing.some(l => l.name === name), name, () => api(`repos/${repo}/labels`,
    { name, description, color: name.startsWith("area:") ? "cee6f5" : name === "blocked" ? "b42038" : "426851" }));
}
const milestones = gh("api", "--paginate", "--slurp", `repos/${repo}/milestones?state=all&per_page=100`).flat();
for (const [i, outcome] of [
  "Native architecture and contributor foundation", "Daily usability and collaborative development",
  "Build Archivist inside Archivist", "Intelligence quality and agent reliability", "Private alpha", "Extension ecosystem",
].entries()) {
  const title = `M${i + 1} — ${outcome}`;
  ensure(milestones.some(m => m.title === title), title, () =>
    api(`repos/${repo}/milestones`, { title, state: i ? "open" : "closed" }));
}

const { fields, views } = board();
const statuses = ["Backlog", "Ready", "In progress", "Blocked", "In review", "Validation", "Done"];
const status = fields.Status;
const options = status.options.map(o => o.name);
if (statuses.some(s => !options.includes(s))) {
  if (options.join(",") !== "Todo,In Progress,Done") throw Error("Review custom Status options before proceeding");
  const count = graph('query{user(login:"Indicaza"){projectV2(number:2){items{totalCount}}}}').user.projectV2.items.totalCount;
  if (count) throw Error("Only initialize Status on an empty board");
  ensure(false, "Status options", () => graph(`mutation($input:UpdateProjectV2FieldInput!){
    updateProjectV2Field(input:$input){clientMutationId}}`, { input: { fieldId: status.id,
    singleSelectOptions: statuses.map((name, i) => ({ name, color: ["GRAY","BLUE","YELLOW","RED","PURPLE","ORANGE","GREEN"][i], description: name })) } }));
}
for (const [name, values] of [["Priority","P0,P1,P2,P3"], ["Effort","XS,S,M,L,XL"]]) {
  ensure(fields[name], name, () => gh("project", "field-create", "2", "--owner", "Indicaza", "--name", name,
    "--data-type", "SINGLE_SELECT", "--single-select-options", values, "--format", "json"));
}
for (const [name, layout, filter] of [
  ["Development board","board","is:open"], ["Ready for development","table","status:Ready no:assignee"],
  ["My assignments","table","assignee:@me is:open"], ["Blocked work","table","status:Blocked"],
  ["Awaiting review","table",'status:"In review"'], ["Milestone roadmap","roadmap","label:epic"],
  ["Technical debt","table","label:debt is:open"],
]) {
  ensure(views.includes(name), name, () => api("users/Indicaza/projectsV2/2/views", { name, layout, filter }));
}
