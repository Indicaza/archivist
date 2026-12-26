#pragma once

// The capability maintenance AI tools (IMPROVEMENT.md):
//
//   capability_request         any Agent: ask for a new or better skill, tool
//                              or integration; the request carries this
//                              run's own failed calls as evidence
//   quartermaster_review       capabilities.develop: capability health from
//                              Archivist's execution records
//   toolsmith_skill_candidate  capabilities.develop: write the candidate skill
//                              for a request a person approved (inactive)
//
// Approving a request and promoting a candidate are a person's steps; no
// tool does either. Registered through AITools::registerToolFamily, as the
// AI domain doesn't include this one.
namespace ImprovementTools
{
// Call once, before the AI runtime starts. Repeated calls are no-ops.
void registerImprovementTools();
}
