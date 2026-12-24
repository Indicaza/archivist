-- Schema version 31.
-- Each message records the Agent it belongs to (messages.agent_id), so
-- recall across conversations follows who said or heard it, not which Agent
-- a chat happens to be assigned to now. Reassigning a chat or deleting an
-- Agent no longer hands its private history to another Agent. There is no
-- foreign key on purpose: a deleted Agent's messages keep their owner.
--
-- Backfill, best evidence first: the run that answered the message
-- (ai_runs, then context_runs), then the chat's Agent at upgrade time, then
-- the built-in Agent.

ALTER TABLE messages
ADD COLUMN agent_id TEXT;

UPDATE messages
SET agent_id = (
  SELECT ai_runs.agent_id
  FROM ai_runs
  WHERE ai_runs.assistant_message_id = messages.id
     OR ai_runs.user_message_id = messages.id
  ORDER BY ai_runs.started_at ASC
  LIMIT 1
)
WHERE agent_id IS NULL;

UPDATE messages
SET agent_id = (
  SELECT context_runs.agent_id
  FROM context_runs
  WHERE context_runs.assistant_message_id = messages.id
     OR context_runs.user_message_id = messages.id
  ORDER BY context_runs.created_at ASC
  LIMIT 1
)
WHERE agent_id IS NULL;

UPDATE messages
SET agent_id = (
  SELECT chats.agent_id
  FROM chats
  WHERE chats.id = messages.chat_id
)
WHERE agent_id IS NULL;

UPDATE messages
SET agent_id = '00000000-0000-4000-8000-000000000001'
WHERE agent_id IS NULL;

CREATE INDEX messages_agent_id_index
  ON messages(agent_id);
