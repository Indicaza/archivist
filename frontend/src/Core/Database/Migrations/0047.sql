-- Cloud consent that preparation gave before migration 46 recorded it
-- (PREPARATION.md, "Withdrawing approval").
--
-- Migration 46 attributed consent to the cloud approval only while the
-- approval still covered the Library. Consent preparation gave under an
-- approval that was withdrawn or narrowed before the upgrade stayed, looking
-- like a person's own, and kept Library text going to the provider.
--
-- Consent is preparation's when it was given as preparation applied its
-- policy: files consent within a minute before to an hour after
-- policy_applied_at (the semantic index writes it just after), librarian
-- consent within a minute of the initial librarian pass being planned (the
-- same transaction). Consent given before preparation existed for the
-- Library, while it had not applied its policy, or well apart from it
-- (librarian consent: well before the pass), is a person's and is kept.
-- Where the two can't be told apart, it is treated as preparation's, so it
-- needs the approval to continue.
--
-- Migration 46 also recorded as the approval's consent that a person had
-- given themselves, when the approval covered the Library at the upgrade.
--
-- Step 0 clears a recorded grant whose consent is established as a
-- person's. Step 1 records preparation's (or ambiguous) consent as the
-- approval's. Step 2 takes back what the current approval doesn't cover, as
-- withdrawing it does, so nothing is sent until it is approved again. Local
-- destinations send nothing and are left alone.

-- 0. A person's own consent is not the approval's.
UPDATE library_preparation
SET cloud_embeddings_destination = NULL
WHERE cloud_embeddings_destination IS NOT NULL
  AND policy_applied_at IS NOT NULL
  AND EXISTS (
    SELECT 1 FROM semantic_source_consents c
    WHERE c.library_id = library_preparation.library_id AND c.source_class = 'files'
      AND c.destination = library_preparation.cloud_embeddings_destination
      AND (julianday(c.consented_at) < julianday(library_preparation.created_at)
           OR julianday(c.consented_at) < julianday(library_preparation.policy_applied_at) - 60.0 / 86400
           OR julianday(c.consented_at) > julianday(library_preparation.policy_applied_at) + 1.0 / 24)
  );

UPDATE library_preparation
SET cloud_librarian = 0
WHERE cloud_librarian = 1
  AND EXISTS (
    SELECT 1 FROM knowledge_librarian_settings s
    WHERE s.library_id = library_preparation.library_id AND s.ai_consented_at IS NOT NULL
      AND (julianday(s.ai_consented_at) < julianday(library_preparation.created_at)
           OR EXISTS (SELECT 1 FROM librarian_initial_passes p
                      WHERE p.library_id = s.library_id AND julianday(s.ai_consented_at) < julianday(p.created_at) - 60.0 / 86400))
  );

-- 1. Attribute.
UPDATE library_preparation
SET cloud_embeddings_destination = (
  SELECT c.destination FROM semantic_source_consents c
  WHERE c.library_id = library_preparation.library_id AND c.source_class = 'files' AND c.destination != 'local'
    AND julianday(c.consented_at) >= julianday(library_preparation.created_at)
    AND julianday(c.consented_at) BETWEEN julianday(library_preparation.policy_applied_at) - 60.0 / 86400
                                      AND julianday(library_preparation.policy_applied_at) + 1.0 / 24
  ORDER BY c.consented_at LIMIT 1
)
WHERE cloud_embeddings_destination IS NULL
  AND policy_applied_at IS NOT NULL
  AND EXISTS (
    SELECT 1 FROM semantic_source_consents c
    WHERE c.library_id = library_preparation.library_id AND c.source_class = 'files' AND c.destination != 'local'
      AND julianday(c.consented_at) >= julianday(library_preparation.created_at)
      AND julianday(c.consented_at) BETWEEN julianday(library_preparation.policy_applied_at) - 60.0 / 86400
                                        AND julianday(library_preparation.policy_applied_at) + 1.0 / 24
  );

