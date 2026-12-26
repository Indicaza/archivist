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
