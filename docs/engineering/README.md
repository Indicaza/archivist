# Engineering a change

Follow these conventions as you touch a feature. Leave unrelated cleanup alone. A useful test of a diff is whether another contributor can trace an input to the resulting state and debug it without the conversation that produced it.

## Start with ownership

1. Find the [domain](../development.md#where-to-make-a-change), a neighbouring implementation and its closest test. Follow names and file layout there. Name operations with verbs and values with domain nouns. Keep units and ownership visible, especially for IDs, paths, durations and byte counts.
2. Keep one policy in one place. QML emits intent, App translates results into UI state, Core validates invariants and owns persistence. Put a new component beside its consumer until a second real use demonstrates the shared contract. Check [existing debt](../tech-debt.md) before introducing another adapter.
3. Keep validation, planning and execution independently testable. Use early returns for invalid input. Split a long handler where responsibilities change. Explain surprising invariants or tradeoffs in comments. Remove generated scaffolding, wrappers without a purpose and comments that repeat code.
4. Describe failure to the caller with operation, safe identifier and recovery action. Distinguish absence, cancellation, partial success and failure. Log once at the boundary that has context. Omit prompts, file contents, credentials, personal paths and provider payloads. Inject clocks, process runners or fixtures where needed to reproduce failures.

## C++20 and Qt

Prefer values, const references for borrowed large inputs and RAII for files, transactions and locks. Pick one lifetime owner per object. Use QObject parenting for children on the same thread, unique ownership for independent resources and QPointer for observed QObjects that may disappear. Give lambda connections a context object. Avoid reference captures that outlive the stack.

Keep expensive work off the UI thread. Bound queue length, concurrency, retries and timeouts. Cancel on teardown, deliver results to the receiver's thread by queued signal and reject late results by request or resource ID. Test switching chats mid-request and destroying the receiving view. Emit change notifications only for real changes. Never share a thread-bound database connection across workers.

Use the domain repository and parameterized queries. Wrap related writes in a transaction, roll back errors and notify stores after commit. Follow the [migration rules](../../CONTRIBUTING.md#safe-migrations). Validate paths and permissions in Core for both UI and agent calls. Test denied, stale and interrupted operations in disposable directories.

## QML interaction review

Start with a neighbouring surface and its shared controls. Use Theme colours, type sizes, spacing, icon assets and motion timings. Align the visible glyph, text baseline and focus ring. Give a single primary action visual priority. Keep animations short, interruptible and optional where reduced motion is supported.

Walk the surface with Tab, Shift+Tab, Enter and Escape. Restore focus after dismissal. Supply accessible names and roles, label icon buttons and pair colour with text or shape. Check contrast, long strings, narrow and detached windows, high DPI and both pointer and keyboard feedback. Show distinct loading, empty, error with retry and success states. Prevent double submission. Preserve drafts on failure.

Use the [UI Lab](../../scripts/observatory/README.md) with a disposable profile. Capture comparable before and after screenshots or a short recording, viewport and scale. Ask a person to try the task cold and note confusion, unnecessary clicks or motion. Redact personal content.

## TypeScript and Node

Keep strict types at editor and terminal boundaries. Parse external data as unknown and narrow it before use. Keep transport and rendering separate. Use existing ESM modules, explicit exports and Node built-ins for development commands. Pass argument arrays to processes, check exit status, bound output, handle missing tools and test paths with spaces, Unicode, Windows separators and case-sensitive filesystems. Avoid shell interpolation. Explain dependency cost and update the lockfile with npm. Never introduce a Node application server for a developer command.

## Review and maintenance

Apply the same bar to every author. Ask for a smaller diff if you cannot explain a generated function, its resource bounds or its failure paths. Reproduce the regression, add a focused check and inspect the final diff for duplication, hidden errors, unrelated churn and test weakening. Record exact evidence per [Contributing](../../CONTRIBUTING.md).

Change the capability inventory when behaviour changes, the development guide when commands change, a decision record when a durable boundary moves and the roadmap when an outcome lands. Small internal edits need no ceremonial documentation. Run `npm run docs:check`. Track remaining debt with a concrete symptom and a test in Issues.
