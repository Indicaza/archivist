// Retrieval's search code must not reach into the AI domain (M1 10c). See
// "Boundaries" in frontend/src/Core/Domains/Retrieval/RETRIEVAL.md.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const retrievalDir = path.join(root, "frontend/src/Core/Domains/Retrieval");
const aiInclude = /^\s*#\s*include\s*"Core\/Domains\/AI\/([^"]+)"/gm;

// Each Retrieval file that may include AI headers, and which ones.
const allowed = {
  "embedding_client.h": ["ai_provider.h"],
  "semantic_index_service.cpp": ["ai_provider.h"],
};

const found = {};
for (const name of fs.readdirSync(retrievalDir).filter((file) => /\.(h|cpp)$/.test(file)).sort()) {
  const headers = [...fs.readFileSync(path.join(retrievalDir, name), "utf8").matchAll(aiInclude)].map((match) => match[1]);
  if (headers.length > 0) found[name] = headers.sort();
}
assert.deepEqual(
  found,
  allowed,
  "Retrieval includes from Domains/AI changed. Keyword and hybrid search must not depend on AI; see RETRIEVAL.md.",
);

assert.ok(fs.existsSync(path.join(retrievalDir, "library_retrieval.h")), "LibraryRetrieval belongs in Domains/Retrieval");
assert.ok(!fs.existsSync(path.join(root, "frontend/src/Core/Domains/AI/library_retrieval.h")), "LibraryRetrieval moved out of Domains/AI");

// Nothing outside Retrieval includes the old path.
function sources(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((entry) => {
    const full = path.join(dir, entry.name);
    return entry.isDirectory() ? sources(full) : /\.(h|cpp|mm)$/.test(entry.name) ? [full] : [];
  });
}
for (const file of [...sources(path.join(root, "frontend/src")), ...sources(path.join(root, "frontend/tests"))]) {
  const text = fs.readFileSync(file, "utf8");
  assert.ok(!/#include "(Core\/Domains\/AI\/)?library_retrieval\.h"/.test(text) || file.startsWith(retrievalDir), `${path.relative(root, file)} uses the old library_retrieval.h path`);
}

console.log("Retrieval boundary OK.");
