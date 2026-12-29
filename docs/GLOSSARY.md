# Glossary

These names describe [existing implementations](FEATURES.md) unless marked as design vocabulary. Where names overlap, follow the domain type and operation involved.

## Work and identity

- **Chat** — a persistent conversation with messages and agent associations. A Library ID is optional in storage.
- **Project** — the product term for related work. **Collection** is the existing grouping of Libraries, chats, agents and layout. The [proposed relationship model](decisions/0005-chat-scope.md) may change how they map. GitHub Projects tracks development separately.
- **Library** — a cataloged folder. An opened Git worktree has its own Library. **Execution scope** defines the resources and operations permitted for a particular run.
- **Profile** — local data, settings and secrets. **Hat** describes how a person works within a profile. **Agent** describes the AI, including its role, personality, instructions, model, tools, memory settings and policy.

## Workspace

- **Workspace** — the working environment. In docking code it specifically means the split tree of anchors across windows. Shell side and bottom panels surround the docking area.
- **Resource** — domain-owned state such as a text buffer, chat or terminal. A **view** presents a resource. Several views can share it.
- **Anchor** — a dockable group of views, optionally named, locked or bound to a worktree. A **shelf** is its switchable mode with a picker. A **surface** is a window holding a split tree.
- **Magnet** — a tab or whole anchor dragged to a previewed drop target. **Gravity Well** — a place to pin resources and minimize running views.
- **Workbench** — the QML environment hosting these interactions. See the [workspace guide](../frontend/src/Core/Domains/Workspace/README.md).

## Intelligence and execution

- **Context Compiler** — a strategy for selecting instructions, conversation and permitted evidence for one request. **Memory** holds scoped, correctable records beyond one turn.
- **Living Wiki** — per-Library knowledge pages with claims tied to source passages. A **Librarian** monitors changes and proposes updates for review.
- **Swarm** — cooperating agents designed in Studio. A **harness** declares members, connections, objective and limits. A **task** is a durable unit of delegated work with its own events and result.
- **Dexterity** — the development effort spanning tool discovery, permissions, execution, procedures and improvement. An **application action** describes an operation and its preconditions. A **tool** exposes an operation to an agent. A **skill** teaches a procedure using available capabilities. An **MCP integration** connects tools through the Model Context Protocol.
- **Quartermaster** — analyzes execution records for recurring problems. **Toolsmith** prepares and evaluates candidate skills for human promotion.
- **Observatory** — local build timings, runtime events, baselines and diagnostics. **UI Lab** runs scripted desktop interactions. **Intelligence Lab** compares experiments on a dataset using recorded metrics and evaluators.
- **Forge** — separate development application and CLI managing builds, verification, promotion and recovery. Experimental and Preview installations use private profiles. Stable normally uses the system profile.

## Design vocabulary and unresolved names

- **Department** appears in orchestration plans for grouping agents. Use harness members and connections for current execution contracts.
- **Plugin** and **Integration Pack** are prospective packaging terms for extensions and bundled integrations. No general public SDK or package contract is implied.
- **Orbit** and **Peek** appear as future interactions in [Theme](../frontend/qml/App/Theme/Theme.qml). Treat their behaviour as undecided.
- **Hermes** has no established definition in the inspected tree. Ask for a source or proposal before using it as a subsystem name.
