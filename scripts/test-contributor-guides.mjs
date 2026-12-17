// People and agents read the same rules (M1 11c): CONTRIBUTING.md for
// everyone, AGENTS.md for coding agents, CLAUDE.md only pointing at
// AGENTS.md, and the old devHandoff.md retired.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (file) => fs.readFileSync(path.join(root, file), "utf8");

const contributing = read("CONTRIBUTING.md");
const agents = read("AGENTS.md");
const claude = read("CLAUDE.md");

assert.match(claude, /^@AGENTS\.md$/m, "CLAUDE.md imports AGENTS.md");
assert.ok(claude.split("\n").filter((line) => line.trim().length > 0).length <= 5, "CLAUDE.md stays a pointer; put rules in AGENTS.md");
assert.match(agents, /\]\(CONTRIBUTING\.md/, "AGENTS.md links CONTRIBUTING.md");
assert.match(contributing, /\]\(AGENTS\.md/, "CONTRIBUTING.md links AGENTS.md");
for (const [name, text] of [["CONTRIBUTING.md", contributing], ["AGENTS.md", agents]]) {
  assert.match(text, /docs\/development\.md/, `${name} points to the runbook`);
  assert.match(text, /check:fast/, `${name} names the check to run`);
}

assert.ok(!fs.existsSync(path.join(root, "devHandoff.md")), "devHandoff.md was retired in M1 11c");
const qtContext = read("scripts/qt-context");
assert.ok(!qtContext.includes("devHandoff"), "scripts/qt-context bundles AGENTS.md, not devHandoff.md");
assert.match(qtContext, /"AGENTS\.md"/);
for (const file of ["README.md", "AGENTS.md", "CONTRIBUTING.md", "CLAUDE.md", "docs/development.md", "docs/platforms.md"]) {
  assert.ok(!read(file).includes("devHandoff"), `${file} still mentions devHandoff.md`);
}

console.log("Contributor guides OK.");
