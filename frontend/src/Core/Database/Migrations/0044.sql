-- Schema version 44.
-- Automatic Library preparation: the profile's background processing policy,
-- spending grants and the spending ledger (reservations and usage), the
-- initial and maintenance phases per Library, per-Library preparation state,
-- embedding inputs a provider refused, the librarians' initial research
-- pass, and the "preparation" trigger for librarian runs.

CREATE TABLE background_settings (
  id INTEGER PRIMARY KEY CHECK (
    id = 1
  ),
  settings TEXT NOT NULL DEFAULT '{}',
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  )
);

-- Extra spending a person authorized for one Library, on top of the
-- profile's allowance for that purpose and phase. A maintenance grant
-- applies to one month (period 'YYYY-MM'); an initial grant has none.
CREATE TABLE spending_grants (
  id TEXT PRIMARY KEY,
  library_id TEXT NOT NULL,
  purpose TEXT NOT NULL CHECK (
    purpose IN ('embeddings', 'librarian')
  ),
  phase TEXT NOT NULL CHECK (
    phase IN ('initial', 'maintenance')
  ),
  amount_usd REAL NOT NULL DEFAULT 0 CHECK (
    amount_usd >= 0
  ),
  token_limit INTEGER NOT NULL DEFAULT 0 CHECK (
    token_limit >= 0
  ),
  period TEXT,
  note TEXT,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE
);

CREATE INDEX spending_grants_library_index
  ON spending_grants(library_id, purpose, phase);

-- Every paid (or priced-at-zero local) background request: reserved before
-- it is sent, committed with the provider's usage (or the estimate when the
-- provider reported none or the request was interrupted), released when
-- nothing was sent or the provider refused it.
CREATE TABLE spending_ledger (
  id TEXT PRIMARY KEY,
  library_id TEXT,
  purpose TEXT NOT NULL CHECK (
    purpose IN ('embeddings', 'librarian')
  ),
  phase TEXT NOT NULL CHECK (
    phase IN ('initial', 'maintenance')
  ),
  destination TEXT NOT NULL,
  model TEXT NOT NULL,
  status TEXT NOT NULL CHECK (
    status IN ('reserved', 'committed', 'released')
  ),
  price_known INTEGER NOT NULL DEFAULT 1 CHECK (
    price_known IN (0, 1)
  ),
  estimated_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
    estimated_tokens >= 0
  ),
  actual_tokens INTEGER,
  estimated_usd REAL NOT NULL DEFAULT 0 CHECK (
    estimated_usd >= 0
  ),
  actual_usd REAL,
  usage_source TEXT,
  reference TEXT,
  session TEXT NOT NULL,
  usage_day TEXT NOT NULL,
  usage_month TEXT NOT NULL,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  settled_at TEXT
);

CREATE INDEX spending_ledger_library_index
  ON spending_ledger(library_id, purpose, phase, status);

CREATE INDEX spending_ledger_day_index
  ON spending_ledger(usage_day);

CREATE INDEX spending_ledger_month_index
  ON spending_ledger(usage_month);

CREATE INDEX spending_ledger_reserved_index
  ON spending_ledger(status, session)
  WHERE status = 'reserved';

-- When a Library's initial preparation of one purpose finished; from then
-- on its work is maintenance and draws on the monthly allowance.
CREATE TABLE spending_phases (
  library_id TEXT NOT NULL,
  purpose TEXT NOT NULL CHECK (
    purpose IN ('embeddings', 'librarian')
  ),
  initial_completed_at TEXT,
  PRIMARY KEY (library_id, purpose),
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE
);

-- A Library whose semantic index already finished a pass has done its
-- initial embedding work.
INSERT INTO spending_phases (library_id, purpose, initial_completed_at)
SELECT j.scope_id, 'embeddings', MAX(j.completed_at)
FROM embedding_jobs j
INNER JOIN libraries l ON l.id = j.scope_id
WHERE j.scope_type = 'library' AND j.status = 'completed' AND j.completed_at IS NOT NULL
GROUP BY j.scope_id;

-- What the preparation workflow keeps per Library beyond what the catalog,
-- the indexes and the librarians already record.
CREATE TABLE library_preparation (
  library_id TEXT PRIMARY KEY,
  origin TEXT NOT NULL DEFAULT 'new' CHECK (
    origin IN ('new', 'existing')
  ),
  paused INTEGER NOT NULL DEFAULT 0 CHECK (
    paused IN (0, 1)
  ),
  paused_at TEXT,
  assessment TEXT NOT NULL DEFAULT '{}',
  assessed_at TEXT,
  initial_started_at TEXT,
  initial_completed_at TEXT,
  keyword_completed_at TEXT,
  last_catalog_at TEXT,
  policy_applied_at TEXT,
  last_error TEXT,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE
);

