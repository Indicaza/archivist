# archivist-retrieval

Retrieval queries over the Libraries of `archivist-continuity` and
`archivist-memory` (`archivist-lab retrieval`, LAB.md "Retrieval benchmark").
Each query names the files that answer it (`relevant`) and the outdated
files that must not outrank them (`forbidden`). `style` is `keyword` when the
query shares words with the answer and `paraphrase` when it mostly doesn't.

Written before any embedder was run on them. There is no held-out split
yet, so don't tune fusion weights on these queries; add a held-out file
first.
