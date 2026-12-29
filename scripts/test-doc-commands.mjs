// The developer docs only name commands and files that exist (M1 11b).
//
// For README.md, the top-level guides and docs/*.md:
//   - every `npm run <script>` is a script in package.json (or, with
//     `-w frontend`, in frontend/package.json);
//   - every `node scripts/<file>` names a file that exists;
//   - every relative Markdown link points at a file or folder that exists,
//     with the exact case (so it also works on case-sensitive filesystems);
//   - every alias in development.md's "Everyday commands" table is a script.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const rootScripts = JSON.parse(fs.readFileSync(path.join(root, "package.json"), "utf8")).scripts;
const frontendScripts = JSON.parse(fs.readFileSync(path.join(root, "frontend/package.json"), "utf8")).scripts;

const docs = [
  ...["docs/engineering", "docs/decisions", ".agents/skills"].flatMap(dir =>
    fs.readdirSync(path.join(root, dir), { recursive: true }).filter(f => f.endsWith(".md")).map(f => dir + "/" + f)),
  "README.md",
  ...["CONTRIBUTING.md", "AGENTS.md", "CLAUDE.md"].filter((file) => fs.existsSync(path.join(root, file))),
  ...fs.readdirSync(path.join(root, "docs")).filter((file) => file.endsWith(".md")).map((file) => `docs/${file}`),
];

// True when `relative` exists under `base` with exactly this spelling.
function existsExactly(base, relative) {
  let current = base;
  for (const part of relative.split("/").filter((piece) => piece.length > 0 && piece !== ".")) {
    if (part === "..") {
      current = path.dirname(current);
      continue;
    }
    if (!fs.existsSync(current) || !fs.statSync(current).isDirectory()) return false;
    if (!fs.readdirSync(current).includes(part)) return false;
    current = path.join(current, part);
  }
  return fs.existsSync(current);
}

const problems = [];
for (const doc of docs) {
  const text = fs.readFileSync(path.join(root, doc), "utf8");
  const where = (index) => `${doc}:${text.slice(0, index).split("\n").length}`;

  for (const match of text.matchAll(/npm run ([a-z][\w:.-]*)((?: --?[\w-]+(?: [\w/.-]+)?)*)/g)) {
    const name = match[1];
    const inFrontend = /(^| )-w frontend\b/.test(match[2]);
    const scripts = inFrontend ? frontendScripts : rootScripts;
    if (!Object.hasOwn(scripts, name)) problems.push(`${where(match.index)}: npm run ${name} is not a script${inFrontend ? " in frontend/package.json" : ""}`);
  }

  for (const match of text.matchAll(/node (scripts\/[\w./-]+\.m?js)/g)) {
    // A command run at an old commit (legacy-backend.md) names files of that commit.
    const line = text.slice(text.lastIndexOf("\n", match.index) + 1, text.indexOf("\n", match.index));
    if (/\ba06ac6c\b/.test(line)) continue;
    if (!existsExactly(root, match[1])) problems.push(`${where(match.index)}: ${match[1]} does not exist`);
  }

  for (const match of text.matchAll(/\]\(([^)\s]+)\)/g)) {
    const target = match[1];
    if (/^[a-z]+:/i.test(target) || target.startsWith("#")) continue;
    const file = decodeURIComponent(target.split("#")[0]);
    if (!existsExactly(path.dirname(path.join(root, doc)), file)) problems.push(`${where(match.index)}: link to ${target} does not resolve`);
  }
}

// Aliases column of the command table.
const development = fs.readFileSync(path.join(root, "docs/development.md"), "utf8");
const table = development.slice(development.indexOf("## Everyday commands"), development.indexOf("\n## ", development.indexOf("## Everyday commands") + 5));
let aliasCount = 0;
for (const row of table.split("\n").filter((line) => line.startsWith("| ") && !line.startsWith("| Task") && !line.startsWith("| ---"))) {
  const cells = row.split(" | ");
  for (const alias of [...(cells[2] ?? "").matchAll(/`([a-z][\w:-]*)`/g)].map((match) => match[1])) {
    aliasCount += 1;
    if (!Object.hasOwn(rootScripts, alias)) problems.push(`docs/development.md: alias ${alias} is not a script`);
  }
}
assert.ok(aliasCount >= 8, "docs/development.md should list the command aliases");

assert.deepEqual(problems, [], "\n" + problems.join("\n"));
console.log(`Doc commands OK (${docs.length} files).`);
