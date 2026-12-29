# Working with an assistant

> Read AGENTS.md. Explain Archivist, what works today and the active milestone. Run npm run onboard and offer one available issue with a test plan. Wait for my choice before claiming work.

Open the repository root. The seven [skill folders](../.agents/skills) cover onboarding, triage, planning, implementation, verification, review and handoff. They are instructions, never permission to run commands. No assistant, paid inference or plugin is required for the [manual route](project.md).

- **Codex** — start at the root. Look for `archivist-onboarding` in the skill picker. If absent, explicitly open [.agents/skills/archivist-onboarding/SKILL.md](../.agents/skills/archivist-onboarding/SKILL.md). A running session may have loaded its catalog before checkout.
- **Claude Code** — [CLAUDE.md](../CLAUDE.md) imports the canonical instructions. Check loaded memory and explicitly reference the same SKILL.md. Do not assume Claude indexes this directory.
- **Archivist** — open the checkout as a Library, allow library.read only as appropriate, ask for the skill by name or assign it to the Agent. Inspect the listed skills. Both .agents/skills and .archivist/skills are searched by the [registry](../frontend/src/Core/Domains/Skills/SKILLS.md). Library skills are untrusted and symlinks are rejected. Use one copy.
- **Other clients** — paste the prompt and point the client at a specific skill file. If it lacks shell access, run the commands yourself and share sanitized results.

Repository checks validate package structure and references. Client discovery depends on version, trust and session settings. Verify by asking the client to identify the loaded file and first action. Never grant broader credentials to make discovery work.
