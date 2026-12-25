-- Schema version 38.
-- Memory, second pass (frontend/src/Core/Domains/Memory/MEMORY.md):
-- identity and temporal slots, statement types, sensitivity, derived
-- records, durable suppression of forgotten memories, periods when
-- remembering was off, a search index that deletes by key, and consent for
-- semantic indexing per source class and destination.

-- What a memory is about beyond its subject ("ship" + "name"): two
-- memories conflict only when both name the same property. Empty: unknown,
-- so a memory never replaces another just for sharing a subject.
ALTER TABLE memories ADD COLUMN property TEXT NOT NULL DEFAULT '';

-- What kind of statement it is. A model's assertion, a hypothetical or a
-- story's fact is never treated as a verified fact about the world.
ALTER TABLE memories ADD COLUMN statement_type TEXT NOT NULL DEFAULT 'fact' CHECK (
  statement_type IN ('fact', 'decision', 'preference', 'plan', 'observation', 'assumption', 'hypothetical', 'inference', 'fiction')
);

-- personal: about the person's private life; never sent to an external
-- provider (embeddings, AI-assisted processing).
ALTER TABLE memories ADD COLUMN sensitivity TEXT NOT NULL DEFAULT 'normal' CHECK (sensitivity IN ('normal', 'personal'));

-- How it was formed: static rules, a local model, a cloud model, or the
-- person.
ALTER TABLE memories ADD COLUMN formed_by TEXT NOT NULL DEFAULT 'static';

-- 1: generated from other records (a conversation summary). It depends on
-- every source, so losing any of them removes it; a fact depends on any
-- one of its independent sources.
ALTER TABLE memories ADD COLUMN derived INTEGER NOT NULL DEFAULT 0 CHECK (derived IN (0, 1));

-- 2: content_hash is the exact identity (case and spacing folded, every
-- other character kept: "1.25" is not "125", "C" is not "C++"). Rows at 1
-- are rehashed by Memory::upgrade at startup.
ALTER TABLE memories ADD COLUMN hash_version INTEGER NOT NULL DEFAULT 1;

CREATE INDEX memories_slot_index ON memories(subject, property, kind, scope, status);
CREATE INDEX memories_hash_index ON memories(content_hash);
CREATE INDEX memories_superseded_by_index ON memories(superseded_by) WHERE superseded_by IS NOT NULL;
CREATE INDEX memories_stale_hash_index ON memories(hash_version) WHERE hash_version < 2;

-- The search index, keyed by an integer that survives VACUUM, so removing a
-- memory's row is a lookup, not a scan.
DROP TRIGGER memory_search_insert;
DROP TRIGGER memory_search_update;
DROP TRIGGER memory_delete;
DROP TABLE memory_search;

CREATE TABLE memory_search_rows (
  search_rowid INTEGER PRIMARY KEY,
  memory_id TEXT NOT NULL UNIQUE
);

CREATE VIRTUAL TABLE memory_search USING fts5(
  subject,
  content,
  tokenize = 'unicode61'
);

INSERT INTO memory_search_rows (memory_id) SELECT id FROM memories ORDER BY created_at, id;
INSERT INTO memory_search (rowid, subject, content)
SELECT r.search_rowid, m.subject, m.content FROM memory_search_rows r JOIN memories m ON m.id = r.memory_id;

CREATE TRIGGER memory_search_insert
AFTER INSERT ON memories
BEGIN
  INSERT INTO memory_search_rows (memory_id) VALUES (new.id);
  INSERT INTO memory_search (rowid, subject, content)
  VALUES ((SELECT search_rowid FROM memory_search_rows WHERE memory_id = new.id), new.subject, new.content);
END;

CREATE TRIGGER memory_search_update
AFTER UPDATE OF subject, content ON memories
BEGIN
  DELETE FROM memory_search WHERE rowid = (SELECT search_rowid FROM memory_search_rows WHERE memory_id = old.id);
  INSERT INTO memory_search (rowid, subject, content)
  VALUES ((SELECT search_rowid FROM memory_search_rows WHERE memory_id = old.id), new.subject, new.content);
END;

-- Forgetting removes every derived trace: the search row and the semantic
-- index source (its vector is collected once nothing points at it). What it
-- replaced takes over its place in the timeline.
CREATE TRIGGER memory_delete
AFTER DELETE ON memories
BEGIN
  DELETE FROM memory_search WHERE rowid = (SELECT search_rowid FROM memory_search_rows WHERE memory_id = old.id);
  DELETE FROM memory_search_rows WHERE memory_id = old.id;
  DELETE FROM embedding_sources WHERE source_type = 'memory' AND source_id = old.id;
  UPDATE memories
  SET superseded_by = old.superseded_by,
      valid_until = old.valid_until,
      status = CASE WHEN status = 'superseded' AND old.superseded_by IS NULL THEN 'active' ELSE status END
  WHERE superseded_by = old.id;
