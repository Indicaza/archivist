#pragma once

#include <QString>

#include <functional>

// The lab_* AI tools: Archivist's own agents designing, running and reading
// Intelligence Lab experiments, through the same engine as the panel and the
// archivist-lab command line (LAB.md, "For agents inside Archivist").
//
//   lab_overview   what can vary, the datasets, saved experiments, recent runs
//   lab_check      validate and plan a definition: issues, trials, estimate
//   lab_start      start a run (scripted models only, default limits or lower)
//   lab_status     a run's progress (and when to check again), then its verdicts
//   lab_trial      one trial: question, answer, sources, each check and why
//   lab_cancel     stop a run this conversation started
//   lab_propose    the follow-up experiment a finished run suggests
//
// Offered only when the conversation's Agent holds lab.experiment ("Run
// experiments", off by default). What stays with a person: paid models and
// any limit above the defaults. lab_start refuses both, and the gateway
// refuses paid requests anyway because an agent's run carries no spending
// authorization.
namespace LabTools
{
// Starts the runner for a queued run (the app spawns archivist-lab
// detached). Returns false with `error` when it can't.
using Launcher = std::function<bool(const QString &labRoot, const QString &runId, QString *error)>;

// Call once, before the AI runtime starts. `labRoot` empty: Records::defaultRoot().
void registerLabTools(Launcher launcher, const QString &labRoot = {});
// What registerLabTools installed, for other callers that start runs (the
// Toolbox's evaluations): one way to launch a run. Empty before it's called.
[[nodiscard]] Launcher launcher();
[[nodiscard]] QString labRoot();
}
