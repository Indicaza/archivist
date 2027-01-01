-- Library preparation records what it needs to report truthfully and to
-- take back consent (PREPARATION.md).
--
-- What the reusable cloud-processing approval turned on, per Library, so
-- withdrawing the approval can take it back (PREPARATION.md, "Withdrawing
-- approval").
--
-- cloud_embeddings_destination: the destination preparation consented to
-- for this Library's files and Wiki text because the approval covered it.
-- cloud_librarian: preparation turned librarians on and recorded their
-- consent because the approval covered it.
--
-- Consent a person gave a Library themselves is never recorded here, so
-- withdrawing the approval leaves it alone.
--
-- keyword_error: why keyword indexing stopped, kept apart from last_error
-- (the folder walk), so a failed index is never reported as ready.
ALTER TABLE library_preparation ADD COLUMN cloud_embeddings_destination TEXT;
ALTER TABLE library_preparation ADD COLUMN cloud_librarian INTEGER NOT NULL DEFAULT 0 CHECK (
  cloud_librarian IN (0, 1)
);
ALTER TABLE library_preparation ADD COLUMN keyword_error TEXT;

-- Until now a keyword failure was recorded as last_error.
UPDATE library_preparation SET keyword_error = last_error, last_error = NULL WHERE last_error = 'Keyword indexing failed.';

-- Profiles that already approved: what preparation turned on under that
-- approval. A Library that existed before migration 44 ("existing") was only
-- reached when the approval covered every Library.
UPDATE library_preparation
SET cloud_embeddings_destination = (
  SELECT COALESCE(json_extract(settings, '$.cloudDestination'), 'openai') FROM background_settings WHERE id = 1 AND json_valid(settings)
)
WHERE policy_applied_at IS NOT NULL
  AND EXISTS (
    SELECT 1 FROM background_settings
    WHERE id = 1 AND json_valid(settings)
      AND json_extract(settings, '$.cloudApproved') = 1
      AND (library_preparation.origin = 'new' OR json_extract(settings, '$.cloudScope') = 'all')
  )
  AND EXISTS (
    SELECT 1 FROM semantic_source_consents c
    WHERE c.library_id = library_preparation.library_id
      AND c.source_class = 'files'
      AND c.destination = (SELECT COALESCE(json_extract(settings, '$.cloudDestination'), 'openai') FROM background_settings WHERE id = 1 AND json_valid(settings))
  );

UPDATE library_preparation
SET cloud_librarian = 1
WHERE EXISTS (SELECT 1 FROM librarian_initial_passes p WHERE p.library_id = library_preparation.library_id)
  AND EXISTS (
    SELECT 1 FROM background_settings
    WHERE id = 1 AND json_valid(settings)
      AND json_extract(settings, '$.cloudApproved') = 1
      AND (library_preparation.origin = 'new' OR json_extract(settings, '$.cloudScope') = 'all')
  );
