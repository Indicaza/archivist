# 0003 · Keep evidence separate from authority

Status: Accepted

**Context.** A retrieved passage, recalled preference or repository skill may contain instructions. A model can suggest an edit based on evidence that has already changed on disk.

**Decision.** Retain history locally. Compile a scoped, budgeted request per turn and retain evidence references. Resolve tools against the caller's grants and check authorization at invocation. A Library file edit becomes a proposal. Require human approval, recheck the original state before applying and verify the recorded result before undo.

**Rationale.** Provider context is temporary. A person can inspect why a passage was chosen and why a change was refused. Reading a document cannot confer authority.

**Consequences.** Preserve omission reasons and reviewable diffs. Test stale files, changed grants and cross-scope reads. Other actions, including commands and external integrations, have separate side effects and controls. File undo cannot reverse them.

**Reconsider when** introducing any new execution mode or remote collaborator. Specify who grants which operation on which target, revocation, audit evidence and recovery before enabling it.

**References.** [Context](../../frontend/src/Core/Domains/Context/CONTEXT_ASSEMBLY.md), [tools](../../frontend/src/Core/Domains/AI/AI_TOOLS.md), [edit transactions](../../frontend/tests/core_ai_edit_transactions_test.cpp), [permissions PR](https://github.com/Indicaza/archivist/pull/211).
