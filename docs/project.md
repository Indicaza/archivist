# Working together through GitHub Issues

Each [GitHub issue](https://github.com/Indicaza/archivist/issues) records the outcome, acceptance criteria and current assignee. A linked pull request holds the implementation and review. The [private Kanban board](https://github.com/users/Indicaza/projects/2/views/2) groups the same issues by status. Anyone can follow the workflow without board access, a specific assistant or local helper scripts.

## Pick and claim

1. **Find work.** Check the [active milestone](ROADMAP.md) and [ready issues without an assignee](https://github.com/Indicaza/archivist/issues?q=is%3Aissue%20is%3Aopen%20label%3Aready%20no%3Aassignee). Read the latest comments, parent, dependencies and [open PRs](https://github.com/Indicaza/archivist/pulls), including drafts. Pass over anything blocked, awaiting validation or already being implemented.
2. **Claim one outcome.** Assign yourself on the issue and refresh to confirm. If you cannot assign yourself, comment with your intended approach and request assignment from a maintainer. Wait for confirmation. If claims overlap, agree on one owner or split the work into independently testable sub-issues with separate assignees.
3. **Coordinate before editing.** Branch from current main as `issue/N` using the issue number for N. If another issue touches the same code, link the issues and agree on shared interfaces and merge order. For coupled work, add a native **blocked by** relationship.
4. **Show progress where others can see it.** Put important decisions and blockers on the issue or a linked draft PR. No daily report is needed. If stepping away, leave the branch, commit, completed work, verification, blocker and next action. Confirm a handoff before changing the assignee.
5. **Request review.** Mark the PR ready when the scope and evidence match the issue. Ask a teammate to check the acceptance criteria and reproduce the highest-risk case. Push fixes to the same branch. A human maintainer decides whether to merge.
6. **Close after acceptance.** Use `Closes #N` when merge satisfies the issue. If someone needs to try the result after merge, put `Refs #N` on its own line in the PR and add the **validation** label to the issue before merging. Record the hands-on result and close the issue when accepted. Repeat the appropriate link for every issue.

Have an idea? Search existing issues first. If there is no match, [open an issue](https://github.com/Indicaza/archivist/issues/new/choose) describing the problem, desired outcome and how someone could verify it. An investigation can finish with evidence and a decision.

## How the board follows the work

| Status | What the team does |
| --- | --- |
| Backlog | Clarify scope, dependencies and acceptance before adding **ready**. |
| Ready | Pick an unassigned issue once blockers are clear. |
| In progress | Work on the assigned issue, draft a PR or address review and check failures. |
| Blocked | Record the dependency or add **blocked** and explain what needs to happen next. |
| In review | Review the linked PR and check its verification results. |
| Validation | Try the merged change and record the outcome on the open issue. |
| Done | The issue is closed. Reopen it if acceptance fails. |

**If the board lags, trust the issue and linked PR.** The event workflow requires maintainer configuration after merge. Until enabled, maintainers can refresh cards with [reconciliation](#status-rules-and-recovery). Nobody needs to move a card to claim work.

## Optional command line

Use the [developer commands](development.md#optional-contributor-commands) from the repository root. Substitute an issue number for N. Add `--dry-run` to preview any assignment or resume operation.

- **Delegate** with `npm run issue:claim -- N --assignee LOGIN`. This only assigns and attempts board sync. Include the intended outcome and any decisions on the issue. The helper returns shareable links and the resume command without posting comments.
- **Start** with `npm run issue:claim -- N`. Inspect the reported directory and switch to it. Run `npm ci` and `npm run doctor`. Use a disposable application profile.
- **Resume** with `npm run issue:resume -- N`. On the previous machine, push the branch and post a reviewed `npm run handoff -- N` summary first. Unpushed work stays on that machine. On the new machine verify HEAD, read the recent comments and check earlier discussion for decisions. Only the canonical origin branch `issue/N` is resumed automatically. An unrelated PR or fork needs manual inspection.

GitHub assignment is additive. The helper rechecks the authenticated user, owners, branch and blockers before and after assignment. Two requests can still race. Stop if another owner appears, record the conflict and coordinate before editing. Never silently unassign another person.

### Choosing useful work

Use `npm run backlog -- --json` for unowned candidates or `npm run project:status -- --json` for all open issues. Priority sorts first, then fewer same-area overlaps, smaller effort and issue number. Missing board access leaves private metadata unknown. Use the issue URL for acceptance criteria. Check the parent, linked PRs and branches before claiming. The overlap hint cannot see unpublished changes or predict every shared file.

For a short session look for XS or S with reproducible verification. For a first contribution prefer a bounded investigation or good first issue with tools you already have. To diagnose milestone delays inspect dependencies, blocked and validation labels and decision requests in the issue. Investigations deliver evidence, while implementation tasks deliver behaviour and tests. A ready investigation does not authorize its proposed product change.

## Triage and coordination

Use a milestone for the outcome, an epic for a parent and native sub-issues for independently reviewable work. Add **blocked by** links to prerequisites. Apply **ready** only after confirming scope, acceptance and verification. If a ready task acquires a native blocker, it becomes Blocked and returns to Ready when the last blocker closes. Omit **ready** if a decision is still needed. Closing the dependency alone then returns it to Backlog. For an external impediment add **blocked** and comment with cause, owner and next check. Remove it when resolved. Classify with an area and type label. Record platform and shared integration risks in the body.

Priority P0 stops ordinary use or development, P1 is needed for the next release, P2 differentiates the product and P3 is expansion. Effort XS through XL signals increasing coordination and uncertainty. Split large work before claiming it. Keep both fields on the board.

Agree on interfaces before overlapping edits to startup, registration, AI runtime, ChatStore, workspace persistence, migrations, service metadata, themes, tool registration or build configuration. Name the shared files and decide integration order in the issues.

## Status rules and recovery

`npm run project:sync` previews changes. Add `-- --apply` to reconcile or `-- --apply --issue N` for one item. Reads current GitHub facts each time. A partial add or field update can be retried. Never changes assignments, closes issues or deletes branches. Priority and effort stay human-controlled.

- Closed items become Done. Reopening recomputes from current facts. Manually archive accepted items after milestone review and restore archived cards before reopening.
- Open blockers take precedence. Any draft, change request or failed check on a linked open PR means In progress. Otherwise open PRs mean In review. Inspect individual PRs for pending checks and requested reviewers.
- With no open PR, validation takes precedence over assignment, then Ready, then Backlog. A merged PR alone cannot prove hands-on acceptance. Use the label and link convention above.
- During triage inspect reported missing parents, blockers, branches without PRs, PR links and assignments untouched for two weeks. Some are intentional. Check access and discuss before changing anything. If Projects access is unavailable, continue via Issues and ask a board maintainer to reconcile.

## Maintainer setup

The live board is Indicaza project 2. The owner can grant contributors access under Project settings → Manage access. Keep the board private unless explicitly changing visibility. Repo access and Projects access are separate. `npm run project:setup` previews missing labels, milestones, views and custom fields. With the owner's project and repository permissions add `-- --apply`. It preserves existing views and only initializes the default Status choices on an empty board. Inspect custom options by hand. The roadmap filters epics. Set dates in the roadmap when targets are agreed.

For event sync, provision a dedicated credential with write access to the user project and read access to repository issues, pull requests, checks and statuses. Prefer a narrowly scoped automation identity. Test read access with the preview. In repository Settings → Secrets and variables → Actions add secret `ARCHIVIST_PROJECT_TOKEN`, then variable `ARCHIVIST_PROJECT_SYNC` set to `enabled`. Never reuse a contributor's CLI token. The repository token alone cannot be assumed to write this board. Disable the variable to pause and revoke compromised credentials.

After merge, dispatch Project reconciliation on main and compare the preview. Issue, PR and completed CI events refresh the board from trusted main only. No PR code or artifacts run with that credential. New PR commits also trigger a refresh. Review submissions, dependency edits and missed events are covered by the same gated reconciliation at 05:27 and 17:27 UTC or by manual dispatch. Avoid conflicting native status rules. For credentials or API failures read the failed step, restore access, preview and retry. Check the [workflow](../.github/workflows/project.yml) when changing event coverage.

### Lifecycle smoke test

Before enabling automation run `node --test scripts/dev/test.mjs scripts/project/test.mjs` from the root with Node 24 and Git. The fixtures exercise assignment conflicts, cross-clone recovery, dependency resolution, unassignment, draft, review, requested changes, PR closure, merge, validation, closure and reopening. They make no GitHub writes.

After merge use a genuine ready contribution. Check repository Actions permissions, the dedicated credential and enable variable above. Run **Actions → Project reconciliation → Run workflow** on main. Compare the issue and board after each meaningful change.

1. Confirm Ready and no owner. Preview the claim, then claim with authorization. Confirm the correct owner and In progress.
2. Push the issue branch. Open a draft with a `Refs #N` line. Confirm In progress. Mark ready and request review. Confirm In review. A failed check or requested changes should return it to In progress. Recheck after a fix and fresh review.
3. For manual acceptance, label the issue **validation** before a maintainer merges. Confirm Validation while the issue stays open. Record results and close to reach Done. Check dependent issues and rerun the preview for drift. Do not manufacture a rejection or merge for testing.

A failed sync does not undo assignment. Check the run log and retry on main. Disable the variable if the board behaves unexpectedly. Use the issue history as the recovery record.
