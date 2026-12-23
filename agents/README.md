# Agents as files

Human-editable definitions for Archivist's Agents: who they are, and how they are wired together. The design is in [AGENT_FOUNDATION.md](../frontend/src/Core/Domains/Orchestration/AGENT_FOUNDATION.md).

```text
agents/
  personalities/   who an Agent is: one Markdown file per personality
  harnesses/       how Agents work together: one JSON file per organisation
```

## Where to make common changes

| I want to… | Change |
| --- | --- |
| change how an Agent talks or thinks | its file in `personalities/`, and raise `version` |
| change which model an Agent uses | the member's `engine` in the harness (the Agent keeps its identity and history) |
| let an Agent read a folder | add a scope under `libraries`, list it in the member's `memory.libraries`, give it `library.read` |
| let one Agent hand work to another | a `delegates` connection, and `tasks.delegate` on the delegator |
| make results checked before they count | a `reviews` connection from the reviewer to the member |
| cap spending | `limits.budgetMicros` for the run, `budgetMicros` per member (micro-USD; required for paid engines) |
| add a tool tasks can use | `frontend/src/Core/Domains/Orchestration/task_executor.cpp` (grants) and the tool's family in `frontend/src/Core/Domains/AI/` |
| change the rules every task follows | `frontend/src/Core/Domains/Orchestration/task_prompt.cpp` |

## Personalities

```markdown
---
id: worker            same as the file name
version: 1            raise it whenever you change the text
title: Worker         optional
role: Researcher      optional: the Agent's job title
summary: ...          optional: the Agent's mission
---
Plain words about who this Agent is and how it works.
```

Only personality and role go here. Permissions, budgets, tools and memory are refused in the header: they belong to the harness, so editing a personality can never widen what an Agent may do.

A harness can lock a personality to `{ "id": "worker", "version": 1, "sha256": "…" }`. If the file changes without a new version, launching refuses it. `archivist-harness validate` prints each file's hash.

## Harnesses

[`harnesses/three-agent-review.json`](harnesses/three-agent-review.json) is a complete example: a lead delegates to a worker that may read the workspace, a reviewer checks the worker's evidence, and the lead answers from the reviewed result. The format is documented field by field in [`harness_spec.h`](../frontend/src/Core/Domains/Orchestration/harness_spec.h). Unknown keys are refused, so a typo is an error, not a silent no-op.

What the runtime enforces, whatever the prompts say:

- a member delegates only along its `delegates` connections, and never gains a permission its delegator lacks: a task gets its Agent version's policy ∩ its member's `permissions` ∩ its parent's;
- a task reads only the Library bound to a scope in its member's `memory`;
- a reviewed member's result waits for its reviewer, who re-reads the cited sources itself and can send it back up to `maxRounds` times; a review that can't happen rejects the result;
- budgets, attempts and `maxTasks` are hard limits, and reviews count against `maxTasks`; no member, objective or review may have more budget than `limits.budgetMicros`;
- a paid engine needs `models.paid`, a member budget and a run budget (a member that may use paid models also pays for its reviews and delegates), checked at launch and again before every request;
- graphs can nest up to 4 levels; members nobody reaches, `informs` connections and deeper graphs are refused at validation.

A member's Agent is built the first time the harness runs and reused after that, so its identity survives model and personality changes. If someone edits that Agent in the Agent editor, the next run stops with `PERSONALITY_DIVERGED` rather than overwrite the edit. Keep the edit by binding the member to that Agent with `agentId`, or go back to the file by launching with `replaceEditorChanges` (a `HarnessRuns::LaunchOptions` flag; there's no app control for it yet, and `archivist-harness` always starts from a fresh profile, so it never hits this).

## Try it

Validate a harness and its personalities:

```sh
npm run harness -- validate agents/harnesses/three-agent-review.json
```

Run it on a folder of notes with your own OpenAI connection, in a throwaway profile:

```sh
npm run harness -- run agents/harnesses/three-agent-review.json --library ~/some/notes --allow-paid --max-spend 0.50
```

The run prints each task's status as it changes, the full report as JSON (`--report <file>` also saves it) and what it cost at most.

**Connections.** A member's `engine` names a provider Archivist connects to (`openai` or `local`) and one of its models. Members of one harness can mix providers and models freely; nothing else changes. The tool uses the connections already set up in Archivist: the key from the environment, `.env` or the saved one, in the app's usual order. It keeps the key in memory, never writes it anywhere, and can't change what is saved. Only providers named in the harness are read. On macOS the system may ask whether `archivist-harness` may use the saved key: choose Allow.

**Money.** Paid requests need `--allow-paid` and `--max-spend <US dollars>`; without both, nothing is sent. The harness's own `limits.budgetMicros` must fit within `--max-spend`. Before each request the runtime reserves the most it could cost, and it won't send one that doesn't fit. A request that got lost after it was sent is charged its whole reservation. Prices come from [`model_prices.cpp`](../frontend/src/Core/Domains/Models/model_prices.cpp); a model without a known price is refused. If your OpenAI project uses regional processing, real costs are 10% higher than the list prices used here.

**Isolation.** The tool never writes to a real profile: it makes a temporary one, or uses `--profile <folder>` only if the folder is empty or one it marked before (a folder with `archivist.db` and no marker is refused). It claims only its own run's tasks and sends requests only to the providers the harness names.

### Acceptance

Checks that a real team of models finds a fact, proves it and gets it past review. Each run writes a fresh Library with a random launch date and a decoy, runs the example harness and checks the report against that fixture:

```sh
npm run harness:acceptance -- --allow-paid --max-spend 1.50
```

That is three runs on your OpenAI connection, each limited to a third of the amount. It prints PASS or FAIL per run with the time, tokens, highest possible cost and the report's path, and exits non-zero if any run failed. Without the two options it says what it would do and sends nothing. To try other models, add `--model gpt-6-luna` for every member or `--engine worker=openai:gpt-6-luna` for one.

`npm run harness:acceptance -- --scripted` runs the same procedure against a scripted server, with no key and no cost. CI runs it as a native test (`harness-acceptance-scripted`). It checks Archivist, not a model.

The deterministic tests of the runtime itself are `npm run test:native -- -R core-agent-harness`.
