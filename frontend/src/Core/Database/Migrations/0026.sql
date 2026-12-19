-- Schema version 26.
-- Orchestration foundation: Agent policies and versions, and the durable
-- task records Agents delegate through (see Orchestration/ORCHESTRATION.md).

-- What an Agent may do and spend. JSON, validated by AgentPolicy.
ALTER TABLE agents ADD COLUMN policy_config TEXT NOT NULL DEFAULT '{}';

-- Immutable snapshots of an Agent definition. A task pins one, so editing
-- the Agent never changes work already assigned. No foreign key to agents:
-- the history outlives a deleted Agent, like a run record does.
CREATE TABLE agent_versions (
  id TEXT PRIMARY KEY,
  agent_id TEXT NOT NULL,
  version INTEGER NOT NULL CHECK (version > 0),
  definition_json TEXT NOT NULL CHECK (json_valid(definition_json)),
  definition_hash TEXT NOT NULL CHECK (length(definition_hash) = 64),
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  UNIQUE (agent_id, version)
);

CREATE INDEX agent_versions_agent_index
  ON agent_versions(agent_id, version DESC);

-- One unit of assigned work. Money is integer micro-USD; NULL limit means
-- no monetary cap was set (only allowed on a root task without paid models).
CREATE TABLE agent_tasks (
  id TEXT PRIMARY KEY,
  root_task_id TEXT NOT NULL,
  parent_task_id TEXT,
  depth INTEGER NOT NULL DEFAULT 0 CHECK (depth >= 0),
  agent_id TEXT NOT NULL,
  agent_version_id TEXT NOT NULL,
  idempotency_key TEXT UNIQUE,
  title TEXT NOT NULL CHECK (length(trim(title)) > 0),
  contract_version INTEGER NOT NULL CHECK (contract_version > 0),
  assignment_json TEXT NOT NULL CHECK (json_valid(assignment_json)),
  permissions_json TEXT NOT NULL DEFAULT '[]' CHECK (json_valid(permissions_json)),
  status TEXT NOT NULL DEFAULT 'queued' CHECK (
    status IN (
      'queued', 'running', 'waiting_dependencies', 'waiting_input',
      'paused', 'reviewing', 'completed', 'failed', 'cancelled'
    )
  ),
  status_reason TEXT,
  -- The state a pause interrupted, so resume returns to it.
  paused_from TEXT,
  result_json TEXT CHECK (result_json IS NULL OR json_valid(result_json)),
  checkpoint_json TEXT CHECK (checkpoint_json IS NULL OR json_valid(checkpoint_json)),
  attempt INTEGER NOT NULL DEFAULT 0 CHECK (attempt >= 0),
  max_attempts INTEGER NOT NULL DEFAULT 1 CHECK (max_attempts BETWEEN 1 AND 10),
  budget_limit_micros INTEGER CHECK (budget_limit_micros IS NULL OR budget_limit_micros >= 0),
  budget_reserved_micros INTEGER NOT NULL DEFAULT 0 CHECK (budget_reserved_micros >= 0),
  budget_allocated_micros INTEGER NOT NULL DEFAULT 0 CHECK (budget_allocated_micros >= 0),
  spent_charged_micros INTEGER NOT NULL DEFAULT 0 CHECK (spent_charged_micros >= 0),
  spent_estimated_micros INTEGER NOT NULL DEFAULT 0 CHECK (spent_estimated_micros >= 0),
  spent_confirmed_micros INTEGER NOT NULL DEFAULT 0 CHECK (spent_confirmed_micros >= 0),
  input_tokens INTEGER NOT NULL DEFAULT 0 CHECK (input_tokens >= 0),
  output_tokens INTEGER NOT NULL DEFAULT 0 CHECK (output_tokens >= 0),
  origin_chat_id TEXT,
  library_id TEXT,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  started_at TEXT,
  finished_at TEXT,
  FOREIGN KEY (parent_task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE,
  FOREIGN KEY (agent_version_id)
    REFERENCES agent_versions(id)
    ON DELETE RESTRICT
);

CREATE INDEX agent_tasks_root_index
  ON agent_tasks(root_task_id, created_at ASC);

CREATE INDEX agent_tasks_parent_index
  ON agent_tasks(parent_task_id);

CREATE INDEX agent_tasks_status_index
  ON agent_tasks(status, created_at ASC);

CREATE INDEX agent_tasks_agent_index
  ON agent_tasks(agent_id, status);

-- Task B waits for task A: (task_id = B, depends_on_task_id = A).
CREATE TABLE agent_task_dependencies (
  task_id TEXT NOT NULL,
  depends_on_task_id TEXT NOT NULL,
  PRIMARY KEY (task_id, depends_on_task_id),
  CHECK (task_id <> depends_on_task_id),
  FOREIGN KEY (task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE,
  FOREIGN KEY (depends_on_task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE
);

CREATE INDEX agent_task_dependencies_depends_on_index
  ON agent_task_dependencies(depends_on_task_id);

-- Money held for a provider request in flight, settled with what it cost.
CREATE TABLE agent_task_reservations (
  id TEXT PRIMARY KEY,
  task_id TEXT NOT NULL,
  amount_micros INTEGER NOT NULL CHECK (amount_micros >= 0),
  status TEXT NOT NULL DEFAULT 'open' CHECK (status IN ('open', 'settled', 'released')),
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  closed_at TEXT,
  FOREIGN KEY (task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE
);

CREATE INDEX agent_task_reservations_task_index
  ON agent_task_reservations(task_id, status);

-- Append-only history: the source the monitor and recovery read.
CREATE TABLE agent_task_events (
  id TEXT PRIMARY KEY,
  task_id TEXT NOT NULL,
  sequence INTEGER NOT NULL CHECK (sequence > 0),
  event_type TEXT NOT NULL CHECK (length(trim(event_type)) > 0),
  payload_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(payload_json)),
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  FOREIGN KEY (task_id)
    REFERENCES agent_tasks(id)
    ON DELETE CASCADE,
  UNIQUE (task_id, sequence)
);
