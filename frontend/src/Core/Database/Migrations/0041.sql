-- Schema version 41. Durable tool jobs: commands, builds and tests an agent ran.
--
-- A job row is written before the process starts and updated when it ends,
-- so a restarted app knows what finished, what failed and what was cut off.
-- A job that was running when Archivist stopped becomes "interrupted" and is
-- never run again by itself. The full output lives in a log file under the
-- profile's artifacts folder; the row keeps its size, SHA-256 and a compact
-- summary (first errors, test counts) that the agent and reviewers cite.
CREATE TABLE IF NOT EXISTS tool_jobs (
  id TEXT PRIMARY KEY,
  run_id TEXT,
  task_id TEXT,
  chat_id TEXT,
  tool_id TEXT NOT NULL,
  kind TEXT NOT NULL DEFAULT 'command',
  status TEXT NOT NULL DEFAULT 'queued'
    CHECK (status IN ('queued', 'running', 'completed', 'failed', 'cancelled', 'timed_out', 'interrupted')),
  label TEXT NOT NULL DEFAULT '',
  argv_json TEXT NOT NULL DEFAULT '[]',
  working_directory TEXT NOT NULL DEFAULT '',
  isolation TEXT NOT NULL DEFAULT 'none',
  network INTEGER NOT NULL DEFAULT 0,
  exit_code INTEGER,
  summary_json TEXT NOT NULL DEFAULT '{}',
  log_path TEXT NOT NULL DEFAULT '',
  log_bytes INTEGER NOT NULL DEFAULT 0,
  log_sha256 TEXT NOT NULL DEFAULT '',
  created_at TEXT NOT NULL,
  started_at TEXT,
  finished_at TEXT
);

CREATE INDEX IF NOT EXISTS tool_jobs_run_index ON tool_jobs(run_id, created_at);
CREATE INDEX IF NOT EXISTS tool_jobs_task_index ON tool_jobs(task_id, created_at);
CREATE INDEX IF NOT EXISTS tool_jobs_chat_index ON tool_jobs(chat_id, created_at);
CREATE INDEX IF NOT EXISTS tool_jobs_status_index ON tool_jobs(status);

-- The skills an Agent uses (Skills/SKILLS.md): {mode: auto|assigned|off,
-- assigned: [names], pinned: {name: sha256}}. Part of its definition, so a
-- version pins them too. '{}' reads as auto with nothing assigned.
ALTER TABLE agents ADD COLUMN skills_config TEXT NOT NULL DEFAULT '{}';

-- A delegated task's own worktree (code.worktree): the Library Archivist
-- opened for it. Its edits are written there directly and it may commit
-- there; nothing else is.
ALTER TABLE agent_tasks ADD COLUMN worktree_library_id TEXT REFERENCES libraries(id);

-- Tool executions gain the permission level "local-execution" (run_command
-- and its job tools, behind code.execute). SQLite cannot change a CHECK
-- constraint, so the table is rebuilt (12-step recipe) with the same
-- columns, key and indexes; nothing references it.
CREATE TABLE ai_tool_executions_new (
  id TEXT PRIMARY KEY,
  run_id TEXT NOT NULL,
  tool_id TEXT NOT NULL CHECK (length(trim(tool_id)) > 0),
  permission_level TEXT NOT NULL CHECK (
    permission_level IN (
      'read-only',
      'safe-local-mutation',
      'local-execution',
      'consequential',
      'external-provider-action'
    )
  ),
  status TEXT NOT NULL DEFAULT 'requested' CHECK (
    status IN (
      'requested',
      'running',
      'completed',
      'failed',
      'cancelled'
    )
  ),
  input_json TEXT NOT NULL CHECK (json_valid(input_json)),
  output_json TEXT CHECK (
    output_json IS NULL OR json_valid(output_json)
  ),
  error_code TEXT,
  error_message TEXT,
  requested_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  started_at TEXT,
  completed_at TEXT,
  duration_ms REAL CHECK (
    duration_ms IS NULL OR duration_ms >= 0
  ),
  FOREIGN KEY (run_id)
    REFERENCES ai_runs(id)
    ON DELETE CASCADE
);

INSERT INTO ai_tool_executions_new (
  id, run_id, tool_id, permission_level, status, input_json, output_json, error_code, error_message,
  requested_at, started_at, completed_at, duration_ms
)
SELECT
  id, run_id, tool_id, permission_level, status, input_json, output_json, error_code, error_message,
  requested_at, started_at, completed_at, duration_ms
FROM ai_tool_executions;

DROP TABLE ai_tool_executions;

ALTER TABLE ai_tool_executions_new RENAME TO ai_tool_executions;

CREATE INDEX ai_tool_executions_run_requested_at_index
  ON ai_tool_executions(run_id, requested_at ASC);

CREATE INDEX ai_tool_executions_tool_requested_at_index
  ON ai_tool_executions(tool_id, requested_at DESC);
