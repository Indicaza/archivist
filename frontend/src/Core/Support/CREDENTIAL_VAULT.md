# Credential vault

Archivist keeps provider credentials (today the OpenAI API key) in its own encrypted vault, inside the profile's SQLite database. The person enters a key once in **Settings > AI Providers**. Archivist then finds it on every launch, after every rebuild, with no password prompt, no keyring and no `.env` file.

Code: [`credential_vault.h`](credential_vault.h) (the vault), [`secret_store.h`](secret_store.h) (`SecretStore::readProviderKey`, `writeProviderKey`, `removeProviderKey`: session keys, read-only processes, removing old plain copies), [`ai_provider.cpp`](../Domains/AI/ai_provider.cpp) (`openAIConfig`) and [`ai_settings.cpp`](../Domains/AI/ai_settings.cpp) (the Settings panel). Tests: [`core_credential_vault_test.cpp`](../../../tests/core_credential_vault_test.cpp).

## How it is stored

```text
<profile data folder>/
  archivist.db             provider_credentials table (migration 33): one sealed row per account
  credential-vault.key     the master key: "AVK1" + 32 random bytes, owner-only (0600)
```

- **Master key.** 256 bits from the operating system's secure random generator (`QRandomGenerator::system()`), made the first time a key is saved. It is created exclusively (`O_EXCL`), so two processes can't each write a different one, and it is never replaced while it exists: a file that can't be read makes saves fail instead of orphaning other credentials.
- **Sealing.** XChaCha20-Poly1305 authenticated encryption from [Monocypher](../../../third_party/monocypher/README.md) 4.0.2 (`crypto_aead_lock`). Every save uses a fresh random 192-bit nonce, so nonces never repeat in practice. The account name is the associated data, so a row moved to another account fails authentication.
- **Row.** `account`, `format` (1), `key_id`, `nonce` (24 bytes), `ciphertext`, `tag` (16 bytes), timestamps. `key_id` is a keyed BLAKE2b of a fixed label under the master key: it names the key without revealing it, so a row sealed under another master key reports "wrong master key" rather than "tampered".
- **Reads** decrypt on demand into the caller's memory. Nothing caches the plaintext, and key and plaintext buffers are wiped (`crypto_wipe`) when they go out of scope. Each call opens its own SQLite connection, so any thread can read.
- **Replacing** a key is one `INSERT … ON CONFLICT DO UPDATE`: the previous credential stays until its replacement is stored, and the save then reads the key back before Settings reports success.
- **Profile isolation** follows the database: each local profile (and each disposable test profile) has its own `archivist.db` and its own `credential-vault.key` beside it. A row copied into another profile's database doesn't open there.

## Where a key comes from

| Profile | Key source |
| --- | --- |
| A real profile | The vault only. `OPENAI_API_KEY` in the environment and `.env` files are ignored for keys. |
| A disposable test profile (`ARCHIVIST_PROFILE_DIR`: native tests, the UI Lab, the harness acceptance run) | `OPENAI_API_KEY` from the environment first, then that profile's own vault. This lets the fixtures point the app at a fake server with a placeholder key. |

`OPENAI_BASE_URL` (environment, then `backend/.env`) and `ARCHIVIST_LOCAL_AI_URL` are configuration, not credentials, and still work as before. A session-only key (Settings' fallback when a save fails) is kept in memory and wins until the app quits.

## What never sees a key

- **Operating-system credential stores.** Provider keys never touch the macOS Keychain, Windows Credential Manager or the Linux Secret Service, so there is nothing to prompt for. `core-credential-vault-test` replaces the OS store with a fake that counts calls and requires zero for every provider-key operation. The account sign-in's refresh token is unchanged and still lives there ([IDENTITY.md](../Domains/Identity/IDENTITY.md)).
- **Agents and plugins.** Only `AIProvider` reads the key, to set the `Authorization` header of a request. No AI tool queries the database, and the key isn't in any prompt, context or tool result.
- **Logs, telemetry, errors and exports.** Vault messages name the problem, never the key. Provider errors pass through `SecretRedaction` before they are shown, logged or cached. The Observatory records counts and sizes, never header values. A copied or exported database holds only ciphertext.
- **The harness.** `archivist-harness` borrows the person's key read-only (`SecretStore::setReadOnly`): it can read the vault but never change it.

## When something is wrong

| Situation | What happens |
| --- | --- |
| No key saved | AI says to add one in Settings. |
| `credential-vault.key` deleted | Reads return nothing, Settings says the vault key file is missing and asks for the key again. Saving makes a new master key and replaces the unreadable row. |
| Key file malformed, unreadable or from another profile | Reads fail as "wrong master key"; saves refuse and leave the file and every row as they were. |
| Row changed (ciphertext, tag, nonce or account) | Authentication fails; Settings asks for the key again. |
| Database not upgraded to version 33 yet | Reads find nothing; saves fail with a message and Settings offers the session-only key. |

## Upgrading from an older build

Older builds kept the key in the Keychain, Credential Manager or Secret Service, or in plain text in the settings file (`ai/openaiApiKey`, `secrets/openai-api-key`), or read it from `OPENAI_API_KEY` or `backend/.env`. None of those are read any more, so Archivist never asks the operating system for the old copy (which is what caused the password prompts after a rebuild). Existing users enter their key once in Settings. Only after the vault has stored and read back the new key are the old plain-text settings copies removed; an old Keychain or Credential Manager item is left alone, since touching it could prompt. It can be deleted by hand (Keychain Access: "Archivist", account `openai-api-key`).

## Security trade-offs

This is a deliberately passwordless vault: Archivist unlocks it automatically, the way a browser's saved passwords work without a primary password.

- **What it protects against:** reading keys out of the database, a database copied or exported without its key file, backups or sync tools that take only `archivist.db`, other user accounts on the computer (the key file is owner-only), accidental leaks into logs, prompts, screenshots or a `.env` committed to Git, and tampering (every row is authenticated).
- **What it doesn't:** anything running as the same user can read both files and decrypt the key, as it could read the app's memory. A full copy of the profile folder carries the key file with it. Disk-level protection (FileVault, BitLocker, LUKS) remains the defence for a stolen, powered-off computer.
- **Windows** has no POSIX permission bits: the key file relies on the per-user ACL of the profile folder (`%APPDATA%` or the selected profile's folder), which other standard users can't read.
- **Not in scope:** a master password, OS keychain wrapping of the master key, key rotation, or remote/enterprise secret managers. They would bring back prompts or infrastructure, which this design exists to avoid.
- **Library choice:** Monocypher is vendored (two files, no dependencies, audited by Cure53 in 2020) so every platform builds the same code without installing libsodium or OpenSSL. The vault uses only its documented high-level calls; there is no custom cryptography.

## Adding another provider's key

Use `SecretStore::writeProviderKey(databasePath, "<provider>-api-key", key)` and `readProviderKey`. The table needs no change: each account is its own row.
