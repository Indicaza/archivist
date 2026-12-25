-- Schema version 40. Forgetting one memory reaches what was built from it.
--
-- A forgotten memory's source messages stay in their conversation, but stop
-- being memory material: summaries no longer quote them, formation does not
-- read them again, and recall into other conversations skips them. One row
-- per source message, kept across restarts; a later explicit request in a
-- new message is unaffected. (Archived and rejected memories withhold their
-- sources for as long as they stay archived or rejected, from their own
-- state: no row is needed for them.)
ALTER TABLE memory_suppressions ADD COLUMN source_type TEXT;
ALTER TABLE memory_suppressions ADD COLUMN source_id TEXT;

CREATE INDEX memory_suppressions_source_index ON memory_suppressions(source_type, source_id) WHERE source_id IS NOT NULL;

-- A deleted message needs no withholding.
CREATE TRIGGER memory_suppressions_message_delete
AFTER DELETE ON messages
BEGIN
  DELETE FROM memory_suppressions WHERE source_type = 'chat-message' AND source_id = old.id;
END;
