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
                                  evaluation recorded on the request
                                             │ a person promotes
                                             ▼
                      the person's skill, or files for a pull request
```

## Modules

| File | Owns |
| --- | --- |
| `improvement_store.{h,cpp}` | `capability_findings` and `capability_requests` (migration 41): upserts, deduplication, status changes |
| `quartermaster.{h,cpp}` | deterministic health rules over `ai_tool_executions`, `ai_runs` and `agent_task_tool_calls` |
| `toolsmith.{h,cpp}` | candidate skills for approved requests, the Lab experiment that judges one, recording the result, promotion |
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
models only. The Lab copies the candidate into the run and lists it as the
`candidate` source (untrusted, searched last, only when assigned). After the
run, `Toolsmith::recordEvaluation` checks the run evaluated exactly this
candidate (name and content hash) and records the verdict, the gates and
the metrics on the request.

`Toolsmith::promote` is a person's step and no AI tool offers it. It needs an
evaluated request whose mandatory gates passed and a candidate whose hash
still matches. A new skill, or an improvement of the person's own skill,
becomes the person's skill. An improved built-in skill is exported as files
for a pull request: built-in skills are trusted code.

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
deduplication, and Scenario F end to end (finding → request → approval →
candidate → Lab run with a scripted model → evaluation → promotion by a
person), plus the export path for a built-in skill.
