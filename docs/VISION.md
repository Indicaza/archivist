# Vision

Archivist is a local-first AI workspace for people who build things. The test is whether someone who sets a project aside for weeks can return, inspect the evidence behind earlier decisions and keep working, even with a different model.

Our first demanding customer is our own team. We want to take an issue through planning, editing, review, a candidate build and hands-on acceptance inside Archivist. [Milestones](ROADMAP.md) describe the outcomes. [Features](FEATURES.md) describes what exists.

## One entry point, different depths

A conversation should be useful before someone knows what a Library is. A person asking about a photograph should see which image will go to which service and how to remove it. A writer returning to a novel needs to distinguish canon from a brainstorm. A researcher needs citations that still open the original document. A developer wants a diff, a test result and a way to recover. A studio artist needs to inspect an asset between production steps. An enthusiast might run those steps across several GPUs at home.

Introduce choices when they matter. Keep the common action visible, keyboard accessible and reversible where possible. Let experts inspect the underlying configuration. Consistent typography, deliberate spacing, purpose-built icons and motion that explains a state change all help someone understand what just happened.

## Principles that constrain design

- **Ownership.** Files remain usable independently. Keep local work available without a cloud account or subscription. Make remote transfers visible. Let people inspect, export and correct durable knowledge.
- **Continuity.** Keep conversation history and evidence independent of a provider's temporary context. Measure retrieval by whether it improves a real task. Track corrections, latency, failures, cost and human acceptance alongside completion.
- **Authority.** A button and a conversational request should use the same operation and permission checks. Showing a folder, reading one document and modifying a project are separate decisions. Keep proposals inspectable. A person decides which risks and results are acceptable.
- **Extensibility.** Prefer operations with explicit inputs, dependency versions, limits, provenance and recoverable failures. A procedure can compose those operations without acquiring extra rights.

## Ownership and distribution goals

We intend a genuinely useful free core for conversation, writing, research, personal knowledge, local inference, basic agent customization and community extensions. Explore perpetual licenses for advanced professional production, automation, orchestration, experiments and infrastructure management. Preserve access to purchased capabilities under the applicable terms. Running intelligence on hardware someone owns should not require a recurring subscription.

A future marketplace could distribute free and paid plugins, tools, skills, agents, swarms, workflows, knowledge systems, layouts, model configurations, infrastructure templates and entire environments. Keep packages portable, version dependencies, disclose licenses and make permissions reviewable on install and update. These are design goals. No prices, SDK contract or new software license are implied.

## Longer horizons

**Personal infrastructure.** A model registry could connect Hugging Face and other repositories, track weights, versions, fine-tunes, compatible LoRA adapters, quantization, hardware requirements and licenses. Compare candidates on real tasks and assign models per task or agent within cost limits. A visual editor and conversation could produce the same exportable declarative plan. Manage centrally while executing locally, on home servers, with shared or managed inference, or on rented GPUs and cloud agents under user-owned accounts. Support deployment, scaling, monitoring, estimates, hard spending limits, shutdown and migration between providers. Add Kubernetes only where the operational need warrants it.

**Creative production.** Scriptorium could connect worldbuilding, character and lore libraries, narrative simulation, research and continuity review. Explore reference-driven image generation, layered regional editing and ComfyUI. A native 3D viewport could inspect generated geometry, materials, PBR and animation alongside procedural asset pipelines for Unreal Engine, Blender and Maya. Storyboards could connect speech, sound, music, MIDI, external DAWs and video generation.

**Professional work.** Documents, spreadsheets, presentations, email and calendars would need scoped connectors with explicit review before sharing. Software development offers an early proving ground for the same pattern.

**Repository onboarding as a product.** Given an arbitrary repository, discover its instructions and existing commands first. Show a proposed documentation and backlog plan, then use approved GitHub operations to organize issues and visualize work. Isolate delegated edits in worktrees, retain verification evidence and bring the PR and knowledge changes back for human acceptance. Start by consuming this repository's [procedures](project.md) and skill files as examples. Native adapters should validate inputs and return structured results. Reading an unfamiliar repository must never imply permission to run its scripts, publish tickets or grant an agent access.
