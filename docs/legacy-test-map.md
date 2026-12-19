# Legacy test map (M1 7a)

The Express backend is being removed (M1 section 7). Before it goes, this map
gives every behaviour its old root scripts checked an owner in the native
tests, or a numbered gap (G1, G2, …) for M1 7b to close. A closed gap keeps
its number and names the test that closed it. A behaviour the
native app no longer has is listed as "not retained" (N1, N2, …), with the
reason.

`node --test scripts/test-legacy-test-map.mjs` (part of `npm run check:fast`) keeps this file honest: every
`file::function` named here must exist in `frontend/tests`, and every gap and
"not retained" number must be unique.

Native test files are in `frontend/tests`, run by `npm run test:native`
(CTest names are the file names with dashes, e.g. `core-ai-test`).

## The 11 root scripts

| Script | What it ran | Other users found | Plan |
| --- | --- | --- | --- |
| `test:chat-agents` | `scripts/test-chat-agent-rosters.mjs` against a temporary Express server | `devHandoff.md` | Map below, then remove in 7c |
| `test:collections` | `scripts/test-collections.mjs` against a temporary Express server | `devHandoff.md` | Map below, then remove in 7c |
| `test:ai-runtime` | `scripts/test-ai-runtime.mjs` | `devHandoff.md` | Map below, then remove in 7c |
| `test:ai-tools` | `scripts/test-ai-tools.mjs` | `devHandoff.md` | Map below, then remove in 7c |
| `test:ai-tool-loop` | `scripts/test-ai-tool-loop.mjs` | `devHandoff.md` | Map below, then remove in 7c |
| `test:ai-edit-proposals` | `scripts/test-ai-edit-proposals.mjs` | `devHandoff.md` | Map below, then remove in 7c |
| `test:ai-edit-transactions` | `scripts/test-ai-edit-transactions.mjs` | `devHandoff.md` | Map below, then remove in 7c |
| `test:library-index` | `scripts/test-library-index.mjs`: scanned the **active** Library in `backend/data/archivist.db` through a running API | `devHandoff.md` | Replaced in 7a by isolated native fixtures (see "Library index") |
| `check:language-support` | `check:ide -w frontend`, a backend build, `lsp:doctor` | none | Keep the IDE check and `lsp:doctor`; drop the backend build in 7c |
| `core:migrations` | Regenerated the core's SQL from `backend/src/database/migrations.ts` | `scripts/check.mjs`, `docs/development.md` | Replaced in 6c by `check:migrations` (the core owns its migrations) |
| `dev:backend` | Started the Express server | `ExplorerDock.qml` (a hint in an error message), `scripts/qt-stop` (a process-name pattern) | Remove in 7c together with both mentions |

None of these scripts is called by CI (`.github/workflows`), by
`npm run check:fast`, or by any package outside this repository. The only callers
are the documentation and the two mentions of `dev:backend` above.

`scripts/test-chat-workspace.mjs` is not one of the 11: it loads the QML
JavaScript in a VM, needs no server, runs in `npm run check:fast`, and stays.

## Chat Agent rosters (`test-chat-agent-rosters.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| A new Chat attaches its initial active Agent | `core_chats_test.cpp::createsListsAndSelects` |
| Attaching an Agent extends the roster | `core_chats_test.cpp::updatesTitleAndAgents` |
| An attached Agent can become the active Agent | `core_chats_test.cpp::updatesTitleAndAgents` |
| A non-active Agent detaches without changing the active one; detaching the active Agent is refused | `core_chats_test.cpp::updatesTitleAndAgents` |
| An Agent attached to a Chat cannot be archived | `core_agents_test.cpp::duplicatesArchivesRestoresAndDeletes` |
| Deleting the active Agent moves the Chat to the default Agent | `core_agents_test.cpp::duplicatesArchivesRestoresAndDeletes` |
| Deleting the active Agent keeps the Chat's other attached Agents, removes the deleted one from the roster, and reports how many Chats were moved | **G1**, closed by `core_chats_test.cpp::deletingTheActiveAgentKeepsTheRoster` |

## Collections (`test-collections.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| A parent Collection includes its active descendants in scope | `core_collections_test.cpp::createsUpdatesAndScopesCollections` |
| Scope includes the Libraries of descendants | `core_collections_test.cpp::createsUpdatesAndScopesCollections` |
| The default Agent survives scope compilation | `core_collections_test.cpp::createsUpdatesAndScopesCollections` |
| A Collection cannot move beneath its own descendant; missing references are refused | `core_collections_test.cpp::createsUpdatesAndScopesCollections` |
| Selection persists and reconciles the selected Library and Chat | `core_collections_test.cpp::selectsArchivesAndRestores` |
| Archiving the selected Collection returns to All Work | `core_collections_test.cpp::selectsArchivesAndRestores` |
| Scope includes Chats owned by its Libraries as well as direct Chat references, and keeps the two lists distinct | **G2**, closed by `core_collections_test.cpp::scopeKeepsDirectAndLibraryChatsApart` |
| Adding a Chat to a Collection does not change which Library owns the Chat | **G3**, closed by `core_collections_test.cpp::scopeKeepsDirectAndLibraryChatsApart` |
| A refused update (for example a missing reference) leaves the name and the references unchanged | **G4**, closed by `core_collections_test.cpp::aRefusedUpdateChangesNothing` |
| Archiving a Collection archives its whole subtree; restoring goes parent first, one Collection at a time | **G5**, closed by `core_collections_test.cpp::archivingTakesTheSubtree` |

