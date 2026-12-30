# Contributing to Archivist

Thanks for helping. This page says how a change gets in; [docs/development.md](docs/development.md) says how to build, run and test, and [AGENTS.md](AGENTS.md) adds the rules for coding agents. People and agents follow the same rules.

Archivist has no open-source license yet. Ask the repository owner before reusing code elsewhere.

## Your first change

Choose or propose a [GitHub issue](https://github.com/Indicaza/archivist/issues). Agree on the outcome and confirm the assignee before starting. Follow the [team workflow](docs/project.md) and [engineering guide](docs/engineering/README.md). People own intent, product taste, architectural judgment, experiments, hands-on testing and acceptance. Assistants can research, plan, implement, test, review, document and help with coordination within the permissions you grant. Keep every diff understandable and debuggable by a person. Describe friction in the issue with a concrete improvement.

## Small pull requests

- **One change per branch and PR.** A bug fix, a refactor and a feature are three PRs. Large work is split into parts that each build and pass on their own.
- **Keep the diff inside the change.** No drive-by formatting, renames or "while I was here" fixes; open another PR for those.
- **Find the owner first.** [docs/development.md](docs/development.md#where-to-make-a-change) maps areas to their folders, and the domain READMEs under `frontend/src/Core/Domains/` explain their rules.
- **Branch from `main`** (or from the integration branch a milestone names) and target that branch.

## Focused tests

Every behaviour change comes with a test that would have caught it: a native test in `frontend/tests/` for C++ and stores, a script test in `scripts/` for JavaScript and repository rules, or a UI Lab scenario for interaction. Check that it fails without your fix.

While you work, run only what covers your change, for example `npm run test:native -- -R core-retrieval` or `node scripts/test-chat-workspace.mjs`. Before you open the PR:

```sh
npm run check:fast      # always
npm run check:pre-pr    # when you changed C++, QML, CMake or the editor bundle
```

`npm run verify -- <commit>` checks an exact commit on your machine in a separate, incremental worktree; see [AGENTS.md](AGENTS.md#verify-on-a-machine).

Never skip, disable or loosen a test to get a green run.

## What a pull request records

PRs get portable checks. Verify locally with `npm run verify` and the focused tests (see [Platforms](docs/platforms.md#continuous-integration)). Each PR body says:

- **What changed and why**, in a few sentences, and anything a reviewer should look at closely (a behaviour change, a risky spot).
- **Evidence**: the commit, the OS you ran on, the exact commands and their pass/fail/skip counts. A platform you couldn't run is listed as "awaiting OS verification", not left out.
- **Try it**: a short list of what to check by hand in the app.

## Generated files

Some files are generated and committed. Change their inputs, run the generator and commit both; never edit the output by hand. The checks fail when they drift.

| Files | Regenerate with | Checked by |
| --- | --- | --- |
| Vendored icons and the Seti registry (`frontend/qml/App/Icons/Assets`, `GeneratedSetiRegistry.js`) | `npm run icons:vendor` | `npm run icons:check` |
| QML type metadata (`frontend/qml-tooling/Archivist/Services/plugins.qmltypes`) | `npm run qml:types` after a build | CI's "QML service metadata" step |
| Migration baseline (`frontend/tests/fixtures/migrations-baseline.json`) | only when adding a migration; see the migrations README | `npm run check:migrations` |
| Explorer tree expectations (`scripts/fixtures/explorer-tree/*.expected.json`) | `node scripts/test-explorer-tree.mjs --update`, then review the diff | `check:fast` |

The editor bundle (`frontend/dist/ide`) and everything under `build/` and `runtime/` are build output and are never committed.

## Safe migrations

The native core owns the database schema, and shipped migrations are frozen.

- Change the schema only by adding a new migration, as the [migrations README](frontend/src/Core/Database/Migrations/README.md) describes, then run `npm run check:migrations` and the native tests.
- Test migrations against copies of databases in a disposable folder or profile. Never run a migration, a cleanup or a legacy script against your own Library database.
- A database newer than the build is refused and left untouched; keep it that way.

## Review

- A PR needs its local verification recorded in the body (above) and a review before it merges.
- Reviewers check that the change stays in scope, the test would catch a regression, and the evidence matches the claims.
- Only maintainers merge to `main`, delete branches or change repository settings.

## Product principles

Changes should respect these. [AGENTS.md](AGENTS.md#product-principles) has the full list.

- Local files stay authoritative; Archivist never silently changes them.
- Inspection before automation, read-only before mutation, and a person's approval before anything with consequences.
- Complexity has to pay rent, and developer experience matters as much as user experience.

## What to run

PRs to main get portable Ubuntu checks. Run focused tests and `npm run check:fast` locally. For C++, QML, CMake or editor bundle changes follow the full pre-PR check above after focused tests pass. Record actual systems and missing evidence. Ask a maintainer in the PR for **Actions → CI → Run workflow** on the reviewed branch when cross-platform validation is needed. Documentation alone needs no desktop build.

The workflow is itself a product experiment. Let assistants handle repetitive coordination while people direct the change, judge interaction quality and verify the result. Leave a concrete example of friction on the issue so the next contributor can improve the process.
