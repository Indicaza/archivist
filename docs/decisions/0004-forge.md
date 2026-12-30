# 0004 · Keep Forge independent

Status: Accepted

**Context.** The development team needs a working installation while testing a replacement. A failed update may leave the app unable to start or the database too new for an earlier binary.

**Decision.** Use a separate Forge application, CLI worker, registry and operation journals. Verify candidate identity and artifact before promotion. Isolate Experimental and Preview data. Confirm changes to Stable, back up the profile and rehearse migration on a copy before switching.

**Rationale.** A recovery tool must run even when the app cannot. Selecting an older executable alone cannot restore schema compatibility.

**Consequences.** Keep both Forge executables available. A separate Forge home alone does not isolate Stable. For tests set a separate empty Stable directory outside the home. A rollback may preserve later work only in the newer snapshot. Confirm where those records are before resuming.

**Reconsider when** a distribution channel supplies equivalent offline recovery. Require an interrupted-promotion rehearsal and evidence that work created after promotion can still be recovered.

**References.** [Forge internals](../../forge/FORGE.md), [rehearsal](../../forge/GUIDE.md), [synthetic tests](../../forge/tests/forge_core_test.cpp), [PR 218](https://github.com/Indicaza/archivist/pull/218).
