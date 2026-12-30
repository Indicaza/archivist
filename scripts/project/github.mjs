import { execFileSync } from "node:child_process";

export const repo = "Indicaza/archivist";
export const project = 'user(login:"Indicaza"){projectV2(number:2)';
export function gh(...args) {
  const result = execFileSync("gh", args, { encoding: "utf8", windowsHide: true, maxBuffer: 16_000_000, timeout: 45000 });
  return result.trim() && JSON.parse(result);
}

export function api(path, body) {
  return JSON.parse(execFileSync("gh", ["api", "-H", "X-GitHub-Api-Version: 2026-03-10", path, "--input", "-"],
    { input: JSON.stringify(body), encoding: "utf8", windowsHide: true, maxBuffer: 16_000_000, timeout: 45000 }));
}

export function graph(query, variables = {}) {
  return api("graphql", { query, variables }).data;
}

export function board() {
  const data = graph(`query{${project}{id title views(first:50){nodes{name}}
    fields(first:50){nodes{... on ProjectV2SingleSelectField{id name options{id name}}}}}}}`).user.projectV2;
  if (data?.title !== "Archivist Development") throw Error("Check project 2 and project scope");
  return { id: data.id, views: data.views.nodes.map(v => v.name),
    fields: Object.fromEntries(data.fields.nodes.filter(f => f.name).map(f => [f.name, f])) };
}
