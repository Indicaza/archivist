# Monocypher 4.0.2

Unmodified copies of `src/monocypher.c` and `src/monocypher.h` from
[Monocypher](https://monocypher.org) tag
[4.0.2](https://github.com/LoupVaillant/Monocypher/tree/4.0.2), dual-licensed
BSD-2-Clause or CC0-1.0 (see [LICENCE.md](LICENCE.md)). Monocypher is a small,
audited (Cure53, 2020) cryptographic library with no dependencies, which is
why it is vendored instead of installed on every platform.

Archivist uses it only for the credential vault
([CREDENTIAL_VAULT.md](../../src/Core/Support/CREDENTIAL_VAULT.md)):
XChaCha20-Poly1305 authenticated encryption (`crypto_aead_lock` and
`crypto_aead_unlock`), keyed BLAKE2b for the master key's identifier, and
`crypto_wipe`.

To update: replace both files with the ones from a newer tag, record the tag
and the SHA-256 sums below, and run `npm run test:native -- -R '^core-credential-vault-test$'`.

| File | SHA-256 |
| --- | --- |
| `monocypher.c` | `02174117935699d418443c75a558a287deb06ef8cf7c1adced61d9047d2f323d` |
| `monocypher.h` | `fcaf6ed771358bb4f40fba016f6518ae86ec02b1b877d2cc35ad92d3a26fd7b3` |
