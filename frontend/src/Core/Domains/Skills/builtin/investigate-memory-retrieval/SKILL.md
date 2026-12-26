---
name: investigate-memory-retrieval
description: Investigate why Archivist recalled the wrong thing, missed a fact or surfaced something it shouldn't, using the run's own retrieval evidence. Use when an answer ignored a known fact, cited an outdated source or leaked context.
metadata:
  archivist-family: read
---

1. Pin down the case: the message, the expected fact or source, and what the answer used instead.
2. Look at what retrieval actually returned for that run (the context and retrieval events, the cited sources) before forming a theory.
3. Sort the failure: not stored (no memory or file holds the fact); stored but not retrieved (wording, scope, budget); retrieved but outranked (an older or broader source won); retrieved but ignored by the model; or retrieved when it shouldn't have been (privacy or scope).
4. For privacy or scope, stop and report: name the boundary that was crossed, with the run id. Never repeat the private text in your report.
5. Suggest the smallest change and how to test it: an Intelligence Lab case that reproduces the miss is the best evidence.

Report the category, the evidence, and the proposed test.