## AI Runs (`test-ai-runtime.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| Run events are recorded in order with sequence numbers | `core_ai_test.cpp::runsTrackEventsAndPhases` |
| A second active Run in one Chat is refused | `core_ai_test.cpp::runsTrackEventsAndPhases` |
| Streamed deltas reach the assistant message exactly; the completed Run keeps its final response | `core_ai_runtime_test.cpp::streamsAToolLoopIntoTheAssistantMessage` |
| A finished Run replays the same durable event sequence | `core_ai_runtime_test.cpp::streamsAToolLoopIntoTheAssistantMessage` |
| Cancelling mid-stream keeps the partial response, never completes, and the message matches the Run | `core_ai_runtime_test.cpp::contextAssemblyStreamsAndCancels` |
| An interrupted Run is recovered once, keeps its streamed text, explains the failure and updates the message | `core_ai_test.cpp::recoversInterruptedRuns` |
| Run activity reports retrieved Library sources and source and token counts | `core_ai_runtime_test.cpp::contextAssemblySendsEvidenceAsQuotedData` |
| Run activity records the names of files the person attached and which of them entered the context | **G6**, closed by `core_ai_runtime_test.cpp::runActivityNamesAttachedFiles` |

## AI tools (`test-ai-tools.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| The built-in tool registry (ids, order, schemas, availability) | `core_ai_tool_contracts_test.cpp::toolContractsMatchSnapshot`, `core_ai_tool_contracts_test.cpp::everyListedToolIsDiscoverableAndOrdered` |
| `list_directory`, `search_filenames`, `search_library`, `read_file`, `read_file_range`, `read_file_ranges` return what they promise | `core_ai_tool_contracts_test.cpp::toolContractsMatchSnapshot` (pinned outputs), `core_ai_test.cpp::toolsRecordExecutionsAndEvents` |
| Invalid input and unknown tools fail with structured error codes and are stored as failed executions | `core_ai_test.cpp::toolsRecordExecutionsAndEvents`, `core_ai_tool_contracts_test.cpp::toolContractsMatchSnapshot` |
| Lifecycle event payloads (requested, started, completed, failed) | `core_ai_tool_contracts_test.cpp::toolContractsMatchSnapshot` |
| A tool cancelled with its Run is stored and reported (`tool.cancelled`) as cancelled, not failed, and every lifecycle event names the stored execution it belongs to (the snapshot drops the id) | **G7**, closed by `core_ai_test.cpp::cancelledToolsAndExecutionIds` |
| Duplicate tool ids are refused at registration | **N1**: the native catalog is a compiled table with no registration; `core_ai_tool_contracts_test.cpp::everyListedToolIsDiscoverableAndOrdered` pins the ids |
| Test-only tools that time out, return invalid output, or need write permission | **N2**: the native catalog has no way to add test tools, and every built-in write tool is proposal-only, so `timed_out`, `invalid_output` and `permission_denied` cannot be reached from a test. The guards stay in `ai_tools.cpp` |

## AI tool loop (`test-ai-tool-loop.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| A tool call streams through a second provider round into the answer | `core_ai_runtime_test.cpp::streamsAToolLoopIntoTheAssistantMessage` |
| Tool results stay inside their budget | `core_ai_runtime_test.cpp::contextAssemblyKeepsToolResultsInBudget` |
| Evidence reaches the model as quoted data before the question | `core_ai_runtime_test.cpp::contextAssemblySendsEvidenceAsQuotedData` |
| The tool plan: enough automatic retrieval hides discovery and full-file reads and leaves only bounded, batched range verification with one tool round; empty retrieval offers the full read set; an explicit request to test tools offers read and proposal tools; a file-change request offers the proposal tools; the Run reports the plan and its call and round counts | **G8**, closed by `core_ai_runtime_test.cpp::toolPlanFollowsTheRequest` and `core_ai_runtime_test.cpp::verificationAfterRetrievalIsCapped` |
| Retrieval reserves evidence for each subject the question names, and a standalone question uses a focused window of recent history | **G9**, closed by `core_ai_runtime_test.cpp::retrievalCoversEveryNamedSubject` |
| A second tool round after retrieval fails the whole turn | **N3**: the native runtime deliberately runs the calls made at the limit and then makes the model answer without tools, instead of failing the turn (`ai_runtime.cpp`, "At the limit, these calls still run"). Pinned by `core_ai_runtime_test.cpp::verificationAfterRetrievalIsCapped` |
| A directly grounded answer uses one provider round, no tool rounds, and stores no tool executions or events | **G10**, closed by `core_ai_runtime_test.cpp::aGroundedAnswerUsesNoTools` |
| On a file-change turn the model's own claim to have written files is replaced by the truthful proposal-only reply | **G11**, closed by `core_ai_runtime_test.cpp::fileChangeTurnsNeverClaimWrites` |
| The loop's create and patch proposals do not write, and a patch records the file's hash for the stale check | `core_ai_test.cpp::approvesAndUndoesProposedEdits`, `core_ai_test.cpp::staleProposalsDoNotWrite` |

