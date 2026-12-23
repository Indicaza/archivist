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

- a member delegates only along its `delegates` connections, and never gains a permission its delegator lacks;
- a task reads only the Library bound to a scope in its member's `memory`;
- a reviewed member's result waits for its reviewer, who can send it back up to `maxRounds` times;
- budgets, attempts and `maxTasks` are hard limits.

## Try it

Validate a harness and its personalities:

```sh
npm run harness -- validate agents/harnesses/three-agent-review.json
```

Run it against a folder with a local model server (Ollama by default, or `ARCHIVIST_LOCAL_AI_URL`), in a throwaway profile:

```sh
npm run harness -- run agents/harnesses/three-agent-review.json --library ~/some/notes
```

The model named in the harness (`llama3.2` in the example) must be pulled on that server. The run prints each task's status as it changes and the full report as JSON at the end. Paid providers are refused by this tool.

The automated version of this run, with a scripted model instead of a real one, is `npm run test:native -- -R core-agent-harness`.
