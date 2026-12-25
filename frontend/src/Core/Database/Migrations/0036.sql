-- Schema version 36.
-- Persistent memory: durable things Archivist remembers across conversations,
-- with an owner and access scope, a kind (working, episodic, semantic,
-- procedural), provenance, temporal validity and supersession. Memories are
-- derived from the person's own conversations and stay inside the scope they
-- were formed in. The person's notes about themselves stay in
-- user_observations (Hats); the memory retriever reads both.
-- Also: Living Wiki entity aliases, and which messages memory formation read.
-- See frontend/src/Core/Domains/Memory/MEMORY.md.

CREATE TABLE memories (
  id TEXT PRIMARY KEY NOT NULL,
  kind TEXT NOT NULL CHECK (kind IN ('working', 'episodic', 'semantic', 'procedural')),
  -- Who may read it. agent: that Agent, under hat_id when set. hat: every
  -- Agent under that Hat. user: every Agent under every Hat (the person
  -- said so). library: conversations on that Library. shared: approved
  -- knowledge any Agent may read (under hat_id when set).
  scope TEXT NOT NULL CHECK (scope IN ('agent', 'hat', 'user', 'library', 'shared')),
  agent_id TEXT,
  hat_id TEXT,
  library_id TEXT,
  -- Working memory belongs to one conversation.
  chat_id TEXT,
  -- Normalized topic ("atlas release train"). A newer memory with the same
  -- subject in the same scope supersedes the older one.
  subject TEXT NOT NULL DEFAULT '',
  content TEXT NOT NULL CHECK (length(trim(content)) > 0),
  -- person: the person said it. observed: what happened (a run's outcome).
  -- inferred: an AI's conclusion. summary: generated from other records.
  origin TEXT NOT NULL CHECK (origin IN ('person', 'observed', 'inferred', 'summary')),
  status TEXT NOT NULL DEFAULT 'active' CHECK (status IN ('active', 'superseded', 'archived')),
  review_status TEXT NOT NULL DEFAULT 'unreviewed' CHECK (review_status IN ('unreviewed', 'approved', 'rejected')),
  importance REAL NOT NULL DEFAULT 0.5 CHECK (importance >= 0 AND importance <= 1),
  confidence REAL NOT NULL DEFAULT 0.5 CHECK (confidence >= 0 AND confidence <= 1),
  valid_from TEXT,
  valid_until TEXT,
  superseded_by TEXT,
  -- A correction is a new revision; previous_id points at what it replaced.
  revision INTEGER NOT NULL DEFAULT 1,
  previous_id TEXT,
  sources_json TEXT NOT NULL DEFAULT '[]' CHECK (json_valid(sources_json)),
  content_hash TEXT NOT NULL DEFAULT '',
  retention TEXT NOT NULL DEFAULT 'normal' CHECK (retention IN ('normal', 'pinned', 'expiring')),
  expires_at TEXT,
  access_count INTEGER NOT NULL DEFAULT 0,
  last_accessed_at TEXT,
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE INDEX memories_scope_index ON memories(scope, agent_id, hat_id, status);
CREATE INDEX memories_subject_index ON memories(subject, scope, status);
CREATE INDEX memories_chat_index ON memories(chat_id) WHERE chat_id IS NOT NULL;
CREATE INDEX memories_library_index ON memories(library_id) WHERE library_id IS NOT NULL;

CREATE VIRTUAL TABLE memory_search USING fts5(
  memory_id UNINDEXED,
  subject,
  content,
  tokenize = 'unicode61'
);

CREATE TRIGGER memory_search_insert
AFTER INSERT ON memories
BEGIN
  INSERT INTO memory_search (memory_id, subject, content) VALUES (new.id, new.subject, new.content);
END;

CREATE TRIGGER memory_search_update
AFTER UPDATE OF subject, content ON memories
BEGIN
  DELETE FROM memory_search WHERE memory_id = old.id;
  INSERT INTO memory_search (memory_id, subject, content) VALUES (new.id, new.subject, new.content);
END;

-- Which records a memory was formed from. A memory formed only from
-- messages is forgotten when the last of them is deleted.
CREATE TABLE memory_sources (
  memory_id TEXT NOT NULL REFERENCES memories(id) ON DELETE CASCADE,
  source_type TEXT NOT NULL,
  source_id TEXT NOT NULL,
  chat_id TEXT,
  PRIMARY KEY (memory_id, source_type, source_id)
);

CREATE INDEX memory_sources_by_source ON memory_sources(source_type, source_id);

CREATE TRIGGER memory_sources_message_delete
AFTER DELETE ON messages
BEGIN
  DELETE FROM memories WHERE id IN (
    SELECT ms.memory_id FROM memory_sources ms
    WHERE ms.source_type = 'chat-message' AND ms.source_id = old.id
      AND NOT EXISTS (
        SELECT 1 FROM memory_sources other
        WHERE other.memory_id = ms.memory_id
          AND NOT (other.source_type = 'chat-message' AND other.source_id = old.id)
      )
  );
  DELETE FROM memory_sources WHERE source_type = 'chat-message' AND source_id = old.id;
END;

CREATE TRIGGER memory_sources_chat_delete
AFTER DELETE ON chats
BEGIN
  DELETE FROM memories WHERE id IN (
    SELECT ms.memory_id FROM memory_sources ms
    WHERE ms.source_type = 'chat' AND ms.source_id = old.id
      AND NOT EXISTS (
        SELECT 1 FROM memory_sources other
        WHERE other.memory_id = ms.memory_id
          AND NOT (other.source_type = 'chat' AND other.source_id = old.id)
      )
  );
  DELETE FROM memory_sources WHERE source_type = 'chat' AND source_id = old.id;
  DELETE FROM memories WHERE chat_id = old.id;
END;

-- Forgetting removes every derived trace: the search row and the semantic
-- index source (its vector is collected once nothing points at it).
CREATE TRIGGER memory_delete
AFTER DELETE ON memories
BEGIN
  DELETE FROM memory_search WHERE memory_id = old.id;
  DELETE FROM embedding_sources WHERE source_type = 'memory' AND source_id = old.id;
  -- What it replaced holds again, unless something else replaced it.
  UPDATE memories
  SET superseded_by = NULL,
      valid_until = NULL,
      status = CASE WHEN status = 'superseded' THEN 'active' ELSE status END
  WHERE superseded_by = old.id;
END;

-- When memory formation read a message (NULL: not yet).
ALTER TABLE messages ADD COLUMN memory_read_at TEXT;

-- Other names a Living Wiki page's subject goes by ("Ser Aldric", "the
-- Captain"), so a question that uses an alias still finds the page.
CREATE TABLE knowledge_aliases (
  page_id TEXT NOT NULL REFERENCES knowledge_pages(id) ON DELETE CASCADE,
  library_id TEXT NOT NULL,
  alias TEXT NOT NULL CHECK (length(trim(alias)) > 0),
  normalized TEXT NOT NULL,
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  PRIMARY KEY (page_id, normalized)
);

CREATE INDEX knowledge_aliases_lookup ON knowledge_aliases(library_id, normalized);
