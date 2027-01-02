# Memory

What Archivist remembers from conversations, so a later conversation (or a
long one that no longer fits) can use it. Core domain `Memory`; plain Qt,
SQLite through `CoreDatabase`. Migration 36 adds the tables; migration 38
adds timelines, suppressions and formation pauses.

```text
memory_admission   what may be stored at all (credentials, personal details)
memory_identity    exact identity (content hash) and the property a statement sets
memory_formation   person's messages → rules → NewMemory   (after each reply)
memory_store       remember / supersede / correct / archive / forget / history
memory_retrieval   FTS5 (+ vectors) over readable memories → Hits
Context sources    Hits → Kind::Memory candidates            (Context domain)
App store          MemoryInspectorStore (QML "Memories")     (Hat editor)
```

Memory includes UserIntelligence only. It never includes Retrieval, AI,
Context or Chats: deletion propagates through SQL triggers and the vector
dot product is local, so no include loop forms.

## Records

`memories` holds one row per memory:

| Field | Meaning |
| --- | --- |
| `kind` | `semantic` (a fact), `procedural` (a rule or procedure), `episodic` (one summary per conversation and owner), `working` (a plan for this conversation) |
| `agent_id` | the owner: the Agent whose conversation formed it |
| `hat_id`, `library_id`, `chat_id` | restrictions. When set they apply to every scope: a memory formed in a private Library is never read outside it, whatever its scope |
| `scope` | who may read it within those restrictions: `agent` (the owner only), `hat` (any Agent under the Hat), `library` (any Agent in the Library), `user` (any Agent), `shared` (any Agent, once approved) |
| `subject`, `property` | the slot a statement fills: "the party ship" + `name`, "Atlas" + `lead`. Two statements about one subject but different properties never replace each other |
| `statement_type` | `fact`, `decision`, `preference`, `plan`, `observation`, `assumption`, `hypothetical`, `inference`, `fiction` |
| `sensitivity` | `normal` or `personal` (only when the person explicitly asked to keep it; never leaves the device) |
| `formed_by` | which formation strategy wrote it (`static`, `person`, …) |
| `derived` | built from other content (an episode summary): deleting any source message deletes it |
| `hash_version` | the content hash's version; older rows are upgraded at startup |
| `origin` | `person` (the person said it), `observed`, `inferred`, `summary`. Kept apart; an inferred memory ranks lower |
| `status` | `active`, `superseded` (kept for history, with `valid_until` and `superseded_by`), `archived` (set aside, never used) |
| `review_status` | `unreviewed`, `approved`, `rejected` (never reaches a model) |
| `valid_from`, `valid_until` | when it held |
| `importance`, `confidence` | from the rule that formed it; a correction raises confidence |
| `revision`, `previous_id` | corrections form a chain |
| `sources_json` + `memory_sources` | the messages (or chat, run, person-edit) it came from |
| `retention`, `expires_at` | `normal`, `pinned`, `expiring` |
| `access_count`, `last_accessed_at` | how often it reached a model |

`memory_search` is an FTS5 index keyed by `memory_search_rows` (so a delete
removes exactly its row) and kept by triggers. Deleting a message deletes the
memories formed only from it and every derived memory that cites it; deleting
a memory removes its search row and vector source and splices its timeline, so
what it had replaced becomes current again.

## Admission

`Memory::Admission::admit` is the one gate. `remember`, `correct` and the
episode summary all pass through it, whatever strategy formed the text.
Credentials are refused on every path, including a person's own correction:
keyword-and-value pairs, provider key shapes (sk-, gh*_, glpat-, xox, AKIA,
AIza, JWTs, PEM blocks, URL passwords, bearer tokens, env lines), long random
tokens and Luhn-valid card numbers. Ordinary prose that only mentions a
password is not a credential. Personal details (health, beliefs, finances and
the other sensitive traits of `UserObservations`) are refused when formed
automatically and kept as `sensitivity: personal` only when the person asked.
`redacted` drops the unsafe sentences from a summary instead of refusing the
whole episode. The gate runs on the device; nothing is sent to a model to
find out whether it is sensitive.

## Identity and timelines

