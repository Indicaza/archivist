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
