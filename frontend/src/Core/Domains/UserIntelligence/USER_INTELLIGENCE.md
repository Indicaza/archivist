# Hats and user intelligence

Archivist should understand the person giving a task, not only the task.

```text
Agents     who the AI is              Core/Domains/Agents (AgentBehavior::compile)
Hats       how the person works       user_hats.*        (this domain)
Knowledge  what Archivist learned     user_observations.*, user_learning.*
Context    what matters right now     user_context.*  →  AI runtime, task runner
```

## What is what

| Thing | Owns | Where |
| --- | --- | --- |
| Account | an identity (sign-in) | Identity/account_identity |
| Local profile | the data: database, settings, secrets | Identity/local_profiles |
| Hat | one way the person works, inside a profile | `user_hats` |
| Global preferences | what applies in every Hat | `user_profile` (one row) |
| Learned observation | a claim about the person, with evidence | `user_observations` |
| Agent | the AI's identity, role, personality | `agents` |
| Conversation, run, task, message | one piece of work | `chats.hat_id`, `ai_runs.hat_id`, `agent_tasks.hat_id`, `messages.hat_id` |
| Project / Library scope | which files the work may read | unchanged |

A Hat is never an account, a profile or an Agent. It is a row in the profile's
database with an immutable UUID: renaming it or rewriting its text keeps its
conversations, runs, tasks and learned notes attached.

## Schema (migrations 34 and 35)

- `user_hats`: name, icon (an AppIcon name, or "" for the initial), `picture` (35; `image` in the API; a
  bare file name in the profile's `hat-images/` folder; the App copies the
  chosen picture there and removes copies no Hat uses), colour,
  description, the three authored texts (`about`, `working_style`,
  `communication`), `settings_json` (`learning`, `shareWithDelegates`),
  `is_default` (exactly one), `archived_at`, `learning_reset_at` (35; stamped
  when learned notes are cleared or learning is turned off).
- `user_profile` (id 1): the same three texts for every Hat,
  `settings_json.learningEnabled` (opt-in, off) and `active_hat_id`.
- `user_observations`: `hat_id` (NULL = every Hat), `category`, `content`,
  `confidence`, `status` (`suggested` → `approved` | `rejected` | `archived`),
  `origin` (`learned` | `person`), `evidence_json` (`[{chatId, messageId}]`:
  references only; the words shown beside a note are read from the message,
  so deleting the message removes them), timestamps.
- `chats.hat_id` (the Hat the conversation wears now), `ai_runs.hat_id` and
  `agent_tasks.hat_id` (pinned when they start), `messages.hat_id` (35: the Hat
  the message was written under, never changed afterwards) and
  `messages.learned_at` (35: when the learner read it). `chats.learned_through`
  (34) is no longer used; 35 carried it over to `learned_at`.

Migration 35 is additive, so a profile that already ran 34 upgrades in place.
It fills `messages.hat_id` only from the run that wrote or answered the
message; a message no run touched stays NULL and reaches no other
conversation.

The upgrade creates one default Hat ("Everyday", nothing written), makes it
active and puts every existing conversation, run and task in it, so nothing
changes for an existing profile until the person writes something.

## Rules

- **New conversations use the active Hat; existing ones keep theirs.** A chat
  made by a surface that doesn't pick a Hat is bound to the active Hat on its
  first reply, once (`bindChatToActiveHat`). A run records the chat's Hat when
  it starts, and its two messages get that Hat. A conversation can change Hat
  (`setChatHat`): later turns use the new one, earlier messages keep theirs.
  A sub-task records its parent's Hat; a task an AI run delegates, that run's
  pinned Hat (`originRunId`); any other root task, its conversation's at
  creation. Switching Hats never touches any of them.
- **Archiving** hides a Hat from the menu and moves the active Hat to the
  default one; its conversations keep it. **Deleting** removes the Hat and what
  was learned in it; its conversations stay with `hat_id = 'none'`, its runs,
  tasks and messages with NULL, and none is moved into another Hat. The default Hat can be neither.
- **Explicit beats inferred.** Authored text is the person's own words.
  Learned notes are suggestions until approved; rewriting one makes it the
  person's (`origin = person`). Suggested, rejected and archived notes never
  reach a model.
- **No silent widening.** The learner reads only messages written under one
  Hat and writes only to that Hat; only the person makes a note global.
- **No sensitive traits.** The learner is told not to infer them, and
  `UserObservations::touchesSensitiveTraits` drops them whatever comes back.
- **No cross-Hat leakage.** Recall beyond the current chat
  (`searchChatMessages` with `acrossAgentChats`) reaches only messages of the
  executing Agent written under the run's pinned Hat (`messages.agent_id`,
  `messages.hat_id`). The current chat stays shared context whatever Hat it
  wore when.

## Context contract (`UserContext::prepare`)

One call for every surface that talks to a model on the person's behalf:

