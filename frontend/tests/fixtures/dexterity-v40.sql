-- A schema-40 profile with the records migration 41 touches or sits beside:
-- an Agent with revisions, chat runs, delegated tasks with events, and tool
-- executions at every permission level schema 40 allows. Loaded on top of
-- database-v23.sql and memories-v39.sql (core-database-test).
INSERT INTO agents (id, name, description, policy_config, definition_format, role, instructions) VALUES
  ('agent-dex', 'Fixture Engineer', 'Fixes things', '{"permissions":["library.read","library.proposeEdits"]}', 2, 'engineer', 'Be careful.');

INSERT INTO agent_versions (id, agent_id, version, definition_json, definition_hash, created_at) VALUES
  ('agent-dex-v1', 'agent-dex', 1, '{"name":"Fixture Engineer","permissions":["library.read"]}', 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa', '2026-02-01T00:00:00.000Z'),
  ('agent-dex-v2', 'agent-dex', 2, '{"name":"Fixture Engineer","permissions":["library.read","library.proposeEdits"]}', 'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb', '2026-02-02T00:00:00.000Z');

INSERT INTO messages (id, chat_id, role, content, status, created_at) VALUES
  ('msg-user-2', 'chat-1', 'user', 'Fix the add function.', 'complete', '2026-02-03T00:00:00.000Z'),
  ('msg-assistant-2', 'chat-1', 'assistant', 'I asked the engineer to fix it.', 'complete', '2026-02-03T00:00:05.000Z'),
  ('msg-user-3', 'chat-1', 'user', 'Try again.', 'complete', '2026-02-03T00:00:05.500Z'),
  ('msg-assistant-3', 'chat-1', 'assistant', 'The provider failed.', 'failed', '2026-02-03T00:00:06.000Z');

INSERT INTO ai_runs (id, chat_id, library_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, context_compiler_version, status, phase, provider, model, final_response, completed_at) VALUES
  ('run-2', 'chat-1', 'lib-main', 'agent-dex', 'msg-user-2', 'msg-assistant-2', 'recent-history', 1, 'completed', 'run.completed', 'local', 'qwen3-4b', 'I asked the engineer to fix it.', '2026-02-03T00:00:05.000Z'),
  ('run-3', 'chat-1', 'lib-main', 'agent-dex', 'msg-user-3', 'msg-assistant-3', 'recent-history', 1, 'failed', 'run.failed', 'local', 'qwen3-4b', NULL, NULL);

INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, status, input_json, output_json, error_code, error_message, requested_at, started_at, completed_at, duration_ms) VALUES
  ('exec-read', 'run-2', 'library_search', 'read-only', 'completed', '{"query":"add"}', '{"hits":1}', NULL, NULL, '2026-02-03T00:00:01.000Z', '2026-02-03T00:00:01.100Z', '2026-02-03T00:00:01.200Z', 100.5),
  ('exec-edit', 'run-2', 'edit_file', 'safe-local-mutation', 'failed', '{"path":"calc.py"}', NULL, 'stale', 'calc.py changed after it was read', '2026-02-03T00:00:02.000Z', '2026-02-03T00:00:02.100Z', '2026-02-03T00:00:02.300Z', 200),
  ('exec-delegate', 'run-2', 'agents_delegate', 'consequential', 'completed', '{"to":"engineer"}', '{"taskId":"task-parent"}', NULL, NULL, '2026-02-03T00:00:03.000Z', NULL, NULL, NULL),
  ('exec-paid', 'run-3', 'web_search', 'external-provider-action', 'cancelled', '{"q":"x"}', NULL, 'cancelled', 'Stopped', '2026-02-03T00:00:04.000Z', NULL, NULL, NULL),
  ('exec-requested', 'run-3', 'library_read', 'read-only', 'requested', '{}', NULL, NULL, NULL, '2026-02-03T00:00:04.500Z', NULL, NULL, NULL);

INSERT INTO agent_tasks (id, root_task_id, parent_task_id, depth, agent_id, agent_version_id, idempotency_key, title, contract_version, assignment_json, permissions_json, status, attempt, max_attempts, budget_limit_micros, origin_chat_id, library_id, started_at, finished_at) VALUES
  ('task-parent', 'task-parent', NULL, 0, 'agent-dex', 'agent-dex-v2', 'chat-run:run-2:abc', 'Fix add', 1, '{"objective":"Make add add."}', '["library.read","library.proposeEdits"]', 'completed', 1, 2, 500000, 'chat-1', 'lib-main', '2026-02-03T00:00:03.000Z', '2026-02-03T00:01:00.000Z'),
  ('task-child', 'task-parent', 'task-parent', 1, 'agent-dex', 'agent-dex-v1', NULL, 'Review: Fix add', 1, '{"objective":"Review it.","role":"reviewer"}', '["library.read"]', 'failed', 2, 2, NULL, NULL, 'lib-tree', '2026-02-03T00:00:30.000Z', '2026-02-03T00:00:50.000Z');

INSERT INTO agent_task_events (id, task_id, sequence, event_type, payload_json) VALUES
  ('ev-1', 'task-parent', 1, 'task.created', '{}'),
  ('ev-2', 'task-parent', 2, 'task.delegated', '{"childTaskId":"task-child"}'),
  ('ev-3', 'task-child', 1, 'task.failed', '{"reason":"budget"}');
