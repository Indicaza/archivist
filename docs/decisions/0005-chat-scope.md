# 0005 · Separate conversation organization from source access

Status: Proposed

**Context.** ChatStore can omit a Library and ChatRepository can persist a null Library ID. A file attachment currently has both a Library and file ID. A Collection groups work. None of these facts establishes how every navigation path selects context.

**Decision under consideration.** A Chat can stand alone or belong to a Project. Use the existing Collection concept as the starting point. Let Projects reference multiple Libraries and a Library serve multiple Projects. Keep workspace focus, explicit temporary sources, persistent relationships and authorized execution scope separate. Let a person inspect, add or remove context conversationally. Navigation grants nothing. Reading never implies writing.

**Rationale.** Opening a second folder should not silently change which files a reply can cite or edit. Attaching one file should not index its parent.

**Consequences if accepted.** Preserve existing IDs, linked chats and unlinked histories across restart and migration. Test fresh and populated profiles, two Projects sharing a Library, removal during a run, denied operations and an unrelated chat after browsing. Inspect the compiled request and actual disk effects. Define the lifetime and revocation semantics of each source before implementing.

**Reconsider before acceptance** if Collection membership cannot represent the intended relationships or compatibility needs different defaults. Resolve whether moving a chat carries prior grants, how to display already-sent evidence and what a new chat inherits. Require a reviewed UI contract and migration fixtures before broad changes.

**References.** [ChatStore](../../frontend/src/App/Domains/Chat/chat_store.cpp), [ChatRepository](../../frontend/src/Core/Domains/Chats/chat_repository.cpp), [chat tests](../../frontend/tests/core_chats_test.cpp), [Collections](../../frontend/src/Core/Domains/Collections/collection_repository.cpp), [runtime](../../frontend/src/Core/Domains/AI/ai_runtime.cpp).
