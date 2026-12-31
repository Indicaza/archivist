-- Schema version 43. One-turn file metadata and reviewable chat actions.
--
-- messages.turn_sources: the local files a person attached to that one
-- message, as JSON [{name, path, bytes, status, reason}]. Metadata only:
-- the text was sent once and is never stored, so later turns don't resend
-- it and Retry reads the files again.
--
-- chat_actions: organizing changes an assistant proposed in a conversation
-- (create a project, move the chat, use or stop using a Library, start a
-- related chat). Nothing changes until the person applies one; a target
-- that changed meanwhile fails closed as stale.
ALTER TABLE messages ADD COLUMN turn_sources TEXT;

CREATE TABLE IF NOT EXISTS chat_actions (
  id TEXT PRIMARY KEY,
  chat_id TEXT NOT NULL,
  run_id TEXT,
  message_id TEXT,
  action TEXT NOT NULL CHECK (
    action IN ('create_project', 'move_chat', 'link_library', 'unlink_library', 'start_chat')
  ),
  input_json TEXT NOT NULL DEFAULT '{}',
  summary TEXT NOT NULL,
  status TEXT NOT NULL DEFAULT 'pending' CHECK (
    status IN ('pending', 'applied', 'declined', 'failed', 'stale')
  ),
  result_json TEXT,
  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ', 'now')),
  decided_at TEXT,
  FOREIGN KEY (chat_id) REFERENCES chats(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS chat_actions_chat_index ON chat_actions (chat_id, created_at);