## AI edit proposals (`test-ai-edit-proposals.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| `create_file` and `patch_file` build one proposal without writing | `core_ai_test.cpp::approvesAndUndoesProposedEdits` |
| `create_directory` and `rename_file` with non-ASCII names | `core_ai_test.cpp::renamesAndCreatesDirectoriesWithUnicodeNames` |
| All five proposal tools run and report a proposal | `core_ai_tool_contracts_test.cpp::toolContractsMatchSnapshot` |
| Inspection refuses: a target that already exists, a path outside the Library, an unsupported extension (`.exe`), a package folder (`.app`), an existing directory, a rename that changes folder, a move that changes name, two operations on one path, and a proposal from a Run that is not active | **G12**, closed by `core_ai_test.cpp::proposalToolsRefuseUnsafeTargets` |
| All five primitives in one Run join one proposal in a fixed order, keep the Run's provenance, reload from the database, and the Run's trace reports one proposal with cumulative counts | **G13**, closed by `core_ai_test.cpp::allPrimitivesJoinOneProposal` |
| "Expected schema version 22" | **N4**: superseded by the frozen migration baseline, `core_database_test.cpp::shippedMigrationsMatchTheFrozenBaseline` |

## AI edit transactions (`test-ai-edit-transactions.mjs`)

| Legacy behaviour | Owner |
| --- | --- |
| Whole approval applies every operation once, and undo reverses them | `core_ai_test.cpp::approvesAndUndoesProposedEdits` |
| A failed step rolls back every earlier step; a failed undo keeps the completed edit | `core_ai_test.cpp::aFailedStepRollsBackEveryEarlierStep`, `core_ai_test.cpp::aFailedUndoKeepsTheCompletedEdit` |
| A stale proposal fails closed before the first write | `core_ai_test.cpp::staleProposalsDoNotWrite` |
| Rejecting stores the decision and writes nothing | `core_ai_test.cpp::rejectsProposals` |
| Case-only renames, and case variants of other files | `core_ai_test.cpp::renamesThatOnlyChangeLetterCase`, `core_ai_test.cpp::aCaseVariantOfAnotherFileIsNotARename` |
| After approval and after undo, the catalog keeps file identity across patch, rename and move, the text index and Git status refresh, final hashes are stored, and the trace gets approval, verification, completion and synchronization events | **G14**, closed by `core_ai_edit_transactions_test.cpp::approvalAndUndoKeepDerivedStateInStep` |
| Approving selected operations runs only those and rejects the rest; an invalid selection rolls back and leaves the proposal open | **G15**, closed by `core_ai_edit_transactions_test.cpp::selectedApprovalRunsOnlyWhatWasChosen` |
| Only the latest completed transaction can be undone | **G16**, closed by `core_ai_edit_transactions_test.cpp::undoGoesNewestFirst` |
| Undoing a partly approved transaction reverses only what ran and keeps the rejected operations | `core_ai_edit_transactions_test.cpp::selectedApprovalRunsOnlyWhatWasChosen` |
| Undo refuses to remove a created folder that now holds the person's files, and fails closed over later edits while staying retryable once the recorded state is restored | **G17**, closed by `core_ai_edit_transactions_test.cpp::undoFailsClosedOverLaterWork` |
| A failed refresh of derived state is reported as a warning and does not roll back the completed file change | **G18**, closed by `core_ai_edit_transactions_test.cpp::aRefreshProblemIsOnlyAWarning` |
| "Expected schema version 22" | **N4** (above) |

## Library index (`test-library-index.mjs`)

The old diagnostic read the developer's active database and needed a running
backend. It is replaced by fixtures that build their own Library in a
temporary folder. `npm run test:library-index` now runs them:

| Legacy check | Owner |
| --- | --- |
| A scan indexes chunks | `core_library_files_test.cpp::scansCatalogsAndIndexes` |
| A second scan reuses unchanged documents | `core_library_files_test.cpp::scansCatalogsAndIndexes` |
| A known term returns results | `core_library_files_test.cpp::scansCatalogsAndIndexes`, `core_retrieval_test.cpp::exactTermsFindIdentifiersFilesAndSymbols` |

## Gaps for 7b

| Gap | Domain | Native test that should own it | Status |
| --- | --- | --- | --- |
| G1 | Rosters | `core_chats_test` | Closed |
| G2–G5 | Collections | `core_collections_test` | Closed |
| G6 | AI Runs | `core_ai_runtime_test` | Closed |
| G7 | AI tools | `core_ai_test` | Closed |
| G8–G11 | AI tool loop | `core_ai_runtime_test` (fake provider) | Closed |
| G12–G13 | Edit proposals | `core_ai_test` | Closed |
| G14–G18 | Edit transactions | `core_ai_edit_transactions_test` (new), kept apart from chat, collection and indexing cases | Closed |
