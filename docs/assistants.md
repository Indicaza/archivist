# Explore the repository with AI

An assistant that can read the repository can explain it. Start with the [README](../README.md). If the assistant can't open links, share the relevant files as text. No local build, special instruction format or access to a previous conversation is required.

## Follow a question

| Ask | Where to look |
| --- | --- |
| Why keep project knowledge outside the model? | [Vision](VISION.md) and [architecture decisions](decisions/README.md) |
| What can I use today? | [Features and limits](FEATURES.md), then the linked source and tests |
| How does a file become evidence in a reply? | [Trace a request](ARCHITECTURE.md#tracing-a-request) from the conversation to retrieval and context |
| What can the assistant change without approval? | [Tool proposals and transactions](../frontend/src/Core/Domains/AI/AI_TOOLS.md#edit-proposals-and-transactions) |
| What are we trying to make easier next? | [Roadmap](ROADMAP.md) and [open issues](https://github.com/Indicaza/archivist/issues) |

Ask for a concrete example and links to the files behind the answer. A test describes an expectation. A passing run provides evidence for a particular revision and platform. A proposal describes a choice still under discussion.

## When you want to contribute

Ask the assistant to check [GitHub Issues](https://github.com/Indicaza/archivist/issues) for work related to the question you explored. A useful recommendation includes the issue number, current assignee, dependencies, related pull requests and how to verify the change. A repository snapshot alone cannot confirm availability.

The assignee on the issue records who owns the work. Follow the [issue workflow](project.md) once you choose. Anyone making changes should read [Contributing](../CONTRIBUTING.md) and [AGENTS.md](../AGENTS.md).

## Start a working session

Open the checkout at its root, or connect the repository and select the branch you intend to read. Try this prompt.

> Read README.md and AGENTS.md. Explain what works today. Find one valuable issue that won't conflict with ongoing work. Check its owner, blockers, branches and PRs. Show me the acceptance test and wait for my choice. Once authorized, claim it for my signed-in account, prepare an isolated worktree and help me implement and verify it.

### Choose your assistant

- **Codex** — open the repository folder in the app or run `codex` there. Start a new session after checkout. Check that [AGENTS.md](../AGENTS.md) is loaded and look for `archivist-onboarding` in the skills list. See the [instruction guide](https://developers.openai.com/codex/guides/agents-md/) and [skill discovery](https://developers.openai.com/codex/skills/).
- **Claude Code** — run `claude` from the same folder. Check `/memory` for [CLAUDE.md](../CLAUDE.md) and its AGENTS.md import. Ask Claude to open the skill file below explicitly. See [memory and imports](https://code.claude.com/docs/en/memory).
- **Archivist** — open the checkout as a Library in a disposable profile. Give the selected Agent Library read access, ask for the skill by name and check the offered skills. The [registry](../frontend/src/Core/Domains/Skills/SKILLS.md) treats Library skills as untrusted. Ask it to read the root instructions explicitly. Use a developer terminal for GitHub and Git operations that the Agent cannot perform.
- **Other assistants** — grant read access to this checkout or connect the GitHub repository. Supply the root instructions explicitly if automatic discovery is absent. A read-only connection can plan work. Perform writes through GitHub or a trusted local terminal.

For every client, ask it to identify the [onboarding skill](../.agents/skills/archivist-onboarding/SKILL.md), trace [chat](ARCHITECTURE.md#chat) into source and name the active milestone. If a skill picker is empty, opening the Markdown file directly works. No copying between clients is needed.

### Connect GitHub once

For a local terminal, use `gh auth login --hostname github.com --web` if necessary. Verify `gh auth status` and `gh api user --jq .login` in the same environment the assistant uses. With a hosted connector, authorize the repository in the client and check the connected login separately. Local CLI credentials do not transfer to a cloud session.

Issues and PRs work without private board access. For priority and effort, ask the project owner for read access to [project 2](https://github.com/users/Indicaza/projects/2). For CLI OAuth accounts add `gh auth refresh -h github.com -s read:project` if missing. Only board editors doing reconciliation need write access and the `project` scope. Verify with `gh project view 2 --owner Indicaza`. Issue assignment also needs repository permission. Keep credentials outside the checkout and chat.

### Optional GitHub MCP

Use an existing connector or CLI when available. For clients supporting the [GitHub MCP server](https://github.com/github/github-mcp-server) and browser authorization, choose one local configuration.

- [Codex MCP](https://developers.openai.com/codex/mcp/) — `codex mcp add github --url https://api.githubcopilot.com/mcp/`, then `codex mcp login github` and `codex mcp list`.
- [Claude MCP](https://code.claude.com/docs/en/mcp) — `claude mcp add --scope local --transport http github https://api.githubcopilot.com/mcp/`, then open `/mcp` and authenticate.
- [Archivist MCP](../frontend/src/Core/Domains/Mcp/MCP.md) uses a local stdio command in the profile's `mcp-servers.json`. Use the linked configuration example with a trusted executable and an explicit tool allowlist. The HTTP URL above cannot run as a local command. Use the CLI route for GitHub unless a compatible server has been verified.
- Other clients can use their HTTP server settings with the same GitHub endpoint if supported. Confirm that repository read tools can retrieve the chosen issue by number. Check Projects separately. If OAuth or required tools are unavailable, return to the CLI route.

### Check before writing

Run `npm run onboard` and `npm run backlog`, inspect `npm run issue -- N` for a current issue and preview `npm run issue:claim -- N --dry-run`. Compare the login, issue and path with GitHub. A preview never proves write access. Follow [claim through review](project.md#pick-and-claim) to start, run the focused check, link the PR and leave acceptance to a person. If handing off, push reviewed commits to the issue branch and record next steps on the issue.

The Windows verification pass checked Codex and Claude CLI help, local GitHub reads, board metadata and a claim preview. Client authentication, automatic skill selection and live MCP connections remain environment-specific checks. No client needs a privileged Actions credential.