`Identity::contentHash` is SHA-256 over versioned, Unicode-normalized,
case-folded text, so "1.25" and "125", or "C" and "C++", stay different
memories. Normalized search (FTS), meaning (vectors), the slot
(subject + property) and validity are separate questions.

Each slot (subject, property, kind, scope, owner, restrictions) is one
timeline. `reconcileSlot` orders its usable rows by `valid_from`: the last is
active and each earlier one is superseded with `valid_until` = the next
row's `valid_from`. So Heron → Raven → Heron leaves one current Heron and a
history of three; an out-of-order statement lands in its place; repeating
the current value merges sources and never raises confidence. A correction
takes the corrected row's interval and the original becomes `rejected`.
Archiving, restoring, rejecting and deleting reconcile the slot again.

## Formation (deterministic)

`formFromChat` runs after each settled reply when "Remember from
conversations" is on (`user_profile.settings_json.memoryEnabled`, default on).
It reads the conversation's unread messages (`messages.memory_read_at`)
outside formation pauses, groups them by Agent and Hat, and runs sentence rules over **the person's own
messages only**: explicit ("remember that", "for the record"), procedures
("from now on", "always", "never"), decisions ("we decided"), changes
("is now", "renamed to"), plans (working memory for this conversation) and
plain statements ("the X is Y"). Questions and hedged sentences are skipped.
Nothing the model said becomes a memory: an AI's assertion is not verified
truth because it was remembered. Credentials and sensitive traits are never
stored.

The subject is normalized (articles, possessives, "current/new/old" dropped,
text before the last clause break removed), so "Big news: after the refit,
the party's ship is now called the Heron" has the subject `party ship` and
supersedes "The party's ship is called the Swift Gull". Supersession is by
subject, scope, owner and kind, ordered by `valid_from`, so a memory formed
out of order never replaces a newer one. The same content in the same scope
merges sources and never raises confidence by repetition.

### When a change can't be placed