-- Libraries that exist now keep their consent and completed work; the
-- reusable cloud policy only reaches them when a person says so.
INSERT INTO library_preparation (library_id, origin, initial_started_at)
SELECT id, 'existing', created_at FROM libraries;

-- An input the embedding provider refused on its own (too long for the
-- model, rejected content). It is skipped, not retried, until its text or
-- the embedding configuration changes.
CREATE TABLE embedding_input_failures (
  content_hash TEXT NOT NULL,
  model TEXT NOT NULL,
  dimensions INTEGER NOT NULL,
  input_version INTEGER NOT NULL,
  error TEXT NOT NULL,
  attempts INTEGER NOT NULL DEFAULT 1 CHECK (
    attempts >= 1
  ),
  first_failed_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  last_failed_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  PRIMARY KEY (content_hash, model, dimensions, input_version)
);

-- The librarians' bounded first pass over a Library: a plan of research
-- steps, how many are done, and why it waits when it does.
CREATE TABLE librarian_initial_passes (
  library_id TEXT PRIMARY KEY,
  status TEXT NOT NULL CHECK (
    status IN ('planned', 'running', 'waiting', 'completed', 'cancelled')
  ),
  plan TEXT NOT NULL DEFAULT '[]',
  steps_total INTEGER NOT NULL DEFAULT 0 CHECK (
    steps_total >= 0
  ),
  steps_done INTEGER NOT NULL DEFAULT 0 CHECK (
    steps_done >= 0
  ),
  run_id TEXT,
  wait_reason TEXT,
  message TEXT,
  created_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  started_at TEXT,
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  completed_at TEXT,
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE
);

-- Librarian runs gain the "preparation" trigger (the initial research
-- pass). SQLite cannot change a CHECK, so the table is rebuilt with the
-- same columns, rows and indexes.
CREATE TABLE knowledge_librarian_runs_v44 (
  id TEXT PRIMARY KEY,
  library_id TEXT NOT NULL,
  librarian TEXT NOT NULL CHECK (
    librarian IN ('maintenance', 'research', 'verification')
  ),
  trigger TEXT NOT NULL CHECK (
    trigger IN ('change', 'idle', 'schedule', 'manual', 'preparation')
  ),
  status TEXT NOT NULL DEFAULT 'running' CHECK (
    status IN ('running', 'completed', 'failed', 'cancelled')
  ),
  request TEXT NOT NULL DEFAULT '{}',
  model_calls INTEGER NOT NULL DEFAULT 0 CHECK (
    model_calls >= 0
  ),
  input_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
    input_tokens >= 0
  ),
  output_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
    output_tokens >= 0
  ),
  estimated_cost_usd REAL NOT NULL DEFAULT 0 CHECK (
    estimated_cost_usd >= 0
  ),
  jobs_created INTEGER NOT NULL DEFAULT 0,
  findings_created INTEGER NOT NULL DEFAULT 0,
  proposals_created INTEGER NOT NULL DEFAULT 0,
  summary TEXT NOT NULL DEFAULT '{}',
  error_message TEXT,
  started_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  updated_at TEXT NOT NULL DEFAULT (
    strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
  ),
  completed_at TEXT,
  FOREIGN KEY (library_id)
    REFERENCES libraries(id)
    ON DELETE CASCADE
);

INSERT INTO knowledge_librarian_runs_v44 (
  id, library_id, librarian, trigger, status, request, model_calls, input_tokens, output_tokens,
  estimated_cost_usd, jobs_created, findings_created, proposals_created, summary, error_message,
  started_at, updated_at, completed_at
)
SELECT
  id, library_id, librarian, trigger, status, request, model_calls, input_tokens, output_tokens,
  estimated_cost_usd, jobs_created, findings_created, proposals_created, summary, error_message,
  started_at, updated_at, completed_at
FROM knowledge_librarian_runs;

DROP TABLE knowledge_librarian_runs;

ALTER TABLE knowledge_librarian_runs_v44 RENAME TO knowledge_librarian_runs;

CREATE UNIQUE INDEX knowledge_librarian_runs_one_active
  ON knowledge_librarian_runs(library_id, librarian)
  WHERE status = 'running';

CREATE INDEX knowledge_librarian_runs_library_index
  ON knowledge_librarian_runs(library_id, started_at);
