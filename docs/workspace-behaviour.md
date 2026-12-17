# Workspace chat behaviour (M1 8a)

Before the chat surface is extracted from `Workspace.qml` (M1 8d and 8e), these UI Lab scenarios pin how the chat behaves today, in both workspace modes:

```
npm run observatory -- ui --scenario workspace-chat           # default docking workspace
npm run observatory -- ui --scenario workspace-chat-legacy    # ARCHIVIST_LEGACY_WORKSPACE
npm run observatory -- ui --scenario workspace-stream         # a reply streaming in, docked
npm run observatory -- ui --scenario workspace-stream-legacy
```

Add `--skip-build` to reuse the current build. Each runs in a fresh disposable profile. On Linux without a display, set `QT_QPA_PLATFORM=offscreen` (and, when running as root, `QTWEBENGINE_DISABLE_SANDBOX=1`).

## What both scenarios check

| Behaviour | Docked | Legacy |
|---|---|---|
| A long conversation opens at its newest message, with no Jump to latest button | ✓ | ✓ |
| Scrolling up moves away from the end and shows Jump to latest | ✓ | ✓ |
| Switching to another conversation opens it at its end | ✓ | ✓ |
| Switching back restores the earlier scroll position (within 8 px) | ✓ | ✓ |
| Jump to latest returns to the end | ✓ | ✓ |
| The chat is shown again after changing layouts and back | ✓ | n/a |
| The chat is shown again after switching to another tab and back | ✓ | n/a |
| A streaming reply is shown from its start and the view holds there as it grows past the screen; it does not follow the end | ✓ | ✓ |
| Jump to latest after a long reply goes to its end | ✓ | ✓ |
| Scrolled up while a reply streams, the view stays where it was until the reply finishes, with Jump to latest shown | ✓ | ✓ |

`ARCHIVIST_LEGACY_WORKSPACE` is a presence check: unset it to test the default. The UI Lab removes it unless a scenario asks for `"workspaceMode": "legacy"`.

## Differences found while writing them

These are recorded, not fixed: 8a only captures behaviour. Each was seen in the UI Lab on Linux (offscreen); they still need a look on macOS.

1. **No Collection selected: a switched conversation opens at the top.** Scroll positions are kept per Collection (`chatViewportStateKey` returns nothing without one). Without one, nothing places the transcript at the end when the next conversation's messages arrive: `ChatStore` clears `loadingMessages` before it publishes the page, so `onLoadingMessagesChanged` sees no messages and only the viewport restore path would catch the late page. Seen docked: select a short chat, open a chat view, select a long one; it stays at the top. The scenarios select a Collection, as most people have one.
2. **Docked: switching to another tab in the same area and back loses the chat's scroll position.** It comes back near the top instead of where it was. The scenario only checks that the chat is shown again.
3. **Docked: changing layouts and back sends the chat to its newest message.** A position away from the end is not kept. The scenario only checks that the chat is shown again.

Whether 2 and 3 are wanted is a product call. 1 looks like a bug.

## Not covered yet

File preview, focus, drag cancellation and the legacy tab strip are planned as a follow-up (8a.3). The streaming scenarios use the local mock provider; they make no API calls.
