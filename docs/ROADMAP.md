# Roadmap

**M2 is active.** Pick work from [GitHub Issues](https://github.com/Indicaza/archivist/issues) using the [project guide](project.md). These milestones define outcomes. Use the [inventory](FEATURES.md) to check existing work before proposing changes. Update this page when an outcome changes or is accepted.

| Milestone | Evidence for moving on |
| --- | --- |
| M1 · Native architecture and contributor foundation — historical | The native application replaced the Node backend. Core boundaries, migrations, domain tests and development scripts are in place. See the [retirement record](legacy-backend.md) and [remaining debt](tech-debt.md). This does not certify releases or every desktop. |
| M2 · Daily usability and collaborative development | A newcomer can build, find unblocked work, claim it and submit evidence with minimal board administration. A returning user can start an ordinary conversation, see and remove sources, organize chats without losing work and complete routine file operations reliably. Agree on the [relationship contract](decisions/0005-chat-scope.md) before broad UI or schema changes. |
| M3 · Build Archivist inside Archivist | Repeat the internal workflow below with a second contributor. Account for every external intervention. |
| M4 · Intelligence quality and agent reliability | Compare context compilation, embedding and reranking strategies on versioned tasks. Measure retrieval accuracy, evidence freshness, memory corrections, leakage across scopes, context use and cost per accepted result. Exercise delegation with explicit sharing, cancellation, failure and review. |
| M5 · Private alpha | After sustained internal use, validate installation on clean machines, recovery, compatibility, diagnostics, documentation, feedback and release procedures. Planning target of roughly twenty people including professional developers. |
| M6 · Extension ecosystem | An independent developer can discover capabilities, build a reference integration from SDK docs, inspect permissions and install, update and remove it safely. |

## M3 acceptance rehearsal

1. In a disposable environment, discover an available issue, read its dependencies and agree on a plan. Create an isolated worktree and record its base revision.
2. Delegate a bounded portion with explicit access and a budget. Edit files, inspect the diff, run focused tests, diagnose a failure and rerun. Ask a second reviewer to check the result against acceptance criteria.
3. Build that exact revision through Forge. Launch the candidate under a disposable profile and validate the interaction by hand. Keep the stable installation recoverable.
4. Prepare a PR with evidence and preserve the decisions and handoff in the repository or issue. Leave merge and acceptance to a person.
5. For each step record the tool, expected and observed result, external IDE, AI client or manual intervention needed and why. Turn repeatable gaps into linked issues. Never publish private transcripts or profile data.

Model management, infrastructure, creative production, business applications and a marketplace remain [strategic possibilities](VISION.md). Sequencing may change with evidence.