END;

-- A deleted message takes with it every summary built from it, and every
-- fact it was the last independent source of.
DROP TRIGGER memory_sources_message_delete;

CREATE TRIGGER memory_sources_message_delete
AFTER DELETE ON messages
BEGIN
  DELETE FROM memories WHERE id IN (
    SELECT ms.memory_id FROM memory_sources ms JOIN memories m ON m.id = ms.memory_id
    WHERE ms.source_type = 'chat-message' AND ms.source_id = old.id
      AND (
        m.derived = 1
        OR NOT EXISTS (
          SELECT 1 FROM memory_sources other
          WHERE other.memory_id = ms.memory_id
            AND NOT (other.source_type = 'chat-message' AND other.source_id = old.id)
        )
      )
  );
  DELETE FROM memory_sources WHERE source_type = 'chat-message' AND source_id = old.id;
END;

-- Conversation summaries formed before this version cited only their chat.
-- They now cite each of the person's messages they were built from, and are
-- marked derived, so deleting any of those messages removes the summary.
-- (Memory::upgrade re-checks their text with the admission rules.)
INSERT OR IGNORE INTO memory_sources (memory_id, source_type, source_id, chat_id)
SELECT m.id, 'chat-message', msg.id, msg.chat_id
FROM memories m
JOIN memory_sources s ON s.memory_id = m.id AND s.source_type = 'chat'
JOIN messages msg ON msg.chat_id = s.source_id AND msg.role = 'user' AND msg.memory_read_at IS NOT NULL
  AND msg.agent_id IS m.agent_id AND msg.hat_id IS m.hat_id
WHERE m.kind = 'episodic' AND m.origin = 'summary';

UPDATE memories SET derived = 1 WHERE kind = 'episodic' AND origin = 'summary';

-- Forgotten memories that must not be formed again automatically. Matched by
-- exact identity within the same owner and restrictions, or by a
-- conversation (its summary). An explicit "remember" after the suppression
-- lifts it.
CREATE TABLE memory_suppressions (
  id TEXT PRIMARY KEY NOT NULL,
  agent_id TEXT,
  hat_id TEXT,
  library_id TEXT,
  kind TEXT,
  content_hash TEXT NOT NULL DEFAULT '',
  chat_id TEXT,
  reason TEXT NOT NULL DEFAULT 'forgotten',
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))
);

CREATE INDEX memory_suppressions_hash_index ON memory_suppressions(content_hash) WHERE content_hash <> '';
CREATE INDEX memory_suppressions_chat_index ON memory_suppressions(chat_id) WHERE chat_id IS NOT NULL;

-- Periods when remembering was off. Messages written during one are never
-- read by memory formation unless the person includes that period.
CREATE TABLE memory_formation_pauses (
  id TEXT PRIMARY KEY NOT NULL,
  started_at TEXT NOT NULL,
  ended_at TEXT,
  included_at TEXT
);

-- Remembering already off: everything written so far stays unread unless the
-- person includes it (before this version, turning it back on read it all).
INSERT INTO memory_formation_pauses (id, started_at)
SELECT lower(hex(randomblob(16))), '1970-01-01T00:00:00.000Z'
FROM user_profile WHERE id = 1 AND json_valid(settings_json) AND json_extract(settings_json, '$.memoryEnabled') = 0;

-- Consent for semantic indexing, per Library, kind of source and
-- destination (provider and endpoint). Library files and Wiki knowledge kept
-- the consent they had (OpenAI was the only provider); conversation memories
-- start without consent for any external destination.
CREATE TABLE semantic_source_consents (
  library_id TEXT NOT NULL,
  source_class TEXT NOT NULL CHECK (source_class IN ('files', 'wiki', 'memories')),
  destination TEXT NOT NULL,
  consented_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  PRIMARY KEY (library_id, source_class, destination),
  FOREIGN KEY (library_id) REFERENCES libraries(id) ON DELETE CASCADE
);

INSERT INTO semantic_source_consents (library_id, source_class, destination, consented_at)
SELECT s.library_id, 'files', 'openai', COALESCE(s.consented_at, s.updated_at)
FROM semantic_library_settings s JOIN libraries l ON l.id = s.library_id WHERE s.enabled = 1;

INSERT INTO semantic_source_consents (library_id, source_class, destination, consented_at)
SELECT s.library_id, 'wiki', 'openai', COALESCE(s.consented_at, s.updated_at)
FROM semantic_library_settings s JOIN libraries l ON l.id = s.library_id WHERE s.enabled = 1;

-- Memory vectors indexed under file consent before this version are dropped
-- (they are formed again only with memory consent).
DELETE FROM embedding_sources WHERE source_type = 'memory';
