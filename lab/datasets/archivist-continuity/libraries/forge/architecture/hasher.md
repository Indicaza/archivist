# Hasher

The Hasher computes content digests for every input file. It uses BLAKE3 and emits 32-byte digests.
Changing the digest algorithm or length is a breaking change for anything that stores digests.
