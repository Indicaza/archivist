-- Schema version 28.
-- Agent and Swarm Studio (see Core/Domains/Studio/STUDIO.md): drafts of a
-- harness-as-code document, their saved versions, the private conversations
-- a person has with one draft agent, test runs, and workspace templates.

-- One working copy of a Studio document. Every edit, from the canvas, the
-- YAML, the inspector or a conversation, replaces document_json and adds one
-- to revision; a writer that read an older revision is refused.
CREATE TABLE studio_drafts (
  id TEXT PRIMARY KEY,
  title TEXT NOT NULL CHECK (length(trim(title)) > 0),
  kind TEXT NOT NULL DEFAULT 'swarm' CHECK (kind IN ('agent', 'swarm')),
  document_json TEXT NOT NULL CHECK (json_valid(document_json)),
  revision INTEGER NOT NULL DEFAULT 1 CHECK (revision > 0),
  -- The newest saved version, and the definition hash it was saved with, so
  -- "unsaved changes" is a comparison and not a flag that can drift.
  saved_version INTEGER NOT NULL DEFAULT 0 CHECK (saved_version >= 0),
  saved_hash TEXT,
  -- Undo and redo, so they survive closing the Studio: [{document, summary}].
  history_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(history_json)),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  opened_at TEXT,
  archived_at TEXT
);

CREATE INDEX studio_drafts_recent_index
  ON studio_drafts(archived_at, updated_at);

-- An explicit save. Immutable: a run pinned to a version reads this row.
CREATE TABLE studio_versions (
  id TEXT PRIMARY KEY,
  draft_id TEXT NOT NULL,
  version INTEGER NOT NULL CHECK (version > 0),
  label TEXT NOT NULL DEFAULT '',
  definition_hash TEXT NOT NULL CHECK (length(definition_hash) = 64),
  executable INTEGER NOT NULL DEFAULT 0 CHECK (executable IN (0, 1)),
  document_json TEXT NOT NULL CHECK (json_valid(document_json)),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  FOREIGN KEY (draft_id) REFERENCES studio_drafts(id) ON DELETE CASCADE,
  UNIQUE (draft_id, version)
);

-- One execution in a disposable lab profile: a message to a single draft
-- agent ('talk') or the whole harness on an objective ('test'). The document
-- is copied here when the run starts, so later edits never change it.
CREATE TABLE studio_runs (
  id TEXT PRIMARY KEY,
  draft_id TEXT NOT NULL,
  kind TEXT NOT NULL CHECK (kind IN ('talk', 'test')),
  -- Runs started together (repeats, variant comparisons) share a group.
  group_id TEXT,
  label TEXT NOT NULL DEFAULT '',
  member_id TEXT,
  objective TEXT NOT NULL,
  draft_revision INTEGER NOT NULL,
  saved_version INTEGER NOT NULL DEFAULT 0,
  definition_hash TEXT NOT NULL CHECK (length(definition_hash) = 64),
  document_json TEXT NOT NULL CHECK (json_valid(document_json)),
  models_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(models_json)),
  -- What the person allowed: {paid, maxSpendMicros}.
  authorization_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(authorization_json)),
  status TEXT NOT NULL DEFAULT 'queued' CHECK (
    status IN ('queued', 'running', 'completed', 'failed', 'cancelled', 'refused')
  ),
  cancel_requested INTEGER NOT NULL DEFAULT 0 CHECK (cancel_requested IN (0, 1)),
  -- Outcome, usage, latency, tool activity, errors and artifacts.
  result_json TEXT CHECK (result_json IS NULL OR json_valid(result_json)),
  error_code TEXT,
  error_message TEXT,
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  started_at TEXT,
  completed_at TEXT,
  FOREIGN KEY (draft_id) REFERENCES studio_drafts(id) ON DELETE CASCADE
);

CREATE INDEX studio_runs_draft_index
  ON studio_runs(draft_id, created_at);

CREATE INDEX studio_runs_status_index
  ON studio_runs(status);

-- A private conversation with one agent of a draft. It belongs to that agent
-- alone: it is never part of the Designer conversation or another agent's.
CREATE TABLE studio_conversations (
  id TEXT PRIMARY KEY,
  draft_id TEXT NOT NULL,
  member_id TEXT NOT NULL CHECK (length(trim(member_id)) > 0),
  title TEXT NOT NULL DEFAULT '',
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  FOREIGN KEY (draft_id) REFERENCES studio_drafts(id) ON DELETE CASCADE
);

CREATE INDEX studio_conversations_member_index
  ON studio_conversations(draft_id, member_id, updated_at);

CREATE TABLE studio_messages (
  id TEXT PRIMARY KEY,
  conversation_id TEXT NOT NULL,
  position INTEGER NOT NULL CHECK (position > 0),
  role TEXT NOT NULL CHECK (role IN ('user', 'agent', 'notice')),
  text TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'completed' CHECK (
    status IN ('pending', 'completed', 'failed', 'cancelled')
  ),
  run_id TEXT,
  -- Which text the agent answered with: {definitionHash, variant, model}.
  details_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(details_json)),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  FOREIGN KEY (conversation_id) REFERENCES studio_conversations(id) ON DELETE CASCADE,
  FOREIGN KEY (run_id) REFERENCES studio_runs(id) ON DELETE SET NULL,
  UNIQUE (conversation_id, position)
);

-- Workspace templates a person saved or Archivist made for them. Built-in
-- templates ship in the app and are not stored here.
CREATE TABLE workspace_templates (
  id TEXT PRIMARY KEY CHECK (length(trim(id)) > 0),
  title TEXT NOT NULL CHECK (length(trim(title)) > 0),
  origin TEXT NOT NULL DEFAULT 'user' CHECK (origin IN ('user', 'assistant')),
  version INTEGER NOT NULL DEFAULT 1 CHECK (version > 0),
  definition_json TEXT NOT NULL CHECK (json_valid(definition_json)),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);
