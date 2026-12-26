-- Memories as a schema-39 profile holds them (tests/core_database_test.cpp,
-- existingMemoriesAreClassifiedOnUpgrade). Loaded after database-v23.sql
-- into a database migrated to 39. Every row is at hash_version 2 with the
-- "normal" sensitivity migration 38 defaulted to, as the code before the
-- corrective pass left them. Synthetic: no real profile data.
INSERT INTO memories (id, kind, scope, agent_id, hat_id, library_id, chat_id, subject, property, content, statement_type, sensitivity, formed_by, derived,
                      origin, status, review_status, importance, confidence, valid_from, valid_until, superseded_by, revision, previous_id, sources_json,
                      content_hash, hash_version, created_at, updated_at) VALUES
  ('m-ferry', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'ferry', 'schedule', 'The ferry leaves at nine.', 'fact', 'normal', 'static', 0,
   'person', 'active', 'unreviewed', 0.6, 0.85, '2026-11-02T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-ferry', 2, '2026-11-02T10:00:00.000Z', '2026-11-02T10:00:00.000Z'),
  ('m-ferry-old', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'ferry', 'schedule', 'The ferry leaves at eight.', 'fact', 'normal', 'static', 0,
   'person', 'superseded', 'unreviewed', 0.6, 0.85, '2026-10-01T10:00:00.000Z', '2026-11-02T10:00:00.000Z', 'm-ferry', 1, NULL, '[]', 'h-ferry-old', 2,
   '2026-10-01T10:00:00.000Z', '2026-11-02T10:00:00.000Z'),
  ('m-therapy-old', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'appointments', '', 'I see Dr Lune for my anxiety on Mondays.', 'fact', 'normal',
   'static', 0, 'person', 'superseded', 'rejected', 0.6, 0.85, '2026-10-05T10:00:00.000Z', NULL, 'm-therapy', 1, NULL, '[]', 'h-therapy-old', 2,
   '2026-10-05T10:00:00.000Z', '2026-10-06T10:00:00.000Z'),
  ('m-therapy', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'appointments', '', 'My therapist sees me on Tuesdays.', 'fact', 'normal', 'person',
   0, 'person', 'active', 'approved', 0.6, 0.9, '2026-10-05T10:00:00.000Z', NULL, NULL, 2, 'm-therapy-old',
   '[{"type":"person-edit","id":"m-therapy"}]', 'h-therapy', 2, '2026-10-06T10:00:00.000Z', '2026-10-06T10:00:00.000Z'),
  ('m-vault', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'vault', '', 'The vault password is hunter22.', 'fact', 'normal', 'static', 0,
   'person', 'active', 'unreviewed', 0.6, 0.85, '2026-11-03T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-vault', 2, '2026-11-03T10:00:00.000Z', '2026-11-03T10:00:00.000Z'),
  ('m-episode', 'episodic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'conversation chat-fixture', '',
   'On 2026-11-01, in “Week plan”, the person started with: “I was diagnosed with diabetes last week.” Outcome: We decided to buy new ropes.', 'observation',
   'normal', 'static', 1, 'summary', 'active', 'unreviewed', 0.3, 0.7, '2026-11-01T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-episode', 2,
   '2026-11-01T10:00:00.000Z', '2026-11-01T10:00:00.000Z'),
  ('m-medication', 'semantic', 'agent', 'agent-a', 'hat-1', 'lib-main', NULL, 'ferry routine', '', 'I take heart medication before the ferry.', 'fact', 'normal',
   'person', 0, 'person', 'archived', 'approved', 0.6, 0.9, '2026-11-04T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-medication', 2,
   '2026-11-04T10:00:00.000Z', '2026-11-04T10:00:00.000Z'),
  ('m-odo', 'semantic', 'agent', 'agent-b', 'hat-2', 'lib-tree', NULL, 'harbour master', 'identity', 'The harbour master is Odo Venn.', 'fact', 'normal',
   'local-ai', 0, 'person', 'active', 'unreviewed', 0.6, 0.85, '2026-11-05T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-odo', 2,
   '2026-11-05T10:00:00.000Z', '2026-11-05T10:00:00.000Z'),
  ('m-bank', 'semantic', 'hat', NULL, 'hat-2', 'lib-tree', NULL, 'money', '', 'My salary barely covers the rent this month.', 'fact', 'normal', 'person', 0,
   'person', 'active', 'approved', 0.6, 0.9, '2026-11-06T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-bank', 2, '2026-11-06T10:00:00.000Z', '2026-11-06T10:00:00.000Z'),
  ('m-plan', 'working', 'agent', 'agent-a', 'hat-1', 'lib-main', 'chat-fixture', 'plan', '', 'Next: draft the rope order.', 'plan', 'normal', 'static', 0,
   'person', 'active', 'unreviewed', 0.4, 0.85, '2026-11-07T10:00:00.000Z', NULL, NULL, 1, NULL, '[]', 'h-plan', 2, '2026-11-07T10:00:00.000Z', '2026-11-07T10:00:00.000Z');

-- Memories already embedded for a cloud destination, with consent for
-- lib-main's memories.
INSERT INTO semantic_source_consents (library_id, source_class, destination) VALUES ('lib-main', 'memories', 'openai');
INSERT INTO embedding_sources (source_type, source_id, scope_type, scope_id, content_hash) VALUES
  ('memory', 'm-ferry', 'library', 'lib-main', 'h-ferry'),
  ('memory', 'm-therapy', 'library', 'lib-main', 'h-therapy'),
  ('memory', 'm-bank', 'library', 'lib-tree', 'h-bank');
INSERT INTO embedding_vectors (content_hash, model, dimensions, input_version, vector) VALUES
  ('h-ferry', 'text-embedding-3-small', 2, 1, zeroblob(8)),
  ('h-therapy', 'text-embedding-3-small', 2, 1, zeroblob(8));
