-- Schema version 37.
-- Librarian findings gain the kind "duplicate-memory": maintenance notices
-- remembered notes of a Library that repeat each other. SQLite cannot change
-- a CHECK constraint, so the table is rebuilt (12-step recipe) with the same
-- columns, keys and index.

CREATE TABLE knowledge_librarian_findings_new (
  id TEXT PRIMARY KEY,
  library_id TEXT NOT NULL,
  librarian TEXT NOT NULL CHECK (
    librarian IN ('maintenance', 'research', 'verification')
  ),
  kind TEXT NOT NULL CHECK (
    kind IN ('stale-citation', 'unsupported-claim', 'contradiction', 'suspicious-assumption', 'coverage-gap', 'deprecation-candidate', 'duplicate-memory')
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
