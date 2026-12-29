# 0002 · Views and resources have separate lifetimes

Status: Accepted

**Context.** A person may have two editors showing the same unsaved file, a live terminal and an in-flight reply. Moving a tab between windows must preserve the work.

**Decision.** The domain store owns the resource. The workspace owns each view, its anchor and the surface containing that anchor. Change layout membership transactionally. Bind a document to its original worktree even when focus moves.

**Rationale.** A layout command can be validated independently of persistence and running processes. Two views can reflect a single buffer without synchronizing duplicate copies.

**Consequences.** Closing or minimizing one presentation cannot stand in for discarding a resource. Test split, detach, restore, cancel and duplicate against unsaved state. A layout snapshot alone cannot restart a process after a crash.

**Reconsider when** cross-process windows or shared editing require distributed resource ownership. Preserve stable identity and conflict handling in any replacement.

**References.** [Workspace invariants](../../frontend/src/Core/Domains/Workspace/README.md), [model tests](../../frontend/tests/core_workspace_test.cpp), [document saves](../../frontend/tests/document_saves_test.cpp).
