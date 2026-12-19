// Keeps docs/legacy-test-map.md honest (M1 7a): every native test it names
// as an owner exists, every gap and "not retained" number is used once in
// the behaviour tables, and every gap is listed in the summary for 7b.
//
//   node --test scripts/test-legacy-test-map.mjs
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const map = fs.readFileSync(path.join(root, "docs", "legacy-test-map.md"), "utf8");
const testsDirectory = path.join(root, "frontend", "tests");

const [tables, summary] = map.split("## Gaps for 7b");

test("every named owner is a test function that exists", () => {
  const owners = [...map.matchAll(/`([a-z_]+\.cpp)::([A-Za-z]+)`/g)];
  assert.ok(owners.length > 30, `expected the map to name its owners, found ${owners.length}`);
  for (const [, file, name] of owners) {
    const source = path.join(testsDirectory, file);
    assert.ok(fs.existsSync(source), `${file} does not exist in frontend/tests`);
    const text = fs.readFileSync(source, "utf8");
    assert.match(text, new RegExp(`void ${name}\\(\\)`), `${file} has no test function ${name}`);
  }
});

test("each gap and not-retained number is used once and in order", () => {
  for (const prefix of ["G", "N"]) {
    const numbers = [...tables.matchAll(new RegExp(`\\*\\*${prefix}(\\d+)\\*\\*`, "g"))].map((match) => Number(match[1]));
    assert.ok(numbers.length > 0, `no ${prefix} numbers found`);
    const unique = [...new Set(numbers)];
    assert.deepEqual(unique, unique.map((_, index) => index + 1), `${prefix} numbers must run 1, 2, 3, … without gaps`);
    if (prefix === "G") {
      assert.equal(numbers.length, unique.length, "a gap number is used twice");
    }
  }
});

test("the summary lists every gap", () => {
  const gaps = new Set([...tables.matchAll(/\*\*G(\d+)\*\*/g)].map((match) => Number(match[1])));
  const listed = new Set();
  for (const [, first, last] of summary.matchAll(/^\| G(\d+)(?:–G(\d+))? \|/gm)) {
    for (let number = Number(first); number <= Number(last ?? first); number += 1) {
      listed.add(number);
    }
  }
  assert.deepEqual([...listed].sort((a, b) => a - b), [...gaps].sort((a, b) => a - b));
});
