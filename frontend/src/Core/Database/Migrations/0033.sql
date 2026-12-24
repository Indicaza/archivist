-- Schema version 33.
-- Provider credentials (API keys) in Archivist's encrypted vault. Each row is
-- sealed with XChaCha20-Poly1305 under the profile's 256-bit master key,
-- which is kept in a separate owner-only file beside the database
-- (credential-vault.key), never in SQLite. The account name is bound to the
-- ciphertext as associated data, so a row can't be moved to another account.
-- See frontend/src/Core/Support/CREDENTIAL_VAULT.md.

CREATE TABLE provider_credentials (
  account TEXT PRIMARY KEY NOT NULL,
  format INTEGER NOT NULL DEFAULT 1,
  key_id TEXT NOT NULL,
  nonce BLOB NOT NULL CHECK (length(nonce) = 24),
  ciphertext BLOB NOT NULL,
  tag BLOB NOT NULL CHECK (length(tag) = 16),
  created_at TEXT NOT NULL,
  updated_at TEXT NOT NULL
);