A change replaces only what shares its slot (subject, property, scope,
owner). Some stated changes land in another slot than the value they
change: "The default theme is dark" has no property (a lower-case value
says something unlabelled about it) while "is now light" is a `state`
change; "Dana Reyes is the art lead" is the art lead's identity while
"Dana Reyes is now the producer" is about Dana; "Juno reports to Pell" and
"Pell now reports to Juno" have different subjects. Guessing a replacement
would be wrong as often as right ("The API is fast", then "The API is now
public"), so nothing is superseded. Instead, retrieval quotes the newer
change with the older fact (`Hit::mayHaveChangedBy`, rendered as "(May have
changed since <date>: <change>)"), so a model reads both and presents
neither as certain. Only a change the reader may read is quoted, and a
personal one never to a model off this computer (the same rule as a
historical result's replacement).

Rules for changes the slots can place: a quantity ("grew to eight
engineers", "was cut to 25,000 euros"; the same slot as "has six
engineers" or "is 40,000 euros"), a move ("We moved the servers to
Dublin": location; switched/migrated: technology), a time ("Standup is at
9:30", "moves to 10:15"), who reports to whom (`manager`), "again" as a
stated change, and spoken lead-ins ("Actually, ..."). Hedged sentences
still form nothing, so "Maybe the launch is March 10" replaces nothing;
"used to" and "back in 2020" sentences don't replace the current value. A
correction that arrives out of order never replaces a newer value
(`valid_from` orders the slot).

### Grounding a model's proposals

A model's answer (`Memory::ModelFormation::parse`) is only a proposal. Each
item must quote the person's words from one message, share most of its
words with that message, carry no name or number the message lacks, and
pass admission. That alone lets a statement through that shares nearly
every word with the message and says the opposite, so `parse` also compares
it with the part of the sentence its quote comes from and refuses:

| Reason | Example refused | Kept instead |
| --- | --- | --- |
| negation differs | "The archive uses Postgres" from "not using Postgres" | "The archive does not use Postgres" |
| relation reversed | "Odo reports to Pell" from "Pell reports to Odo" | the same order, or the passive ("replaced by") |
| direction differs | "rose from 25 to 40" from "cut from 40 to 25" | "was cut from 40 to 25" |
| considered, not chosen | "The offsite will be in Lisbon" from "weighing Lisbon against Porto" | "Lisbon and Porto are being weighed" (an observation) |
| condition dropped | "We will hire" from "If the grant comes through, we'll hire" | the statement with its "if" |
| past stated as current | "Odo runs the night shift" from "used to" | "Odo used to run it" |
| certainty added | "Dana will take over" from "Dana might" | "Dana might take over" (an assumption) |
| someone else's claim stated as fact, a quotation stated as fact | "The launch is in May" from "Sam thinks" | "Sam thinks the launch is in May" |
| quantifier changed | "All the maps" from "some of the maps" | "Some maps" (dropping "only" is allowed) |
| says what the person corrected | "Hall A" from "Hall B, not Hall A" | "Hall B" |
| unit changed | "12 km" from "12 miles" | "12 miles" |
| joins facts from different sentences | "The Gull sails at noon" from "The Gull sails at nine. The Vasa sails at noon." | one sentence's fact |

Negation and limiting quantifiers are judged by the clause the statement
restates (half its words or more), so "not Postgres, it stays on SQLite"
still allows "The archive stays on SQLite". When a model quotes the wrong
sentence of a longer message, the statement is judged by the one sentence
that holds all of it. A story's fact the model labelled a fact is kept as
fiction, and a weighed option labelled a decision is kept as an
observation: assumption and fiction labels reach the answering model as a
`statement` attribute on the memory's source (context_sources), so a
re-label means something there; a guess restated as a certainty is refused
instead, because the memory's text is what the person and the model read.

Limits: these are word patterns, so a paraphrase can slip past ("prefers
the later ferry" from "never takes the early one" is refused for its
negation, but an inference with no marker at all passes if it shares the
words), and symmetric pairs in a directed relation ("Rust beat Zig" vs
"Zig beat Rust" with no direction word) are not checked. Measured on
`lab/datasets/archivist-grounding` (`archivist-lab formation --strategies
injected`) and on real local-model answers (`--replay`); see LAB.md and the sprint doc.

### Remembering turned off

Turning "Remember from conversations" off opens a pause
(`memory_formation_pauses`); turning it on closes it. Messages written during
a pause are marked read and never formed, summarized, consolidated or
re-indexed, also after a restart or when remembering is on again, unless the
person includes that period (`includePause`). That is separate from turning
retrieval off (the compiler's `memoryRetrieval: off`, which forms but never
reads) and from forgetting (which deletes).

## Forgetting

What each action does, from the person's side:

| Action | The memory | Its source messages | Summaries built from them | The conversation |
| --- | --- | --- | --- | --- |
| Forget (a card) | deleted, with its earlier revisions, search row and index entry | kept, but withheld for good | rebuilt without them | untouched |
| Archive | kept, never read | withheld while it stays archived | rebuilt without them; rebuilt again on restore | untouched |
| Reject (review) | kept, never read | withheld while it stays rejected | rebuilt without them | untouched |
| Correct | the wrong revision is rejected, the correction takes its place | the wrong one's are withheld | rebuilt without them | untouched |
| Delete a message | memories formed only from it, and every summary citing it, are deleted (triggers) | gone | gone with it | the rest stays |
| Delete a conversation | everything formed from it is deleted | gone | gone | gone |
| Forget a summary | the summary is deleted and not formed again for that conversation | not withheld; the conversation is no longer recalled into others | — | untouched |

A *withheld* message (`withheldMessageSql`) stays in its conversation, where
it is history the person can read and the model sees when that conversation
continues, but is no longer memory material: summaries don't quote it,
formation never reads it again (rules or a model, so a paraphrase can't come
back from it), and recall into other conversations skips it. A title that
shares a content word with a withheld message is left out of summaries and
of what formation reads. Forget records the source messages durably
(`memory_suppressions.source_type/source_id`, migration 40); archive and
reject withhold from their own state, so restoring undoes it. Each of these
actions rebuilds the summaries of the conversations the memory came from
(`refreshEpisodes`): a summary with several facts keeps the others; one with
nothing left is removed.

Forget also records the exact text (content hash), so the same statement in
the same place is not formed again from new messages until the person asks
in so many words ("Remember that ...", made after the forgetting).

What this can't guarantee: the rule is about provenance and exact text. The
same fact written again in a new message in other words, or a different
memory that happens to mention the same name, is not recognised as the
forgotten fact. Archivist doesn't claim semantic forgetting.

### Recall from other conversations

Besides memories, Context Assembly v3 (`recallScope: all-chats`) and the
auto-balanced compilers (`searchScope: all-chats`) bring raw messages from
other conversations (`ContextCompilers::searchChatMessages`). Who may see
which message is one rule, `Memory::recallableMessageSql()`, applied inside
the search before its limit, so forbidden messages never take a place:

- **Only what the person wrote.** Assistant replies are never recalled into
  another conversation. A reply restates, paraphrases or adds to what it
  was told, and its link to the facts it repeats can't be established
  reliably (a reply may draw on any earlier turn, a tool result or its own
  guess). In its own conversation a reply is history as before.
- **The same owner:** the Agent and Hat recorded when the message was
  written (`messages.agent_id`, `messages.hat_id`); a message with neither
  reaches no other conversation.
- **The same Library rule as memories:** a message in a conversation with no
  Library may be recalled anywhere; one in a Library only where the reader
  may read that Library now (the Agent's "Read the Library" permission, as
  for memories: `memoryReader()`). So a Library's conversations never reach
  another Library's, nor a conversation with no Library, and revoking the
  permission takes effect on the next turn. A conversation moved to another
  Library follows it (its messages are judged by where it is now); a deleted
  Library's conversations are deleted with it.
- **Not withheld** (a forgotten, archived or rejected memory's source), not
  quoted by an archived or rejected summary, and not in a conversation whose
  summary the person forgot (the card stood for the whole conversation).
- **Not written while remembering was off** (`outsidePausesSql`), unless the
  person included the period.
- **Not replaced:** a message every one of whose memories was superseded
  ("Our editor is Sam Ortiz.") is recalled only when the request asks about
  the past (`asksAboutThePast`), like a superseded memory.
- A message with a credential (`Admission::containsCredential`) doesn't
  travel either, and for a reply made off this computer nothing
  `Admission::mayLeaveDevice` refuses is retrieved at all (see "Where
  memories may go"). Both are content checks on the rows the search reads,
  done before the limit: the search reads further pages until the limit is
  filled, so higher-ranking refused rows take no place (at most
  `recallScanLimit`, 200 rows, are read; past that the result is short).

`all-chats` therefore means every conversation this reader may read, never
a wider one. Archiving a conversation doesn't change recall (it isn't
forgetting). What the guarantee doesn't cover: the person's own later words
that repeat a forgotten fact in a new message, and any text that doesn't
come from a message (a file in the Library). Tests:
`assistantRepliesDoNotCarryForgottenFactsIntoOtherConversations` and
`crossChatRecallStaysInsideTheReadersLibraries` (core-ai-runtime), and the
recall check of `archivist-lab longitudinal`.

### Late answers

Formation that reads with a model commits later. At commit `store()` checks
again: remembering still on, the conversation still in the same Library, and
each source message still there, unchanged, outside every pause and not
withheld. Anything else is skipped; an edited message stays unread so it is
read as it is now.

A pass with several requests (one per owner) also checks each request
before it is sent (`ModelFormation::whyNotSend`, `MemoryFormationJob`):
remembering still on, the conversation still there and in its Library,
each message the request carries still there, unchanged, outside every
pause and not withheld; and the destination still the one chosen at the
start (the formation settings, consent, the Agent's model when formation
borrows it, and the provider's address). A request whose messages changed
is dropped; a changed destination or remembering turned off stops the
pass. Either way the rules' candidates and the answers already received
are stored through the same commit checks. A request already in flight
can't be recalled; its answer is judged at commit.

Shutdown and restart: a pass that hasn't committed stores nothing and
marks nothing read (one transaction at the end), so its messages are read
again the next time the conversation forms; a pass never resumes with
the settings it started under.

## Retrieval

`Memory::search` binds a `Reader {agentId, hatId, libraryId, chatId}` and
reads only what that reader may (`readableSql()`, the same rule as
`readable()`; a test checks they agree for every combination). Chat recall
(see "Recall from other conversations")
never crosses Hats, and neither do memories. Scoring:
`relevance × origin weight + subject named + importance + confidence +
recency`; superseded memories count only when the request asks about the
past (`asksAboutThePast`) or the compiler says `memoryHistory: always`.
Episodic summaries are searched only when the request asks about episodes.
With a query vector, memories embedded with the Library (see
`Retrieval/RETRIEVAL.md`) are found by meaning too, but only when the Library
has consent for memories at the embedding destination; personal memories are
embedded only by a model on this device. Lookups of what replaced a memory go
through the same reader rule, so history never quotes a memory the reader may
not see.

In Context Assembly memories are `Kind::Memory` candidates (priority 75, 400
tokens, 8 items) rendered as quoted reference material with
`memory-kind`, `origin`, `scope`, `status`, `review`, `valid-from` and
`valid-until` attributes, never instructions. A memory formed from a message
the conversation already sends is skipped. When older messages don't fit,
`formedFrom` brings back the memories formed from them (compaction without
forgetting).

## Where memories may go

A memory is *device-only* when it is `personal`, or when its text fails
`Admission::mayLeaveDevice` today (the rules may have grown since it was
stored). Device-only material goes only to a model whose requests stay on
this computer, decided by the request's real address
(`AIProvider::staysOnDevice`: a loopback address; a "local" provider pointed
at another machine is off the device). Each turn decides again, so switching
provider mid-conversation takes effect on the next reply.

The destination is established once per turn, in `ChatRunJob::memoryReader()`
(`Reader::external = !staysOnDevice`), and every automatic read takes that
reader. It does not depend on the context compiler: a compiler decides how
context is assembled and budgeted, never who may read what or where it goes.
`ContextCompilers::compile` requires the reader, and the recall search has
no overload without one, so no caller can leave the destination out.

Enforced in three layers, so a later stage can't rebuild what an earlier one
left out:

1. **Reading.** `Reader::external` makes device-only memories unreadable
   (`readable()` and `readableSql()`): no search result, historical result,
   replacement quoted for a historical result, rename brought along, or
   stand-in for compacted turns. The recall search
   (`ContextCompilers::searchChatMessages`) drops messages whose text
   `mayLeaveDevice` refuses, from any conversation, before its limit. This
   is the one rule for Context Assembly and the auto-balanced compilers
   alike.
2. **Assembly.** Each memory candidate carries `device-only` when it applies;
   `ContextSources::keepForDestination` drops device-only memories and
   recalled messages again before Context Assembly assembles.
3. **The last check.** Before an off-device request is sent, any included
   device-only item fails the turn ("nothing was sent"): in Context Assembly
   on the assembled items, in the auto-balanced compilers on the recalled
   candidates, before they become an evidence block.

| Compiler | Reaches other conversations | Destination rule |
| --- | --- | --- |
| recent-history, contiguous-history, turn-pairs, keyword-recency (v1) | no: the current conversation only | not needed; nothing is retrieved |
| auto-balanced v1, v2 (`searchScope: all-chats`) | yes, through the recall search | the search (1) and the guard (3) |
| context-assembly v3 (`recallScope: all-chats`, memories) | yes, recall search and memory search | (1), (2) and (3) |

Only context-assembly v3 and auto-balanced read memories. New Agents and the
seed Agent use v3 (migration 48 moved Agents still on the untouched
recent-history seed); an Agent on a v1 compiler forms memories that never
reach its replies.

Recalled evidence is the message alone, with its id, role and time: no
conversation title, in any compiler. A title is free text the person wrote
that these rules never check (it may name something personal, a credential
or a forgotten fact), and the model doesn't need it; auto-balanced v2 labels
the source "this conversation" or "another conversation" instead
(`recalledEvidenceCarriesNoConversationTitles`).

There is no fallback between compilers (an unregistered one fails the turn),
and Lab runs, Agents of a swarm and delegated tasks go through the same
`ChatRunJob`. A new compiler that retrieves anything automatically must read
through these searches with the run's reader, not its own SQL.

What the person is sending is not filtered: the current message and this
conversation's own history (including the compaction digest built from it)
go to the model the person chose for the conversation. Retrieved or
reconstructed material from elsewhere is what the rule covers.

Other routes: memory formation sends only `Admission::redacted` text, and
only to a model on this computer unless the person consented to a cloud
provider (a "local" server on another machine is refused); the reranker must
be on this computer; the planner sees the request and recent turns, never
memories; embeddings of personal memories need an on-device destination
(`EmbeddingConfig::staysOnDevice`). Tests:
`personalMemoriesNeverReachAnOffDeviceModel`,
`everyCompilerKeepsRecalledPersonalTextOnThisComputer`,
`compactionAndRecallKeepPersonalTextOnThisComputer`,
`aLocalServerOnAnotherMachineDoesNotFormMemories`,
`onDeviceMeansALoopbackAddress` (core-ai-runtime) and `scopeRuleAndSqlAgree`
(core-memory).

## Curation

The Maintenance librarian (see [LIBRARIAN.md](../Knowledge/LIBRARIAN.md))
calls `Memory::duplicates` on each pass: current, non-episodic memories of
the Library with the same kind and reader whose words overlap by 80% or more.
It records a `duplicate-memory` finding and changes nothing. Supersession by
subject stays the only automatic change, and it happens when a memory is
formed, not later.

## The person's controls

**The Memory view** (`archivist.memory`, Studio menu > Memory;
`qml/App/Memory/`, store `MemoryManagerStore`, QML `MemoryManager`) is the one
place for all of it, a workspace panel rather than a modal:

- **Current, Replaced, Set aside**: every memory, filtered by Agent, Hat,
  Library, type, source and when it was learned (`Memory::list`,
  `Memory::counts` and `Memory::facets` take the same filter, so the counts
  always match the list), with search. Each card shows where it came from
  (Agent, Hat, Library, the conversation, the date, how often it was used,
  the message on hover). **Correct** writes a new revision with origin
  `person` and keeps the old one in history; **Set aside** archives;
  **Forget** deletes it and everything derived.
- **Needs attention**: open librarian findings about memories (repeated,
  old temporary note, may be outdated, belongs with a Wiki page) and repeats
  `Memory::duplicates` finds now that no finding covers yet. **Keep this**
  sets the others aside; **Not the same**, **Keep it**, **Still right** and
  **Dismiss** close the question, recorded as a dismissed finding so it is
  not asked again. Nothing changes a memory without the person.
- **Controls**, each saying where it applies:
  - *Forming* (every Agent and Hat): remembering on or off (a pause), the
    method (rules, a model when unsure, a model on every message), where
    the model runs (this computer, or OpenAI after an explicit consent that
    ends when the person switches back), the daily request limit and today's
    usage (tokens a provider didn't report are shown as not reported, never
    as zero), and paused periods with **Include this period**.
  - *Using* (each Agent): whether its context reads memories. Only Assembled
    context does (`ContextCompilers::readsMemories`); the Agent editor's
    Memory and knowledge section has **Use what it remembers**.
  - *Search by meaning* (each Library): how many memories are searchable by
    meaning and whether they are sent to the embedding provider, with the
    same per-Library consent as the index strip.

The Hat editor's **Remembered** section (`qml/App/Hats/HatMemories.qml`)
keeps a short list for one Hat with the same card (`MemoryCard.qml`). The
Context Inspector lists the memories a reply used and why.

Screenshots of each state (populated, filtered, replaced, needs attention,
controls, remembering off, narrow, long text, empty):
`/mnt/project-files/memory-second-pass/memory-view/`.

## Tests

`tests/core_memory_test.cpp` (store, supersession, corrections, deletion
triggers, scope rules, formation rules, credentials, embeddings) and
`tests/core_ai_runtime_test.cpp` (retrieval in a turn, compaction rescue,
inspector manifest, use counts). Benchmarks: `lab/datasets/archivist-memory`
and `lab/datasets/archivist-continuity`.
