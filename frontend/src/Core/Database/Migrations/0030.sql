-- Schema version 30.
-- Agent definitions, format 2 (see Core/Domains/Agents/AGENTS.md). An
-- Agent's behaviour is three documents a person edits (role, personality
-- with optional structured extensions, instructions) instead of the old
-- identity, profession, doctrine, output contract and system instruction
-- fields. Existing rows stay at definition_format 1 with their old columns
-- untouched; on start the app consolidates each one (AgentLegacy) into the
-- new columns in one transaction and records what it left out as inherited
-- defaults in legacy_review. The old columns are kept as they are, so the
-- original text can always be reviewed and recovered.
ALTER TABLE agents ADD COLUMN definition_format INTEGER NOT NULL DEFAULT 1
  CHECK (definition_format IN (1, 2));
ALTER TABLE agents ADD COLUMN role TEXT NOT NULL DEFAULT '';
ALTER TABLE agents ADD COLUMN personality TEXT NOT NULL DEFAULT '';
ALTER TABLE agents ADD COLUMN personality_extensions TEXT NOT NULL DEFAULT '{}'
  CHECK (json_valid(personality_extensions));
ALTER TABLE agents ADD COLUMN instructions TEXT NOT NULL DEFAULT '';
-- {inheritedDefaults: [field], carried: [field]} from the consolidation;
-- NULL for Agents created in format 2.
ALTER TABLE agents ADD COLUMN legacy_review TEXT
  CHECK (legacy_review IS NULL OR json_valid(legacy_review));

-- Private Studio conversations belong to an identity, not to a member's
-- editable handle: deleting a member and adding another with the same
-- handle must never show it the old one's history. member_uid is the
-- immutable identity the Studio document gives each member (the Agent's id
-- for a member bound to a saved Agent). Rows from before have none: which
-- identity wrote them can't be known, so they are kept but never shown.
ALTER TABLE studio_conversations ADD COLUMN member_uid TEXT;

CREATE INDEX studio_conversations_uid_index
  ON studio_conversations(draft_id, member_uid, updated_at);
