#pragma once

#include <QDateTime>
#include <QString>
#include <QVariantMap>

class CoreDatabase;

// The Quartermaster (IMPROVEMENT.md): reads Archivist's own execution
// records (chat tool calls, delegated tasks' tool calls, skill offers) and
// reports capability health with the evidence behind each finding. Rules
// only; no model is asked. Nothing is removed or changed: findings are for a
// person or an agent to act on, through an improvement request.
namespace Quartermaster
{
struct Options
{
    int days = 30;         // the window read
    int minimumCalls = 5;  // fewer calls than this is too little to judge a tool
    int minimumRuns = 20;  // rules about absence (unused tools) need this many replies
    QDateTime now;         // default: the current time
};

// -> {window {days, since}, coverage {chatRuns, taskRuns, calls, skillOffers},
//     findings [{kind, subject, severity, title, detail, evidence, fingerprint}],
//     insufficient [{rule, reason}]}
// Reads only.
[[nodiscard]] QVariantMap analyze(CoreDatabase &database, const Options &options = {});

// analyze() and store each finding (ImprovementStore::upsertFinding); the
// report's findings then carry their ids and statuses.
QVariantMap review(CoreDatabase &database, const Options &options = {});
}
