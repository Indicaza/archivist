# 0005 · Separate conversation organization from source access

Status: Accepted for the chat sidebar and composer

A conversation can have no project and no Library. Starting one never copies the file browser selection. Existing chats keep their IDs, messages, Hats, attachments and nullable Library relationships. No migration is needed.

## Organization

A project is a Collection. Many projects can reference the same Library. The chat sidebar uses explicit chat memberships. A move replaces active project memberships in one transaction and preserves archived memberships. Moving to Independent removes active memberships. Neither operation changes sources. The legacy workspace scope can still list chats through a shared Library.

## Sources

- The composer asks before linking one Library. That selection replaces the previous chat Library. The agent's existing read, provider and proposal permissions apply. A proposal still needs separate review before execution.
- Removing the link stops future Library retrieval through that link. It does not erase history, separately attached files, prior model output or saved evidence. Source changes wait until the current response ends.
- A staged local file is a one-turn input. Only the selected local text files are read on the worker, after confirmation. File content is sent as untrusted evidence, never as part of the stored prompt or tool intent. The reply can quote it. No parent is imported. A folder opens a non-recursive picker. Only checked files are staged. The limit is eight files and 32 KiB combined.
- Existing catalog file attachments retain their previous lifetime. Project membership, navigation and restoring a layout confer no new permissions.

## Evidence

The native chat tests exercise failed moves, removal and independent creation. Runtime tests inspect the provider request, message history and next turn. Explicitly test restored layouts and multi-project histories before release.

**References.** [ChatStore](../../frontend/src/App/Domains/Chat/chat_store.cpp), [ChatRepository](../../frontend/src/Core/Domains/Chats/chat_repository.cpp), [chat tests](../../frontend/tests/core_chats_test.cpp), [Collections](../../frontend/src/Core/Domains/Collections/collection_repository.cpp), [runtime](../../frontend/src/Core/Domains/AI/ai_runtime.cpp).
