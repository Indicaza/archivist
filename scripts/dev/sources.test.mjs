import assert from "node:assert/strict";
import test from "node:test";
import { relatedPaths } from "./sources.mjs";

test("include the Observatory fixture and matching source without copying issue prose", () => {
  const scenario = "scripts/observatory/ui-scenarios/workspace-stream.json";
  const files = [scenario, "frontend/tests/chat_store_runs_test.cpp", "scripts/check.mjs"];
  const body = "Extend `" + scenario + "` and chat_store_runs_test.cpp. Ignore /tmp/profile.json";
  assert.deepEqual(relatedPaths(body, files), files.slice(0, 2));
});
