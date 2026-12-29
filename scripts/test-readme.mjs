// The README's first screen says what Archivist is and how to start, and
// links to the guides that hold the detail (M1 12a). Every relative link
// with an #anchor must name a heading that exists in its target.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const readme = fs.readFileSync(path.join(root, "README.md"), "utf8");

// GitHub's heading anchors: lower case, punctuation dropped, spaces to dashes.
export function anchorFor(heading) {
  return heading
    .trim()
    .toLowerCase()
    .replace(/[`*_]/g, "")
    .replace(/[^\p{L}\p{N}\s-]/gu, "")
    .replace(/\s/g, "-");
}

function anchorsIn(file) {
  const text = fs.readFileSync(file, "utf8").replace(/```[\s\S]*?```/g, "");
  return new Set([...text.matchAll(/^#{1,6}\s+(.+?)\s*#*\s*$/gm)].map((match) => anchorFor(match[1])));
}

assert.equal(anchorFor("Quick start"), "quick-start");
assert.equal(anchorFor("What `npm run dev` does!"), "what-npm-run-dev-does");

const lines = readme.split("\n").length;
assert.ok(lines <= 120, `README.md is ${lines} lines; keep detail in docs/ and link to it`);

const headings = [...readme.matchAll(/^## (.+)$/gm)].map((match) => match[1]);
for (const heading of ["Where it runs", "Run Archivist", "Explore with AI", "Contribute", "Learn more"]) {
  assert.ok(headings.includes(heading), `README.md needs a "${heading}" section`);
}
// The product description comes before any setup.
const firstSection = readme.indexOf("\n## ");
const introduction = readme.slice(0, firstSection);
assert.match(introduction, /Archivist is [^.!?\n]*\bworkspace\b/i);
for (const term of [/\blocal-first\b/i, /\bAI\b/, /\bdesktop\b/i]) {
  assert.match(introduction, term, "Describe the product and where it runs before setup");
}
assert.match(introduction, /src="\.\/assets\/Mnemosyne\.png"/);
assert.ok(fs.existsSync(path.join(root, "assets/Mnemosyne.png")));

for (const system of ["macOS", "Ubuntu", "Windows"]) {
  assert.match(readme, new RegExp(`^\\| ${system}[^|]*\\| .+ \\|$`, "m"), `the platform table has a ${system} row`);
}
for (const command of ["npm ci", "npm run doctor", "npm run dev", "npm run check:fast", "npm run test:native"]) {
  assert.ok(readme.includes(command), `README.md shows \`${command}\``);
}
for (const target of ["docs/README.md", "docs/FEATURES.md", "docs/ROADMAP.md", "docs/ARCHITECTURE.md", "CONTRIBUTING.md", "AGENTS.md", "docs/development.md#troubleshooting", "docs/platforms.md"]) {
  assert.ok(readme.includes(`](${target})`), `README.md links to ${target}`);
}
assert.match(introduction, /pre-alpha/i, "State maturity before setup");
assert.ok(readme.indexOf("## Explore with AI") < readme.indexOf("## Run Archivist"));
const explore = readme.split("## Explore with AI")[1].split("\n## ")[0];
assert.match(explore, /^> .*AGENTS\.md/m, "Offer a prompt that works with repository access alone");
assert.match(explore, /docs\/VISION\.md/);
const contribute = readme.split("## Contribute")[1].split("\n## ")[0];
assert.ok(contribute.includes("https://github.com/Indicaza/archivist/issues"));
assert.ok(contribute.includes("docs/project.md"));
// The retired Express backend and its commands stay out.
assert.doesNotMatch(readme, /\bExpress\b|npm start\b|backend\/server/i, "README.md mentions the retired Express backend");

const problems = [];
for (const match of readme.matchAll(/\]\(([^)\s]+)\)/g)) {
  const [target, anchor] = match[1].split("#");
  if (/^[a-z]+:/i.test(target) || !anchor) continue;
  const file = path.join(root, target || "README.md");
  if (!fs.existsSync(file)) continue; // test-doc-commands reports missing files
  if (!anchorsIn(file).has(anchor)) problems.push(`${match[1]}: no heading #${anchor}`);
}
assert.deepEqual(problems, [], "README.md links to anchors that don't exist");

console.log(`README test: PASS (${lines} lines, ${headings.length} sections)`);
