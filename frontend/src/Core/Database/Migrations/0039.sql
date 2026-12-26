-- Schema version 39.
-- Wiki relations name what they mean (Knowledge/KNOWLEDGE.md, "Aliases and
-- relations"). relation_type stays the coarse kind retrieval follows
-- (depends-on, part-of, ...); predicate is the wording a person or the
-- generator chose for it, such as "implements", "controls" or "supplied by".
-- NULL for relations recorded before this version.
ALTER TABLE knowledge_relations ADD COLUMN predicate TEXT
  CHECK (predicate IS NULL OR (length(predicate) BETWEEN 1 AND 40));

-- Librarian findings gain three kinds (Knowledge/LIBRARIAN.md, "Memory
-- curation"): "stale-memory" (a temporary note outlived its conversation),
-- "memory-conflict" (a remembered note disagrees with a current Library
-- document) and "relationship-suggestion" (a note or claim that seems to
-- belong with a Wiki page). Same rebuild as migration 37.

CREATE TABLE knowledge_librarian_findings_new (
  id TEXT PRIMARY KEY,
  library_id TEXT NOT NULL,
  librarian TEXT NOT NULL CHECK (
    librarian IN ('maintenance', 'research', 'verification')
  ),
  kind TEXT NOT NULL CHECK (
    kind IN ('stale-citation', 'unsupported-claim', 'contradiction', 'suspicious-assumption', 'coverage-gap', 'deprecation-candidate', 'duplicate-memory',
      'stale-memory', 'memory-conflict', 'relationship-suggestion')
  ),
  status TEXT NOT NULL DEFAULT 'open' CHECK (
    status IN ('open', 'proposed', 'dismissed', 'resolved')
  ),
  title TEXT NOT NULL,
  detail TEXT NOT NULL DEFAULT '',
  page_id TEXT,
  claim_id TEXT,
  related_claim_id TEXT,
  evidence TEXT NOT NULL DEFAULT '[]',
  proposal_id TEXT,
  run_id TEXT,
  job_id TEXT,
  fingerprint TEXT NOT NULL,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  resolved_at TEXT,
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE,
  FOREIGN KEY (page_id)
    REFERENCES knowledge_pages(id)
    ON DELETE CASCADE,
  FOREIGN KEY (proposal_id)
    REFERENCES knowledge_proposals(id)
    ON DELETE SET NULL,
  UNIQUE (library_id, fingerprint)
);

INSERT INTO knowledge_librarian_findings_new (
  id, library_id, librarian, kind, status, title, detail, page_id, claim_id, related_claim_id,
  evidence, proposal_id, run_id, job_id, fingerprint, created_at, updated_at, resolved_at
)
SELECT
  id, library_id, librarian, kind, status, title, detail, page_id, claim_id, related_claim_id,
  evidence, proposal_id, run_id, job_id, fingerprint, created_at, updated_at, resolved_at
FROM knowledge_librarian_findings;

DROP TABLE knowledge_librarian_findings;

ALTER TABLE knowledge_librarian_findings_new RENAME TO knowledge_librarian_findings;

CREATE INDEX knowledge_librarian_findings_status_index
  ON knowledge_librarian_findings(library_id, status, created_at);