| Layer | Sent as | Source |
| --- | --- | --- |
| Agent identity, role, personality | system instructions, first and whole | `AgentBehavior::compile` |
| Global preferences, then the Hat's | system instructions, after the Agent, framed as style that never replaces the Agent's identity; the Hat wins where they differ | `user_profile`, `user_hats` |
| Approved learned notes | v1/v2: one quoted user-role message before the current request, `<archivist-user-observations>`; v3: one `memory` item each in the reference envelope. Always labelled as notes, never instructions | `user_observations` |
| Task and evidence | unchanged | context compilers / assembly |

Selection is bounded (`Budget`: 700 tokens authored, 350 learned, 8 notes).
Authored sections share the allowance evenly and are cut at a boundary.
Notes are ranked by category (style and feedback always apply; expertise and
interests only when the request mentions them), term overlap with the request,
confidence, and whether the person wrote them.

Both compiler paths count this inside the Agent's context budget. Context
Compilers v1/v2 take the preferences and notes out of `totalTokens` before
compiling (`userContextTokens` in the manifest). Context Assembly v3 charges
the preferences with the instructions and budgets each note as a
`Kind::Memory` item (`memoryTokens` 400, `memoryPriority` 75, `maxMemoryItems`
8), and the `userContext` manifest takes each note's status and reason from
the ledger.

`Purpose::Delegated` (task runner) sends nothing unless the Hat's
`shareWithDelegates` is on, and then only how the person works and wants to
be spoken to: never About me and never learned notes.

Background work (librarians, embeddings, indexing, the Living Wiki) never
calls `prepare`.

Every item, included or not, is recorded in the run's context manifest under
`userContext` (`hatId`, `purpose`, `budget`, `usedTokens`, `items[]` with
source, scope, origin, confidence, tokens, status and reason). The Context
Inspector shows the included ones under "About you"; the Observatory has an
`ai.user-context` step with the token count, never content.

## Learning

Opt-in (`user_profile.settings.learningEnabled`, off) and per Hat
(`user_hats.settings.learning`, on). After a reply settles, the AI worker asks
`UserLearning` whether the conversation has enough unread messages from the
person (6, or 2 when one states a lasting preference or corrects the reply).
If so it sends **one** request through the conversation Agent's own provider
and model, with the same paid-model permission rule as the reply: no tools, at
most 600 output tokens, at most 12 messages / 6000 characters of the person's
own text, all written under the Hat of the run that just replied, plus at
most 20 already known notes (2400 characters). The answer is parsed into at
most 5 suggestions; each must cite the messages it rests on or it is dropped.
The messages are then marked read (`messages.learned_at`), one by one, so
each Hat's messages are read only for that Hat. Before writing, the pass checks
again that learning is still on and that nothing was cleared since it
started (`learning_reset_at`); otherwise it writes nothing (a cleared pass
marks its messages read, so they aren't learned again). A failed request
keeps nothing, leaves them unread, and backs off for ten minutes. Each pass
is an `ai.user-learning` span in the Observatory with its token usage. "Learn now" in the Hat editor forces a pass on
the Hat's conversation with the most unread messages.

## Future memory

Observations already carry what the general memory layer needs: scope,
provenance (evidence), confidence, status and timestamps. The memory sprint
can add kinds beside these without changing the context contract: another
retriever feeds `UserContext` (or the assembly's reserved `memory` kind) and
the manifest records it the same way.

## UI

- `qml/App/Topbar/ProfileButton.qml`: the person's portrait top right, with
  the worn Hat as a small portrait on its upper-right edge (a dot marks
  suggestions to review). The portrait opens the profile menu; the Hat opens
  the Hat picker.
- `qml/App/Topbar/ProfileMenu.qml`: who is signed in, Hat, About you,
  Settings, Account. Room for more personal entries.
- `qml/App/Hats/HatPicker.qml`: the one Hat picker, opened from the profile
  menu, the Hat badge and every composer (`Hats.openPicker(chatId)`). From a
  conversation, picking a Hat also makes it that conversation's Hat for its
  next replies (`UserHats::setChatHat`); earlier runs keep theirs.
- `qml/App/Hats/HatButton.qml` and `HatTip.qml`: a pressable Hat portrait
  that lifts under the pointer and settles back, with a small tip (name and
  one line) after a 0.7 s rest, shown at once when moving between tips and
  dismissed by a press. The composers show one above Send.
- `qml/App/Hats/HatEditor.qml`: a Hat's face (picture or icon, colour, name,
  one line), three short fields, then Learned and More (learning, sharing,
  duplicate, archive, delete; archived Hats on About you).
- `qml/App/Hats/HatKnowledge.qml`: notes by review state, one quiet line of
  origin, category and scope each, evidence on hover.
- `App/Domains/Account/hat_store.*` (`Hats` in QML).

Tests: `tests/core_user_intelligence_test.cpp`.
