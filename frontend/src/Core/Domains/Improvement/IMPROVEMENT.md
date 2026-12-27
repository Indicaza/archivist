# Improvement: Quartermaster and Toolsmith

Archivist watches how its own tools and skills perform and turns what it
finds into requests a person reviews. Nothing in this domain changes an
active tool, skill or permission by itself.

```text
recorded executions ──▶ Quartermaster ──▶ findings (evidence, severity)
                                             │ a person or an agent files
agent: capability_request ─────────────────▶ requests (deduplicated)
                                             │ a person approves
                                             ▼
                        Toolsmith ──▶ candidate skill (inactive, Lab folder)
                                             │ Lab experiment: without vs with
                                             ▼
          the Lab's records of the run ─▶ reconcile ─▶ evaluation on the request
                                             │ eligibility (core) ─▶ a person promotes
                                             ▼
                      the person's skill, or files for a pull request
```

## Modules

| File | Owns |
| --- | --- |
| `improvement_store.{h,cpp}` | `capability_findings` and `capability_requests` (migration 41): upserts, deduplication, status changes |
| `quartermaster.{h,cpp}` | deterministic health rules over `ai_tool_executions`, `ai_runs` and `agent_task_tool_calls` |
| `toolsmith.{h,cpp}` | candidate skills for approved requests, the Lab experiment that judges one, starting it, reading its result from the Lab's records, promotion eligibility, promotion |
| `improvement_tools.{h,cpp}` | the AI tools `capability_request`, `quartermaster_review`, `toolsmith_skill_candidate` |

The domain registers its AI tools through `AITools::registerToolFamily`; AI
never includes it.

## Quartermaster

`Quartermaster::analyze` reads the last `days` (30) of recorded executions
and applies fixed rules. Each finding has a kind, a subject (a tool, a skill,
`A>B` for a pair), a severity (`info`, `warning`, `problem`), a title, a
detail and evidence: counts, rates, durations and up to five example
executions. A rule that lacks data says so in `insufficient` instead of
guessing.

| Kind | Rule |
| --- | --- |
| `failing-tool` | at least 5 calls and 30% failed (a problem at 50%) |
| `invalid-arguments` | at least 3 calls refused as `invalid_input` |
| `slow-tool` | p95 above the tool's latency class (50 ms instant, 1 s fast) |
| `large-results` | p95 result over 16,000 characters |
| `model-difference` | a tool's success differs by 25 points between models |
| `repeated-calls` | the same idempotent call succeeded twice in one run, in 3 runs |
| `confused-tools` | tool A failed and tool B then succeeded in the same run, 3 times |
| `repeated-sequence` | the same three-tool sequence in at least 5 runs (a skill candidate) |
| `missing-capability` | `tools_find` activated nothing, twice for the same words |
| `skill-activation` | a skill listed at least 5 times and loaded under 20% |
| `skill-outcome` | a skill loaded at least 5 times and 30% of those runs failed |
| `unused-tool` | never called in at least 20 runs; never removed automatically |
| `overlapping-tools` | two tools of one family with descriptions 60% alike |

`Quartermaster::review` upserts findings by fingerprint: a dismissed finding
stays dismissed, a resolved one reopens if the rule fires again.

## Requests

A request has a kind (`new-skill`, `improve-skill`, `new-tool`,
`improve-tool`, `new-integration`), the outcome wanted, the limitation met,
alternatives tried, a suggestion, the benefit, and evidence. An agent files
one with `capability_request` (no permission: it only asks); the evidence is
the run's own failed calls, read from the executor's records rather than the
model's account. Requests with the same kind, subject and title words merge:
the evidence is combined and `occurrences` counts them.

Statuses: `open` → `approved` or `declined` (a person) → `candidate` →
`evaluated` → `promoted`; `withdrawn` any time before promotion.

## Toolsmith

For an approved skill request, `Toolsmith::proposeSkill` writes a candidate
`SKILL.md` under `<Lab folder>/skill-candidates/<request id>/<name>`. The
candidate's name must be new (`<skill>-v2` for an improvement), so it can't
shadow what it competes with. It is never in the person's skills.

`Toolsmith::experimentFor` writes a Lab experiment: the baseline assigns the
skill being replaced (or none), the variant `candidate` assigns the
candidate, everything else equal, `limits.maxSpendUsd: 0`, mock or local
models only. Its `skillCandidates` field is the request id. The Lab copies
the candidate into the run and records the name and content hash it loaded
(`run.json` `skillCandidates`), and lists it as the `candidate` source
(untrusted, searched last, only when assigned).

