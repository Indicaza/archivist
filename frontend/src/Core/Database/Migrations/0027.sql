-- Schema version 27.
-- Agent foundation: the tool calls delegated tasks make, and harness runs that
-- bind Agents and their connections into one organisation
-- (see Orchestration/AGENT_FOUNDATION.md).

-- Which harness run and which member of it a task belongs to. NULL for tasks
-- assigned outside a harness (from a Chat, the playground).
ALTER TABLE agent_tasks ADD COLUMN harness_run_id TEXT;
ALTER TABLE agent_tasks ADD COLUMN member_id TEXT;

CREATE INDEX agent_tasks_harness_index
  ON agent_tasks(harness_run_id, member_id);

-- What the executor actually did for a task: the evidence a result can cite.
-- Outputs are kept as the tool's own summary and a SHA-256 of the full
-- output, not the content, so file text never lands here.
CREATE TABLE agent_task_tool_calls (
  id TEXT PRIMARY KEY,
  task_id TEXT NOT NULL,
  attempt INTEGER NOT NULL CHECK (attempt >= 0),
  round INTEGER NOT NULL CHECK (round > 0),
  call_id TEXT NOT NULL CHECK (length(trim(call_id)) > 0),
  tool_id TEXT NOT NULL CHECK (length(trim(tool_id)) > 0),
  permission TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'running' CHECK (
    status IN ('running', 'completed', 'failed', 'refused')
  ),
  input_json TEXT NOT NULL CHECK (json_valid(input_json)),
  output_summary_json TEXT CHECK (
    output_summary_json IS NULL OR json_valid(output_summary_json)
  ),
  output_sha256 TEXT CHECK (output_sha256 IS NULL OR length(output_sha256) = 64),
  error_code TEXT,
  error_message TEXT,
  started_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  completed_at TEXT,
  duration_ms REAL CHECK (duration_ms IS NULL OR duration_ms >= 0),
  FOREIGN KEY (task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE,
  UNIQUE (task_id, round, call_id)
);

CREATE INDEX agent_task_tool_calls_task_index
  ON agent_task_tool_calls(task_id, round);

-- One execution of a harness file: the validated spec as it was run, so a
-- later edit to the file never changes a run already started.
CREATE TABLE agent_harness_runs (
  id TEXT PRIMARY KEY,
  harness_id TEXT NOT NULL CHECK (length(trim(harness_id)) > 0),
  harness_version INTEGER NOT NULL CHECK (harness_version > 0),
  spec_hash TEXT NOT NULL CHECK (length(spec_hash) = 64),
  spec_json TEXT NOT NULL CHECK (json_valid(spec_json)),
  bindings_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(bindings_json)),
  root_task_id TEXT,
  idempotency_key TEXT UNIQUE,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  )
);

-- Who played each part in a run: the Agent identity, the definition version
-- it was locked to and the personality asset it was built from.
CREATE TABLE agent_harness_members (
  run_id TEXT NOT NULL,
  member_id TEXT NOT NULL CHECK (length(trim(member_id)) > 0),
  agent_id TEXT NOT NULL,
  agent_version_id TEXT NOT NULL,
  personality_id TEXT,
  personality_version INTEGER,
  personality_hash TEXT CHECK (personality_hash IS NULL OR length(personality_hash) = 64),
  PRIMARY KEY (run_id, member_id),
  FOREIGN KEY (run_id)
    REFERENCES agent_harness_runs(id)
    ON DELETE CASCADE
);
