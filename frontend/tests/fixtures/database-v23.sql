-- A small Library at schema version 23, for the upgrade test (M1 6a).
-- Applied to a database migrated to v23; every id is fixed so the test can
-- check that each row and relationship survives the upgrade. No real data.

INSERT INTO libraries (id, name, description, root_path, created_at, updated_at) VALUES
  ('lib-main', 'Fixture Library', 'Notes for the upgrade test', '/fixture/library', '2026-01-01T00:00:00.000Z', '2026-01-01T00:00:00.000Z'),
  ('lib-tree', 'Fixture Library (feature)', NULL, '/fixture/library-feature', '2026-01-02T00:00:00.000Z', '2026-01-02T00:00:00.000Z');

INSERT INTO library_worktrees (library_id, anchor_library_id, repository_key, worktree_path, origin, created_branch, base_ref) VALUES
  ('lib-tree', 'lib-main', 'repo:fixture', '/fixture/library-feature', 'created', 'feature/fixture', 'main');

INSERT INTO library_scans (id, library_id, status, completed_at, discovered_file_count, cataloged_file_count) VALUES
  ('scan-1', 'lib-main', 'complete', '2026-01-01T00:01:00.000Z', 2, 2);

INSERT INTO library_files (id, library_id, relative_path, name, extension, size_bytes, modified_at, last_seen_scan_id) VALUES
  ('file-readme', 'lib-main', 'README.md', 'README.md', 'md', 42, '2026-01-01T00:00:00.000Z', 'scan-1'),
  ('file-notes', 'lib-main', 'notes/ünïcode notes.txt', 'ünïcode notes.txt', 'txt', 31, '2026-01-01T00:00:00.000Z', 'scan-1');

INSERT INTO library_documents (library_file_id, library_id, status, content_hash, source_modified_at, source_size_bytes, chunk_count) VALUES
  ('file-readme', 'lib-main', 'indexed', 'hash-readme', '2026-01-01T00:00:00.000Z', 42, 1),
  ('file-notes', 'lib-main', 'indexed', 'hash-notes', '2026-01-01T00:00:00.000Z', 31, 1);

INSERT INTO library_chunks (id, library_file_id, library_id, ordinal, start_line, end_line, content, estimated_tokens, content_hash) VALUES
  ('chunk-readme-0', 'file-readme', 'lib-main', 0, 1, 2, 'Fixture readme about the harbour archive.', 8, 'chunk-hash-readme'),
  ('chunk-notes-0', 'file-notes', 'lib-main', 0, 1, 1, 'Ünïcode notes mention lighthouse keepers.', 7, 'chunk-hash-notes');

INSERT INTO collections (id, name, position) VALUES
  ('col-root', 'Fixture Collection', 0);
INSERT INTO collections (id, parent_collection_id, name, position) VALUES
  ('col-child', 'col-root', 'Nested', 0);

INSERT INTO chats (id, library_id, title, type, agent_id) VALUES
  ('chat-1', 'lib-main', 'Upgrade chat', 'standard', '00000000-0000-4000-8000-000000000001');

INSERT INTO collection_items (id, collection_id, item_type, item_id, position) VALUES
  ('item-lib', 'col-root', 'library', 'lib-main', 0),
  ('item-chat', 'col-root', 'chat', 'chat-1', 1);

INSERT INTO collection_agents (id, collection_id, agent_id, is_default) VALUES
  ('col-agent-1', 'col-root', '00000000-0000-4000-8000-000000000001', 1);

INSERT INTO chat_agents (chat_id, agent_id, position) VALUES
  ('chat-1', '00000000-0000-4000-8000-000000000001', 0);

INSERT INTO chat_file_attachments (id, chat_id, library_file_id) VALUES
  ('attach-1', 'chat-1', 'file-readme');

INSERT INTO messages (id, chat_id, role, content, status, created_at) VALUES
  ('msg-user', 'chat-1', 'user', 'Where is the harbour archive described?', 'complete', '2026-01-03T00:00:00.000Z'),
  ('msg-assistant', 'chat-1', 'assistant', 'The readme describes the harbour archive.', 'complete', '2026-01-03T00:00:01.000Z');

