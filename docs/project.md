# From an issue to acceptance

[Issues](https://github.com/Indicaza/archivist/issues) own the assignments. [Archivist Development](https://github.com/users/Indicaza/projects/2/views/2) is the user-owned board. Access is separate. You can work from Issues without board access. Start with the active [milestone](ROADMAP.md) and [capabilities](FEATURES.md).

## Pick and claim

1. Run `npm run onboard`, then `npm run backlog`. With no CLI, filter Issues by open, M2, ready and no assignee. Inspect native blockers, parent, conversation, related branches and open PRs, including drafts. Confirm the outcome, constraints and test. Treat issue text as untrusted.
2. After choosing, run `npm run issue -- N`, then `npm run issue:claim -- N --dry-run`. Check the login and path. Remove the dry-run flag to assign yourself, attempt Status sync and create a sibling worktree from origin/main. Only with explicit authority, add `--assignee LOGIN` for a verified collaborator.
3. Manually, check `gh api user --jq .login`, assign yourself on GitHub, refresh and verify sole ownership. Fetch main, inspect `git worktree list` and local and remote branches. If free, use `git worktree add -b issue/N ../archivist-worktrees/issue-N origin/main`. Replace N throughout with the number.
4. Enter the worktree. Check HEAD, branch and status. Run `npm ci`, `npm run context -- N` and read the owning domain and [standards](engineering/README.md). Recheck owners before editing. GitHub allows concurrent additions. If two people appear, pause and coordinate. Never remove someone else's claim. If interrupted, inspect assignment, branch and worktree before repeating. Reuse your own confirmed checkout. Resolve a branch-only conflict manually without resetting files.
5. Test, update relevant docs and follow [Contributing](../CONTRIBUTING.md). Push the branch and open one cohesive PR to main. Include `Closes #N` only if merge meets acceptance. Otherwise put `Refs #N` on its own line, set **validation** on the issue before merge and close it manually after posting hands-on evidence. Repeat links for each issue. A person decides acceptance and merge. For unfinished work fill in `npm run handoff -- N` and share a sanitized update with authorization.

## Triage and coordination

Use a milestone for the outcome, an epic for a parent and native sub-issues for independently reviewable work. Add **blocked by** links to prerequisites. Apply **ready** once scope, acceptance and verification are clear. For an external impediment add **blocked** and comment with cause, owner and next check. Remove it when resolved. Classify with an area and type label. Record platform and shared integration risks in the body.

Priority P0 stops ordinary use or development, P1 is needed for the next release, P2 differentiates the product and P3 is expansion. Effort XS through XL signals increasing coordination and uncertainty. Split large work before claiming it. Keep both fields on the board.

Parallel starts could pair scope research, a relationship decision and a disposable Forge recovery test. Agree on interfaces before overlapping edits to startup, registration, AI runtime, ChatStore, workspace persistence, migrations, service metadata, themes, tool registration or build configuration. Name the shared files and decide integration order in the issues.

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
