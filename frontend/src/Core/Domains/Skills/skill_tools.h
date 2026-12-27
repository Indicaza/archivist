#pragma once

// The skills AI tool family and the runtime's skill selection hook. See
// SKILLS.md.
//
//   skills_load   a skill's instructions and the files it holds
//   skills_read   one file of a skill (references, examples), as text
//
// Only skills this run was offered can be opened (AITools::Context::skills,
// checked against the version offered). Nothing a skill says is run.
namespace SkillTools
{
// Registers the family and installs AITools::SkillHooks. Call once, before
// the AI runtime starts. Repeated calls are no-ops.
void registerSkillTools();
}
