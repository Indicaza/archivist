# 0005 · Separate conversation organization from source access

Status: Accepted

A conversation can have no project and no Library. Starting one never copies the file browser selection. Existing chats keep their IDs, messages, Hats, attachments and nullable Library relationships. Migration 43 only adds `messages.turn_sources` (what a message's files were) and `chat_actions` (organizing proposals).

## Organization

A project is a Collection. Many projects can reference the same Library. The chat sidebar uses explicit chat memberships. A move replaces active project memberships in one transaction and preserves archived memberships. Moving to Independent removes active memberships. Neither operation changes sources. The legacy workspace scope can still list chats through a shared Library.

## Sources

- Choosing a Library for a chat (the composer's "Read a Library" menu, or an applied proposal) replaces the chat's previous Library. The agent's existing read, provider and proposal permissions apply. A file change still needs separate review before execution.
- Removing the link stops future Library retrieval through that link. It does not erase history, separately attached files, prior model output or saved evidence. Source changes wait until the current response ends.
- A staged local file is a one-turn input ([TurnFiles](../../frontend/src/Core/Domains/Context/turn_files.h)). Files are staged per chat in `ChatDrafts`, shared by every composer, and only the chosen files are read, by Core, when the message is sent. Nothing scans or imports the parent folder, and nothing grants the Agent access to it. The model sees each file's name and text as untrusted reference material, never its folder path. Intake allows 20 files, 1 MiB each and 4 MiB together; what reaches the model is the Context budget's call (half the Agent's budget after its reply reserve, at least its attachment allowance), so a long file is cut or omitted and the message's chips say so. The stored message keeps only names, paths, sizes and what was sent, never the text. The next turn does not resend the files; Retry reads them again. A send that fails stores nothing and puts the text and files back in the composer. Sending files needs the Agent's `library.read` permission.
- Existing catalog file attachments retain their previous lifetime. Project membership, navigation and restoring a layout confer no new permissions.

## Organizing from a conversation

Asking "put this in a new project", "use my Harbour library" or "start a related chat" goes to the assistant's `chats_overview` and `chats_organize` tools ([AI_TOOLS.md](../../frontend/src/Core/Domains/AI/AI_TOOLS.md#permissions)). The composer does not pattern-match messages for commands. `chats_organize` only records a proposal in `chat_actions` ([ChatActions](../../frontend/src/Core/Domains/Chats/chat_actions.h)); the reply shows it with Apply and Dismiss. Applying re-validates against the current state and uses the same operations as the sidebar (create a project, move the chat, link or unlink a Library, start a chat). A proposal whose target changed fails closed as "stale" and changes nothing. Creating or moving into a project never links a Library; only `link_library` (or the person's own choice) does.

## Evidence

The native chat tests exercise failed moves, removal, independent creation and every organizing action, including stale proposals (`chatActionsChangeNothingUntilApplied`). Runtime tests inspect the provider request, message history and next turn for files (`turnFilesRecordWhatReachedTheModel`, `anUnusableFileLeavesTheChatUnchanged`), check that a proposal changes nothing (`organizingIsProposedNotApplied`), and that a chat in a project whose Library is shared reads nothing from it (`projectMembershipGrantsNoLibraryAccess`). `core-chat-drafts-test` covers staging, adoption by a new chat and restore after a failed send.

**References.** [ChatStore](../../frontend/src/App/Domains/Chat/chat_store.cpp), [ChatRepository](../../frontend/src/Core/Domains/Chats/chat_repository.cpp), [chat tests](../../frontend/tests/core_chats_test.cpp), [Collections](../../frontend/src/Core/Domains/Collections/collection_repository.cpp), [runtime](../../frontend/src/Core/Domains/AI/ai_runtime.cpp), [ChatDrafts](../../frontend/src/App/Domains/Chat/chat_draft_store.h).
