-- Schema version 32.
-- Migration 31 gave every older message an owner, falling back to the
-- chat's Agent at upgrade time and then to the built-in Agent when no run
-- recorded who answered it. That guess could hand a reassigned chat's
-- history to its new Agent. A message is now owned only on evidence: the
-- run that answered it (ai_runs, then context_runs). Without one its owner
-- is unknown (NULL), and recall beyond its own chat reaches no one with it.

UPDATE messages
SET agent_id = NULL
WHERE NOT EXISTS (
    SELECT 1 FROM ai_runs
    WHERE ai_runs.assistant_message_id = messages.id
       OR ai_runs.user_message_id = messages.id
  )
  AND NOT EXISTS (
    SELECT 1 FROM context_runs
    WHERE context_runs.assistant_message_id = messages.id
       OR context_runs.user_message_id = messages.id
  );
