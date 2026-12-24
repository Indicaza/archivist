-- Schema version 34.
-- Hats and learned user intelligence. A Hat is one way the person of this
-- local profile works (software architect, creative writer, ...): who they
-- are in that role and how they want AI to collaborate. Hats belong to the
-- profile, never to an account, and never to an Agent. user_profile holds
-- the person's global preferences and the active Hat; user_observations is
-- what Archivist learned about them, kept apart from what they wrote.
-- Conversations, runs and tasks record the Hat they were made under, so a
-- switch never moves history or changes a running task.
-- See frontend/src/Core/Domains/UserIntelligence/USER_INTELLIGENCE.md.

CREATE TABLE user_hats (
  id TEXT PRIMARY KEY NOT NULL,
  name TEXT NOT NULL CHECK (length(trim(name)) > 0),
  icon TEXT NOT NULL DEFAULT '',
  -- A picture the person chose: a file name in the profile's hat-images folder.
  image TEXT NOT NULL DEFAULT '',
  color TEXT NOT NULL DEFAULT '',
  description TEXT NOT NULL DEFAULT '',
  about TEXT NOT NULL DEFAULT '',
  working_style TEXT NOT NULL DEFAULT '',
  communication TEXT NOT NULL DEFAULT '',
  settings_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(settings_json)),
  sort_order INTEGER NOT NULL DEFAULT 0,
  is_default INTEGER NOT NULL DEFAULT 0 CHECK (is_default IN (0, 1)),
  archived_at TEXT,
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE UNIQUE INDEX user_hats_one_default ON user_hats(is_default) WHERE is_default = 1;

CREATE TABLE user_profile (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  about TEXT NOT NULL DEFAULT '',
  working_style TEXT NOT NULL DEFAULT '',
  communication TEXT NOT NULL DEFAULT '',
  settings_json TEXT NOT NULL DEFAULT '{}' CHECK (json_valid(settings_json)),
  active_hat_id TEXT REFERENCES user_hats(id) ON DELETE SET NULL,
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE TABLE user_observations (
  id TEXT PRIMARY KEY NOT NULL,
  -- NULL: about the person in every Hat. Learning only ever writes the Hat
  -- of the conversation it read; only the person widens one to global.
  hat_id TEXT REFERENCES user_hats(id) ON DELETE CASCADE,
  category TEXT NOT NULL CHECK (category IN (
    'response-style', 'communication', 'expertise', 'approach',
    'workflow', 'interest', 'feedback', 'collaboration'
  )),
  content TEXT NOT NULL CHECK (length(trim(content)) > 0),
  confidence REAL NOT NULL DEFAULT 0.5 CHECK (confidence >= 0 AND confidence <= 1),
  status TEXT NOT NULL DEFAULT 'suggested' CHECK (status IN ('suggested', 'approved', 'rejected', 'archived')),
  -- 'learned': an AI observation. 'person': written or corrected by the person.
  origin TEXT NOT NULL DEFAULT 'learned' CHECK (origin IN ('learned', 'person')),
  evidence_json TEXT NOT NULL DEFAULT '[]' CHECK (json_valid(evidence_json)),
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  reviewed_at TEXT
);

CREATE INDEX user_observations_by_hat ON user_observations(hat_id, status);

-- Which Hat each conversation, run and task belongs to.
ALTER TABLE chats ADD COLUMN hat_id TEXT;
ALTER TABLE ai_runs ADD COLUMN hat_id TEXT;
ALTER TABLE agent_tasks ADD COLUMN hat_id TEXT;
-- How far the opt-in learner has read each conversation.
ALTER TABLE chats ADD COLUMN learned_through TEXT;

-- Existing people keep working exactly as before: one default Hat with
-- nothing written in it, active, and every existing conversation in it.
INSERT INTO user_hats (id, name, icon, is_default, sort_order)
VALUES (lower(hex(randomblob(4))) || '-' || lower(hex(randomblob(2))) || '-4' || substr(lower(hex(randomblob(2))), 2) || '-' || substr('89ab', 1 + (abs(random()) % 4), 1) || substr(lower(hex(randomblob(2))), 2) || '-' || lower(hex(randomblob(6))),
        'Everyday', 'home', 1, 0);

INSERT INTO user_profile (id, active_hat_id) SELECT 1, id FROM user_hats WHERE is_default = 1;

UPDATE chats SET hat_id = (SELECT id FROM user_hats WHERE is_default = 1);
UPDATE ai_runs SET hat_id = (SELECT hat_id FROM chats WHERE chats.id = ai_runs.chat_id);
UPDATE agent_tasks SET hat_id = (SELECT hat_id FROM chats WHERE chats.id = agent_tasks.origin_chat_id);
