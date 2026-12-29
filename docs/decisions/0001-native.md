# 0001 · Native application and persistence

Status: Accepted

**Context.** The editor uses web technology. The desktop app also needs durable local state, filesystem operations and long-running work even when a web view closes.

**Decision.** Compose C++20 and Qt services in the native process. QML calls App stores. Core owns domain operations and SQLite access through CoreRuntime. Keep user files authoritative on disk. Embed the IDE host and use Node for development and bundling. Add numbered migrations without rewriting shipped schema history.

**Rationale.** One process can share service lifetimes and a serialized database writer. Closing a view need not stop a service. Plain Qt domains can be tested independently of Quick.

**Consequences.** Marshal results back to the UI thread. Keep blocking work away from it. A native failure can affect the whole application. Test startup, migration and shutdown together. A new web surface does not justify a second application server.

**Reconsider when** measured contention, crash isolation or a new trust boundary warrants a process boundary with explicit lifecycle and data ownership.

**References.** [Retired backend](../legacy-backend.md), [composition root](../../frontend/src/main.cpp), [migration policy](../../frontend/src/Core/Database/Migrations/README.md), [layer test](../../scripts/test-layer-imports.mjs).
