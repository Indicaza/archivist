# Skills

Skills are reusable procedures for kinds of work ("diagnose a build failure",
"review a diff", "organise research notes"), stored as
[Agent Skills](https://agentskills.io/specification) packages: a folder with a
`SKILL.md` (YAML front matter, then Markdown) and optional `scripts/`,
`references/` and `assets/`. A skill teaches an approach. It never grants a
permission, never runs on its own, and never changes what an Agent may touch.

| File | Owns |
| --- | --- |
| `skill_package.{h,cpp}` | Parsing and validating one package; its hash (the version a run pins); reading one of its files safely |
| `skill_registry.{h,cpp}` | Sources, trust, discovery cache, an Agent's `skills` setting, deterministic selection, framing, import, export, saving the person's own skills |
| `skill_tools.{h,cpp}` | The `skills` AI tool family (`skills_load`, `skills_read`) and the selection hook the AI runtime calls |
| `builtin/<name>/SKILL.md` | The built-in skills, compiled in as `:/archivist/skills` |

## Sources and trust

| Source | Where | Trusted | Listed when |
| --- | --- | --- | --- |
| built-in | `:/archivist/skills` | yes | it matches the message, is assigned, or is asked for |
| user | `<profile data>/skills/<name>` | yes | same |
| imported | the user folder with an `.archivist-skill.json` provenance note | no | assigned to the Agent or asked for by name |
| library | `<Library>/.agents/skills`, `<Library>/.archivist/skills` | no | as imported, and only for an Agent with `library.read` |
| candidate | `ARCHIVIST_SKILL_CANDIDATES` (a Lab run's copy of a Toolsmith candidate) | no | assigned or asked for by name; searched last, so it never shadows another skill |

Earlier sources win on names: a Library can't shadow a built-in skill or the
person's own. A Library's skills folder counts only when its real path is
inside the Library, and an untrusted skill whose folder or `SKILL.md` is a
link (or that holds a link) is invalid, so a Library's skill can't show
another Library's or the home folder's files. A Lab run copies a candidate's
regular files only. `allowed-tools` in a skill's front matter is recorded
and shown, never used: no skill changes the toolset or a permission. Untrusted text reaches the model inside a frame that says
where it came from and that it grants nothing (`framedInstructions`).

## How a run chooses skills

Once per turn, with no model call (`SkillRegistry::select`):

1. The Agent's setting (`agents.skills_config`, part of its definition and
   versions): `mode` auto | assigned | off, `assigned` names, `pinned`
   name → hash.
2. Invalid packages, untrusted ones nobody chose, Library skills without
   `library.read`, and pinned skills whose files changed are withheld, each
   with a reason.
3. "/name" or "use the name skill" loads that skill's instructions into the
   turn (within the profile's character budget).
4. Assigned skills are listed next; in auto mode others are listed only when
   their name and description match the message (3 points, a name word
   counting twice), so a greeting lists none. The model profile caps the list
   (compact 4, standard 8, frontier 16).
5. Listed skills appear in a `<skills>` block after the runtime's own rules;
   `skills_load` and `skills_read` are offered only when something is listed.
   The run records `skills.resolved` with every choice and reason.

`skills_load` opens only a skill this run listed, at the version it listed
(`AITools::Context::skills`); a skill changed mid-run is refused, not
silently swapped. `skills_read` reads one file inside the package as text
(no `..`, no links). Neither runs a script: a skill that needs a command
goes through `run_command` and its permission like anything else.

## Adding a built-in skill

1. Make `builtin/<name>/SKILL.md` with `name` matching the folder and a
   `description` that says what it does and when to use it (this is what
   selection matches against).
2. Keep the body short (under 500 lines, ideally under 60): steps, the tools
   to use by name, and what to report. Put long material in `references/`.
3. `core-skills-test` checks every built-in package is valid with no
   warnings; `validateCatalog` keeps tool names in tool guidance honest.
