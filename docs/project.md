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

The [developer commands](development.md#optional-contributor-commands) support the same workflow. Use `npm run backlog`, inspect `npm run issue -- N` and preview `npm run issue:claim -- N --dry-run`. With authorization, remove the dry-run flag to assign yourself and create a separate worktree. If you already claimed the issue manually, check the current branch and worktrees before proceeding. Keep the original checkout intact.

## Triage and coordination

Use a milestone for the outcome, an epic for a parent and native sub-issues for independently reviewable work. Add **blocked by** links to prerequisites. Apply **ready** once scope, acceptance and verification are clear. For an external impediment add **blocked** and comment with cause, owner and next check. Remove it when resolved. Classify with an area and type label. Record platform and shared integration risks in the body.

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

After merge dispatch Project reconciliation on main and compare the preview. Issue, PR and completed CI events refresh the board from trusted main only. No PR code or artifacts run with that credential. Review decisions, dependency edits and events missed while disabled may need a manual dispatch. Avoid conflicting native status rules. No scheduled runs. For credentials or API failures read the failed step, restore access, preview and retry. Check the [workflow](../.github/workflows/project.yml) when changing event coverage.
