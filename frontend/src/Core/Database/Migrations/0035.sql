-- Schema version 35.
-- Hats, corrected: each message keeps the Hat it was written under, so a
-- conversation that changes Hat never hands its earlier messages to the new
-- one; the learner marks the messages it read, one by one; learning can be
-- reset while a pass is in flight; a Hat can have a picture. Additive only:
-- profiles that already ran version 34 upgrade in place.
-- See frontend/src/Core/Domains/UserIntelligence/USER_INTELLIGENCE.md.

-- A file name in the profile's hat-images folder.
ALTER TABLE user_hats ADD COLUMN picture TEXT NOT NULL DEFAULT '';
-- Clearing learned notes or turning learning off stamps this; a learning
-- pass that started before it writes nothing.
ALTER TABLE user_hats ADD COLUMN learning_reset_at TEXT;

-- The Hat a message was written under. Never changed afterwards, except to
-- NULL when its Hat is deleted. NULL reaches no other conversation.
ALTER TABLE messages ADD COLUMN hat_id TEXT;
-- When the opt-in learner read this message of the person's.
ALTER TABLE messages ADD COLUMN learned_at TEXT;

-- Backfill only from evidence: the run that wrote or answered the message
-- pinned its Hat when it started. A message no run touched stays NULL.
UPDATE messages
SET hat_id = (
  SELECT ai_runs.hat_id FROM ai_runs
  WHERE ai_runs.user_message_id = messages.id
  ORDER BY ai_runs.started_at ASC LIMIT 1
)
WHERE hat_id IS NULL;

UPDATE messages
SET hat_id = (
  SELECT ai_runs.hat_id FROM ai_runs
  WHERE ai_runs.assistant_message_id = messages.id
  ORDER BY ai_runs.started_at ASC LIMIT 1
)
WHERE hat_id IS NULL;

-- What the version-34 learner already read (chats.learned_through, no
-- longer used) stays read.
UPDATE messages
SET learned_at = (SELECT chats.learned_through FROM chats WHERE chats.id = messages.chat_id)
WHERE role = 'user'
  AND created_at <= (SELECT chats.learned_through FROM chats WHERE chats.id = messages.chat_id);

CREATE INDEX messages_by_hat_agent ON messages(hat_id, agent_id);
CREATE INDEX messages_unlearned ON messages(hat_id, chat_id) WHERE role = 'user' AND learned_at IS NULL;

-- Evidence points at the messages; it no longer copies their text.
UPDATE user_observations
SET evidence_json = (
  SELECT json_group_array(json_remove(value, '$.excerpt')) FROM json_each(user_observations.evidence_json)
)
WHERE evidence_json LIKE '%excerpt%';
