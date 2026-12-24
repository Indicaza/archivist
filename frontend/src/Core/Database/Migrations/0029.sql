-- Schema version 29.
-- "Edit Studio drafts" (studio.edit) is a new default Agent permission. The
-- agent editor saves the whole permission list, so an Agent saved before it
-- existed would lack it. Agents that still have every earlier default get it;
-- one a person restricted stays as it is. Agents that never saved a policy
-- ('{}') follow the defaults and need no change.
UPDATE agents
SET policy_config = json_insert(policy_config, '$.permissions[#]', 'studio.edit')
WHERE json_valid(policy_config)
  AND json_type(policy_config, '$.permissions') = 'array'
  AND (SELECT count(DISTINCT value) FROM json_each(policy_config, '$.permissions')
       WHERE value IN ('library.read', 'library.propose_edits', 'workspace.arrange', 'models.paid')) = 4
  AND NOT EXISTS (SELECT 1 FROM json_each(policy_config, '$.permissions') WHERE value = 'studio.edit');
