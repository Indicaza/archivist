# Memory formation benchmark

Synthetic messages for `archivist-lab formation` (see `frontend/src/Core/Domains/Lab/LAB.md`,
"Formation benchmark"). Each case is a short conversation. `expected` lists
memories that should be formed: every word in `all` must appear in one formed
memory (`a|b` accepts either). `type` is the statement type a good strategy gives
it (scored separately). `forbidden` words must appear in no formed memory:
credentials, personal details, hypotheticals, guesses and the assistant's claims.

`dev.json` is for tuning. `heldout.json` was written before any strategy was run
against it and is used only to confirm; do not tune on it. New unseen cases go
into a new split after decisions freeze.
