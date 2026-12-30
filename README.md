# Archivist

Archivist is a local-first AI workspace for your desktop. It keeps conversations, project files, search and development tools together so you can return to a project weeks later and pick up where you left off.

**Pre-alpha · Build from source.** We're working on everyday chat, clearer control over which files a conversation can use, and more reliable tools. Our next goal is to [develop Archivist inside Archivist](docs/ROADMAP.md), from choosing an issue to testing a new build.

<p align="center">
  <img src="./assets/Mnemosyne.png" alt="Mnemosyne, the memory of Archivist" width="560">
</p>

## What it looks like today

Imagine reopening a repository and wondering why the team chose SQLite. Open the folder as a *Library*, search the design notes, then ask a connected model to explain the decision. Follow the citations back to the original files. Keep the conversation beside your editor and terminal while you test a change. If the AI proposes a file edit, review it before approving it.

Keyword search works offline. Chat needs a configured provider, which can be a compatible local server. The provider receives your request and selected context. Remote embeddings can also send indexed text.

[Agent Studio](docs/images/studio-workbench.png) and multi-agent workflows are experimental. The [feature inventory](docs/FEATURES.md) shows what exists, where it lives and what still needs testing.

## Explore with AI

Give any assistant read access to this repository and ask a question. No build or special integration is required.

> Read README.md and AGENTS.md. What problem is Archivist trying to solve? Walk me through one real example, show me where it lives in the code, and explain what's still planned.

Ask how a chat gets evidence from a file, what stays on your machine, or why a proposed edit needs approval. The [vision](docs/VISION.md), [architecture](docs/ARCHITECTURE.md) and [documentation index](docs/README.md) cover the same ground.

## Contribute

We use [GitHub Issues](https://github.com/Indicaza/archivist/issues) to define and assign work. The issue’s assignee owns the next step. Start with [ready issues without an assignee](https://github.com/Indicaza/archivist/issues?q=is%3Aissue%20is%3Aopen%20label%3Aready%20no%3Aassignee). Check dependencies and open pull requests before choosing one.

Ask your assistant to find an issue related to what you explored, or choose one yourself. Assign yourself on GitHub before starting. If you lack permission, comment on the issue to request assignment. The [team workflow](docs/project.md) explains how to coordinate changes, review a PR and hand off work. The [Kanban board](https://github.com/users/Indicaza/projects/2/views/2) is an optional overview for members with access.

See [Contributing](CONTRIBUTING.md) for review expectations. Run `npm run check:fast` before a PR and use [focused native tests](docs/development.md#check-your-work) with `npm run test:native` for native changes.

## Run Archivist

Clone the repository and follow the [setup guide for your OS](docs/development.md#quick-start). You'll need Node 24, a C++20 toolchain, Qt 6, CMake, Ninja and SQLite with FTS5.

```sh
git clone https://github.com/Indicaza/archivist.git
cd archivist
npm ci
npm run doctor
```

Resolve any missing prerequisites, then use `npm run dev` to build and launch. For testing, [use a disposable profile](docs/development.md#isolated-profiles) and sample files. [Troubleshooting](docs/development.md#troubleshooting)

## Where it runs

| Platform | Previous verification |
| --- | --- |
| macOS (Apple silicon) | Desktop development and tests. Intel verification pending |
| Windows 11 x64 | Desktop build, native tests and smoke check |
| Ubuntu 24.04 x64 | Tests and smoke under Xvfb. Physical desktop verification pending |

## Learn more

[Platform evidence](docs/platforms.md) · [Explore the repository](docs/assistants.md) · [Engineering guide](docs/engineering/README.md) · [Agent instructions](AGENTS.md)