### From run to request (production path)

| Step | Who does it |
| --- | --- |
| finding → request | Quartermaster (`quartermaster_review`, Toolbox Review now), `capability_request`, Toolbox "Request" |
| approve | a person: Toolbox Approve (`ImprovementStore::decide`) |
| candidate | `toolsmith_skill_candidate` (`Toolsmith::proposeSkill`) |
| start the evaluation | Toolbox Evaluate (`Toolsmith::startEvaluation`, then the Lab's one launcher, `archivist-lab execute`); or an Agent's `lab_start` / `archivist-lab run` with the experiment `toolsmith_skill_candidate` returned |
| run | the Lab engine, in the runner's own process; resumable like every run |
| result → request | `Toolsmith::reconcile`, from the Lab's own records: the Toolbox runs it when it first loads (so a restart catches up), every 30 s, and every 3 s while an evaluation runs |
| decide | `Toolsmith::eligibility`, shown on the card |
| promote | a person: Toolbox Promote (`Toolsmith::promote`), which checks eligibility again |

`reconcile` finds a request's runs by `skillCandidates` (the request id) and
ties a run to the candidate by the name and hash the run loaded, never by
labels or notes. The newest run of the current candidate is its evaluation:
queued or running, then completed (status `evaluated`) or failed, cancelled,
stopped or interrupted (status stays `candidate`, Evaluate again). Every other
run, including all runs of an earlier candidate, is kept in
`evaluation.history` marked superseded and never validates the current one.
A revised candidate starts with no evaluation. Withdrawn, declined and
promoted requests aren't touched. It is idempotent: a repeated or late
notification changes nothing. No second scheduler and no copy of the
results: the run folder stays the record.

The evaluation records its identity: request id, run id, experiment id,
candidate name, hash and version, the baseline (the replaced skill or "no
skill"), dataset id, version, split and SHA-256, the engine, whether it was
scripted, and the comparison (verdict, summary, evidence class, coverage,
gates, improved, regressed).

### Promotion eligibility

`Toolsmith::eligibility` is the one decision; the Toolbox shows it and
`promote` enforces it. It fails closed.

Blockers (never overridable): no evaluation, or one still running; a run
that ended failed, cancelled, stopped or interrupted; Lab records missing;
a run that isn't this request's experiment; a run that didn't load this
candidate's exact hash; candidate files changed since; variants that don't
compare without and with the candidate; an incomplete comparison (missing,
failed or unevaluated trials); a missing mandatory gate (`reliability.leaks`,
`reliability.budgetViolations` must both be present: an empty gate list no
longer passes); an unevaluated or failed mandatory gate; a rejected verdict;
a withdrawn, declined or already promoted request.

Decisions (a person may accept them, explicitly): the Lab's verdict isn't
`better` (no clear difference, more efficient, trade-off, worse, not enough
evidence); the evidence is from scripted models only, which checks that the
skill loads and routes, not that it helps a real model. `promote` needs
`{accept: true}` for those, and records the Lab's verdict unchanged, the
evidence class, the run, the hash, the limits accepted and the person's note.

`Toolsmith::promote` is a person's step and no AI tool offers it. A new
skill, or an improvement of the person's own skill, becomes the person's
skill. An improved built-in skill is exported as files for a pull request:
built-in skills are trusted code. Nothing is promoted automatically.

New and improved **tools** are code. The path for those is a delegated task
with `code.worktree` on its own branch, reviewed and merged by a person;
Toolsmith does not compile or load code.

## Permissions

| Tool | Agent permission |
| --- | --- |
| `capability_request` | none |
| `quartermaster_review`, `toolsmith_skill_candidate` | `capabilities.develop` (Improve skills), off by default |

## Tests

`core-improvement-test`: the rules with evidence, executor evidence and
deduplication; Scenario F through the production path (finding → request →
approval → candidate → `startEvaluation` → the Lab engine → `reconcile` →
eligibility → promotion by a person accepting the scripted evidence's
limits → Agents offered the skill), with duplicate notifications and a
restart; the promotion matrix (`promotionNeedsACompleteValidComparison`:
complete, incomplete, missing trial, cancelled, interrupted, missing,
unevaluated and failed gates, wrong hash, unrelated candidate, variants that
don't use it, scripted and not better, another request's experiment,
duplicate completion, changed files, a revised candidate's history, a failed
run and its retry, withdrawal); and the export path for a built-in skill.
`toolbox-store-test`: Evaluate in the Toolbox, the result arriving through
the store's own timer, Promote refused until the limits are accepted.
