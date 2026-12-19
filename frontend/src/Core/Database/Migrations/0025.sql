-- Schema version 25.
-- OpenAI shut gpt-5-mini down on 11 December 2026. The built-in Archivist
-- Default agent was seeded with it (version 8), so it moves to OpenAI's
-- replacement, gpt-6.1-terra. Agents people made keep their model; the
-- Agent editor offers them the switch.

UPDATE agents
SET generation_config = replace(generation_config, '"model":"gpt-5-mini"', '"model":"gpt-6.1-terra"')
WHERE id = '00000000-0000-4000-8000-000000000001'
  AND is_built_in = 1
  AND generation_config LIKE '%"model":"gpt-5-mini"%';