UPDATE app_settings
  SET selected_library_id = 'lib-main', selected_chat_id = 'chat-1', selected_collection_id = 'col-root'
  WHERE id = 1;

INSERT INTO context_runs (id, chat_id, user_message_id, assistant_message_id, provider, model, agent_id, snapshot_json) VALUES
  ('ctx-1', 'chat-1', 'msg-user', 'msg-assistant', 'mock', 'mock-model', '00000000-0000-4000-8000-000000000001', '{"messages":2}');

INSERT INTO ai_runs (id, chat_id, library_id, agent_id, user_message_id, assistant_message_id, context_run_id, context_compiler_id, context_compiler_version, status, phase, provider, model, final_response, completed_at, workspace_root, repository_key) VALUES
  ('run-1', 'chat-1', 'lib-main', '00000000-0000-4000-8000-000000000001', 'msg-user', 'msg-assistant', 'ctx-1', 'recent-history', 1, 'completed', 'run.completed', 'mock', 'mock-model', 'The readme describes the harbour archive.', '2026-01-03T00:00:02.000Z', '/fixture/library', 'repo:fixture');

INSERT INTO ai_run_events (id, run_id, sequence, event_type, payload_json) VALUES
  ('event-1', 'run-1', 1, 'run.started', '{}'),
  ('event-2', 'run-1', 2, 'run.completed', '{"status":"completed"}');

INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, status, input_json, output_json, duration_ms) VALUES
  ('tool-1', 'run-1', 'list_directory', 'read-only', 'completed', '{"path":""}', '{"entries":2}', 3.5);

INSERT INTO ai_edit_proposals (id, run_id, chat_id, library_id, agent_id, provider, model, summary, status) VALUES
  ('proposal-1', 'run-1', 'chat-1', 'lib-main', '00000000-0000-4000-8000-000000000001', 'mock', 'mock-model', 'Add a line to the readme', 'completed');

INSERT INTO ai_edit_operations (id, proposal_id, ordinal, operation_type, status, source_path, before_content, after_content, after_hash) VALUES
  ('op-1', 'proposal-1', 1, 'patch_file', 'completed', 'README.md', 'old', 'new', '0000000000000000000000000000000000000000000000000000000000000000');

INSERT INTO workspace_change_events (id, library_id, repository_key, kind, evidence, actor_type, run_id, chat_id, proposal_id, path) VALUES
  ('change-1', 'lib-main', 'repo:fixture', 'file.modified', 'performed', 'agent', 'run-1', 'chat-1', 'proposal-1', 'README.md');

INSERT INTO knowledge_pages (id, library_id, slug, title, page_type, content, content_hash, origin) VALUES
  ('page-1', 'lib-main', 'harbour-archive', 'Harbour archive', 'topic', 'The harbour archive keeps lighthouse logs.', 'page-hash-1', 'ai');

INSERT INTO knowledge_claims (id, library_id, page_id, claim_type, statement, statement_key, content_hash, confidence, verification_status, origin) VALUES
  ('claim-1', 'lib-main', 'page-1', 'fact', 'The archive keeps lighthouse logs.', 'archive-keeps-logs', 'claim-hash-1', 0.8, 'supported', 'ai');

INSERT INTO knowledge_citations (id, library_id, claim_id, library_file_id, relative_path, chunk_id, chunk_hash, quote, quote_key) VALUES
  ('cite-1', 'lib-main', 'claim-1', 'file-readme', 'README.md', 'chunk-readme-0', 'chunk-hash-readme', 'harbour archive', 'harbour-archive');

INSERT INTO knowledge_jobs (id, library_id, job_type, status, request_key, progress) VALUES
  ('job-1', 'lib-main', 'generate-page', 'completed', 'generate:harbour', 100);

INSERT INTO knowledge_revisions (id, library_id, page_id, revision, title, page_type, status, content, content_hash, change_kind, actor_type) VALUES
  ('rev-1', 'lib-main', 'page-1', 1, 'Harbour archive', 'topic', 'active', 'The harbour archive keeps lighthouse logs.', 'page-hash-1', 'create', 'ai');

INSERT INTO semantic_library_settings (library_id, enabled) VALUES ('lib-main', 0);
