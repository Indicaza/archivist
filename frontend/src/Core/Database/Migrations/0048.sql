-- Schema version 48.
-- The built-in Agent, and Agents whose context settings were never changed,
-- move from the recent-history v1 compiler to Context Assembly v3.
--
-- recent-history only sends the conversation (and automatic Library
-- excerpts): it never reads memories, the Wiki, approved notes or other
-- conversations, so "Remember from conversations" stored memories that no
-- reply could use. Every Agent made from the defaults had it (AgentDefaults
-- now starts Agents on v3). Only Agents still on the untouched seed
-- settings move; an Agent whose compiler or budgets a person chose keeps
-- them. Who may read what, and where device-only material may go, is the
-- reader's rule (Memory/MEMORY.md), not the compiler's, so nothing here
-- widens access. The next save records the change as a new Agent version.

UPDATE agents
SET context_compiler_id = 'context-assembly',
    context_compiler_version = 3,
    updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
WHERE context_compiler_id = 'recent-history'
  AND context_compiler_version = 1
  AND json_valid(context_compiler_config)
  AND json_extract(context_compiler_config, '$.totalTokens') = 32000
  AND json_extract(context_compiler_config, '$.responseTokenReserve') = 4000
  AND (SELECT count(*) FROM json_each(context_compiler_config)) = 2;