UPDATE library_preparation
SET cloud_librarian = 1
WHERE cloud_librarian = 0
  AND EXISTS (
    SELECT 1 FROM knowledge_librarian_settings s
    JOIN librarian_initial_passes p ON p.library_id = s.library_id
    WHERE s.library_id = library_preparation.library_id
      AND s.ai_consented_at IS NOT NULL
      AND julianday(s.ai_consented_at) >= julianday(library_preparation.created_at)
      AND abs(julianday(s.ai_consented_at) - julianday(p.created_at)) <= 60.0 / 86400
  );

-- 2. Take back what the current approval doesn't cover. Mirrors
-- Preparation::policyFor: automatic on, approved for this destination and
-- purpose, and in scope ("all", or a Library added after the approval).
CREATE TEMP TABLE approval_0047 AS
SELECT
  COALESCE(json_extract(settings, '$.automatic'), 1) = 1
    AND COALESCE(json_extract(settings, '$.cloudApproved'), 0) = 1 AS approved,
  COALESCE(json_extract(settings, '$.cloudDestination'), 'openai') AS destination,
  COALESCE(json_extract(settings, '$.cloudEmbeddings'), 1) = 1 AS embeddings,
  COALESCE(json_extract(settings, '$.cloudLibrarian'), 1) = 1 AS librarian,
  COALESCE(json_extract(settings, '$.cloudScope'), 'new') AS scope,
  json_extract(settings, '$.cloudApprovedAt') AS approved_at
FROM background_settings WHERE id = 1 AND json_valid(settings);

-- A profile that never saved settings has never approved anything.
INSERT INTO approval_0047 (approved, destination, embeddings, librarian, scope, approved_at)
SELECT 0, 'openai', 1, 1, 'new', NULL WHERE NOT EXISTS (SELECT 1 FROM approval_0047);

CREATE TEMP TABLE uncovered_0047 AS
SELECT p.library_id,
  p.cloud_embeddings_destination IS NOT NULL AND NOT (
    a.approved AND a.embeddings AND a.destination = p.cloud_embeddings_destination
    AND (a.scope = 'all' OR (p.origin = 'new' AND (a.approved_at IS NULL OR l.created_at >= a.approved_at)))
  ) AS embeddings,
  p.cloud_librarian = 1 AND NOT (
    a.approved AND a.librarian
    AND (a.scope = 'all' OR (p.origin = 'new' AND (a.approved_at IS NULL OR l.created_at >= a.approved_at)))
  ) AS librarian
FROM library_preparation p
JOIN libraries l ON l.id = p.library_id
CROSS JOIN approval_0047 a;

DELETE FROM semantic_source_consents
WHERE source_class IN ('files', 'wiki')
  AND EXISTS (
    SELECT 1 FROM uncovered_0047 u JOIN library_preparation p ON p.library_id = u.library_id
    WHERE u.embeddings AND u.library_id = semantic_source_consents.library_id
      AND p.cloud_embeddings_destination = semantic_source_consents.destination
  );

UPDATE semantic_library_settings
SET enabled = 0, consented_at = NULL, paused = 0, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
WHERE library_id IN (SELECT library_id FROM uncovered_0047 WHERE embeddings);

UPDATE knowledge_librarian_settings
SET ai_consented_at = NULL, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
WHERE library_id IN (SELECT library_id FROM uncovered_0047 WHERE librarian);

-- Applied again if the approval comes back.
UPDATE library_preparation
SET cloud_embeddings_destination = NULL, policy_applied_at = NULL, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
WHERE library_id IN (SELECT library_id FROM uncovered_0047 WHERE embeddings);

UPDATE library_preparation
SET cloud_librarian = 0, updated_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
WHERE library_id IN (SELECT library_id FROM uncovered_0047 WHERE librarian);

DROP TABLE uncovered_0047;
DROP TABLE approval_0047;
