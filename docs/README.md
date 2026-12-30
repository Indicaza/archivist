# Archivist documentation

Start with the [product introduction](../README.md), then choose a path.

| I'm here to… | Read in order |
| --- | --- |
| Understand the project | [Vision](VISION.md) → [What works today](FEATURES.md) → [Where we’re going](ROADMAP.md) |
| Make my first change | [GitHub Issues](https://github.com/Indicaza/archivist/issues) → [Team workflow](project.md) → [Contributing](../CONTRIBUTING.md) → [Setup by OS](development.md#quick-start) |
| Change an existing feature | [Inventory](FEATURES.md) → [Domain map](development.md#where-to-make-a-change) → [Engineering standards](engineering/README.md) → [Verification platforms](platforms.md) |
| Explore with AI | [Questions to ask](assistants.md) → [Trace a request](ARCHITECTURE.md#tracing-a-request) → [Guidance for making changes](../AGENTS.md) |
| Design an interaction | [Glossary](GLOSSARY.md) → [Workspace behaviour](workspace-behaviour.md) → [Standards](engineering/README.md) → [Observatory and UI Lab](../scripts/observatory/README.md) |
| Change a boundary | [Architecture and domain guides](ARCHITECTURE.md) → [Decisions](decisions/README.md) → [Known debt](tech-debt.md) |
| Explore extensions | [Vision](VISION.md) → [Skills](../frontend/src/Core/Domains/Skills/SKILLS.md) → [MCP](../frontend/src/Core/Domains/Mcp/MCP.md) → [Agent authoring](../agents/README.md). These examples do not promise a stable plugin SDK. |
| Validate an installation | [Forge walkthrough](../forge/GUIDE.md) → [Isolation and recovery](../forge/FORGE.md) |

## What to trust and update

- [Vision](VISION.md) explains direction. [Roadmap](ROADMAP.md) records milestone outcomes. Label exploratory proposals explicitly and keep research evidence with its experiment.
- Reproduce current behaviour in an isolated profile. Check the exact source and tests. Reflect material changes in [Features](FEATURES.md) and the owning domain guide. Update [development commands](development.md) with script changes and record significant design choices in [decisions](decisions/README.md).
- [Issues](https://github.com/Indicaza/archivist/issues) own assignments and acceptance criteria. Use the [private board](https://github.com/users/Indicaza/projects/2) and [PRs](https://github.com/Indicaza/archivist/pulls) for active work. Git history and merged PRs establish what landed. Avoid copying a live queue into Markdown.
- For historical context consult [backend retirement](legacy-backend.md), [test mapping](legacy-test-map.md), [workspace retirement](legacy-workspace.md), [intelligence and memory](sprints/intelligence-memory.md), [Dexterity](sprints/agent-dexterity.md) and [Forge](sprints/forge.md). Past plans and measurements describe their own revisions.
