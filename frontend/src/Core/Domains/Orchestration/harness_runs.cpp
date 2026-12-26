#include "harness_runs.h"

#include "agent_tasks.h"
#include "harness_spec.h"
#include "task_executor.h"
#include "task_lifecycle.h"
#include "task_worktree_tools.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QDebug>
#include <QFileInfo>
#include <QStringList>

using namespace CoreValues;

namespace
{
[[noreturn]] void refuse(const QString &code, const QString &message)
{
    throw CoreError(message, {{QStringLiteral("code"), code}});
}

template<typename Work>
auto atomically(CoreDatabase &database, Work &&work) -> decltype(work())
{
    if (database.inTransaction()) {
        return work();
    }
    return database.transaction(std::forward<Work>(work));
}

QStringList strings(const QVariant &value)
{
    QStringList list;
    for (const QVariant &item : value.toList()) {
        list.append(item.toString());
    }
    return list;
}

QVariant nullIfEmpty(const QString &value)
{
    return value.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(value);
}

QVariantMap specOf(CoreDatabase &database, const QString &runId)
{
    const QString json =
        database.prepare(QStringLiteral("SELECT spec_json FROM agent_harness_runs WHERE id = ?")).bind(1, runId).scalar().toString();
    return JsonValues::parseObject(json);
}

QVariantMap bindingsOf(CoreDatabase &database, const QString &runId)
{
    const QString json =
        database.prepare(QStringLiteral("SELECT bindings_json FROM agent_harness_runs WHERE id = ?")).bind(1, runId).scalar().toString();
    return JsonValues::parseObject(json);
}

std::optional<QVariantMap> memberRow(CoreDatabase &database, const QString &runId, const QString &memberId)
{
    return database
        .prepare(QStringLiteral("SELECT member_id, agent_id, agent_version_id FROM agent_harness_members WHERE run_id = ? AND member_id = ?"))
        .bind(1, runId)
        .bind(2, memberId)
        .one();
}

// The Library a member's task reads: the delegator's, when the member may
// read that scope; else the member's first scope; else none.
QString libraryFor(const QVariantMap &member, const QVariantMap &bindings, const QString &inherited)
{
    const QStringList scopes = strings(member.value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")));
    for (const QString &scope : scopes) {
        if (!inherited.isEmpty() && bindings.value(scope).toString() == inherited) {
            return inherited;
        }
    }
    return scopes.isEmpty() ? QString() : bindings.value(scopes.first()).toString();
}

QString clip(const QString &text, int maximum)
{
    const QString trimmed = text.trimmed();
    return trimmed.size() <= maximum ? trimmed : trimmed.left(maximum - 1) + QChar(0x2026);
}

QString memberName(const QVariantMap &spec, const QString &memberId)
{
    const QString name = HarnessSpec::member(spec, memberId).value(QStringLiteral("name")).toString();
    return name.isEmpty() ? memberId : name;
}

// The Agent a built member runs as: the one this harness used for the same
// member before (so its identity and history carry over), updated to the
// spec, or a new one.
QVariantMap materialize(
    CoreDatabase &database,
    const QVariantMap &spec,
    const QVariantMap &member,
    const QVariantMap &personality,
    const HarnessRuns::LaunchOptions &options
)
{
    const QString &modelCachePath = options.modelCachePath;
    const QString memberId = member.value(QStringLiteral("id")).toString();
    const QVariantMap engine = member.value(QStringLiteral("engine")).toMap();
    // How far below this member the declared graph delegates: its Agent
    // must allow exactly that, or the harness couldn't run as written.
    const int depth = HarnessSpec::delegationDepth(spec, memberId);
    const bool delegates = depth > 0;
    const int maxTasks = spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxTasks")).toInt();

    QVariantMap generation{
        {QStringLiteral("provider"), engine.value(QStringLiteral("provider"))},
        {QStringLiteral("model"), engine.value(QStringLiteral("model"))},
    };
    if (engine.contains(QStringLiteral("maxOutputTokens"))) {
        generation.insert(QStringLiteral("maxOutputTokens"), engine.value(QStringLiteral("maxOutputTokens")));
    }
    if (engine.contains(QStringLiteral("temperature"))) {
        generation.insert(QStringLiteral("temperature"), engine.value(QStringLiteral("temperature")));
    }

    const QString title = spec.value(QStringLiteral("title")).toString().isEmpty() ? spec.value(QStringLiteral("id")).toString()
                                                                                  : spec.value(QStringLiteral("title")).toString();
    QVariantMap input = PersonalityAssets::agentFields(personality);
    input.insert(QStringLiteral("name"), clip(QStringLiteral("%1 \u00b7 %2").arg(title, member.value(QStringLiteral("name")).toString()), 120));
    input.insert(QStringLiteral("generation"), generation);
    input.insert(
        QStringLiteral("policy"),
        QVariantMap{
            {QStringLiteral("permissions"), member.value(QStringLiteral("permissions"))},
            {QStringLiteral("approvalRequired"), QVariantList{}},
            {QStringLiteral("taskBudgetMicros"), member.value(QStringLiteral("budgetMicros"))},
            {QStringLiteral("maxAttempts"), member.value(QStringLiteral("maxAttempts"))},
            {QStringLiteral("maxDelegationDepth"), depth},
            {QStringLiteral("maxDelegatedTasks"), delegates ? std::min(maxTasks, AgentPolicy::maximumDelegatedTasks) : 0},
        }
    );

    const auto previous =
        database
            .prepare(QStringLiteral("SELECT m.agent_id, m.agent_version_id FROM agent_harness_members m JOIN agent_harness_runs r ON r.id = m.run_id "
                                    "WHERE r.harness_id = ? AND m.member_id = ? ORDER BY r.created_at DESC, r.rowid DESC LIMIT 1"))
            .bind(1, spec.value(QStringLiteral("id")))
            .bind(2, memberId)
            .one();
    if (previous) {
        const QString agentId = previous->value(QStringLiteral("agent_id")).toString();
        const auto agent = AgentRepository::agentById(database, agentId);
        if (agent && isNullish(agent->value(QStringLiteral("archivedAt")))) {
            // Source of truth: the personality file and the harness. An
            // edit made in the Agent editor since the last run is never
            // overwritten silently: it is a recorded version, and the launch
            // stops until a person moves it into the file or says to replace
            // it (LaunchOptions::replaceEditorChanges).
            const QVariantMap current = AgentVersions::pin(database, agentId);
            if (current.value(QStringLiteral("id")).toString() != previous->value(QStringLiteral("agent_version_id")).toString()
                && !options.replaceEditorChanges) {
                refuse(
                    QStringLiteral("PERSONALITY_DIVERGED"),
                    QStringLiteral("Agent \"%1\" (member %2) was edited outside this harness since its last run (now version %3). "
                                   "Copy the change into agents/personalities/%4.md and raise its version, or launch with "
                                   "replaceEditorChanges to replace it (the edit stays in the Agent's history).")
                        .arg(agent->value(QStringLiteral("name")).toString(), memberId)
                        .arg(current.value(QStringLiteral("version")).toInt())
                        .arg(personality.value(QStringLiteral("id")).toString())
                );
            }
            return AgentRepository::updateAgent(database, agentId, input, modelCachePath);
        }
    }
    return AgentRepository::createAgent(database, input, modelCachePath);
}

QStringList permissionsOf(const QVariantMap &spec, const QString &memberId)
{
    return strings(HarnessSpec::member(spec, memberId).value(QStringLiteral("permissions")));
}

int reviewRounds(const QVariantMap &spec, const QString &memberId)
{
    const auto connection = HarnessSpec::reviewerOf(spec, memberId);
    return connection ? connection->value(QStringLiteral("maxRounds")).toInt() : 0;
}

// Tasks the run has created plus the reviews it has promised: every
// unfinished reviewed task holds a slot for each review round it may still
// need, so admitting new work never strands a result without its review.
int committedTasks(CoreDatabase &database, const QVariantMap &spec, const QString &runId)
{
    int committed = 0;
    for (const QVariantMap &row :
         database.prepare(QStringLiteral("SELECT id, member_id, status FROM agent_tasks WHERE harness_run_id = ?")).bind(1, runId).all()) {
        ++committed;
        const QString memberId = row.value(QStringLiteral("member_id")).toString();
        const auto connection = HarnessSpec::reviewerOf(spec, memberId);
        if (!connection || TaskLifecycle::isTerminal(row.value(QStringLiteral("status")).toString())) {
            continue;
        }
        const int created = database
                                .prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE parent_task_id = ? AND member_id = ?"))
                                .bind(1, row.value(QStringLiteral("id")))
                                .bind(2, connection->value(QStringLiteral("from")))
                                .scalar()
                                .toInt();
        committed += std::max(0, connection->value(QStringLiteral("maxRounds")).toInt() - created);
    }
    return committed;
}

QString describeEvidence(const QVariantMap &evidence)
{
    const QString level = evidence.value(QStringLiteral("level")).toString();
    if (level == QStringLiteral("unsupported")) {
        return QStringLiteral("UNSUPPORTED: no executor record in this work has that id");
    }
    const QVariantMap action = evidence.value(QStringLiteral("action")).toMap();
    QString text = QStringLiteral("action confirmed by Archivist's executor: %1 ran (record %2)")
                       .arg(action.value(QStringLiteral("toolId")).toString(), action.value(QStringLiteral("recordId")).toString());
    if (level == QStringLiteral("executor_artifact")) {
        const QVariantMap artifact = evidence.value(QStringLiteral("artifact")).toMap();
        QString where = artifact.value(QStringLiteral("relativePath")).toString();
        if (artifact.contains(QStringLiteral("startLine"))) {
            where += QStringLiteral(" lines %1-%2").arg(artifact.value(QStringLiteral("startLine")).toInt()).arg(artifact.value(QStringLiteral("endLine")).toInt());
        }
        const QString source = artifact.value(QStringLiteral("source")).toString();
        text += QStringLiteral("; artifact: text of %1, sha256 %2; source now %3")
                    .arg(where, artifact.value(QStringLiteral("contentSha256")).toString().left(16),
                         source == QStringLiteral("unchanged") ? QStringLiteral("unchanged")
                         : source == QStringLiteral("modified") ? QStringLiteral("MODIFIED since it was read")
                                                                 : QStringLiteral("unavailable"));
        const QString excerpt = artifact.value(QStringLiteral("excerpt")).toString();
        if (excerpt == QStringLiteral("found")) {
            text += QStringLiteral("; quoted excerpt found in the source");
        } else if (excerpt == QStringLiteral("not_found")) {
            text += QStringLiteral("; quoted excerpt NOT FOUND in the source");
        } else if (excerpt == QStringLiteral("not_checked")) {
            text += QStringLiteral("; quoted excerpt not checked (the source changed)");
        }
    }
    return text + QStringLiteral(". The summary is the delegate's reading, not verified");
}

// The commands a task ran, as the job records have them: what ran, how it
// ended, test counts and the log's hash. Never the model's account of them.
QStringList commandLines(CoreDatabase &database, const QString &taskId)
{
    QStringList lines;
    const QVariantList jobs = CommandJobs::jobs(database, QString(), taskId, 20);
    for (qsizetype index = jobs.size() - 1; index >= 0; --index) {
        const QVariantMap job = jobs.at(index).toMap();
        QStringList argv = job.value(QStringLiteral("argv")).toStringList();
        if (!argv.isEmpty()) {
            argv[0] = QFileInfo(argv.first()).fileName();
        }
        QString line = QStringLiteral("- job %1: %2 -> %3").arg(job.value(QStringLiteral("id")).toString(), clip(argv.join(QLatin1Char(' ')), 300), job.value(QStringLiteral("status")).toString());
        if (!job.value(QStringLiteral("exitCode")).isNull()) {
            line += QStringLiteral(", exit %1").arg(job.value(QStringLiteral("exitCode")).toInt());
        }
        const QVariantMap tests = job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("tests")).toMap();
        if (!tests.isEmpty()) {
            line += QStringLiteral(", tests %1 passed %2 failed").arg(tests.value(QStringLiteral("passed")).toInt()).arg(tests.value(QStringLiteral("failed")).toInt());
        }
        const QString sha = job.value(QStringLiteral("log")).toMap().value(QStringLiteral("sha256")).toString();
        if (!sha.isEmpty()) {
            line += QStringLiteral(", log job:%1 sha256 %2").arg(job.value(QStringLiteral("id")).toString(), sha.left(16));
        }
        lines.append(line);
    }
    return lines;
}

QString renderResult(CoreDatabase &database, const QVariantMap &task, const QString &share)
{
    const QVariantMap provenance = TaskExecutor::provenance(database, task.value(QStringLiteral("id")).toString());
    const QVariantMap result = provenance.value(QStringLiteral("result")).toMap();
    const bool evidence = share == QStringLiteral("result_and_evidence");
    QStringList lines;

    if (result.isEmpty()) {
        lines.append(QStringLiteral("No result was submitted."));
    } else {
        lines.append(QStringLiteral("Summary, in the delegate's own words: %1").arg(clip(result.value(QStringLiteral("summary")).toString(), 4000)));
        const QVariantList acceptance = result.value(QStringLiteral("acceptance")).toList();
        if (!acceptance.isEmpty()) {
            lines.append(QStringLiteral("Acceptance, as the delegate reports it:"));
            for (const QVariant &item : acceptance) {
                const QVariantMap entry = item.toMap();
                lines.append(QStringLiteral("- [%1] %2: %3")
                                 .arg(entry.value(QStringLiteral("met")).toBool() ? QStringLiteral("met") : QStringLiteral("not met"),
                                      entry.value(QStringLiteral("criterion")).toString(),
                                      clip(entry.value(QStringLiteral("evidence")).toString(), 600)));
            }
        }
        const QVariantList artifacts = result.value(QStringLiteral("artifacts")).toList();
        if (!artifacts.isEmpty()) {
            lines.append(QStringLiteral("Artifacts it cites:"));
            for (const QVariant &item : artifacts) {
                const QVariantMap artifact = item.toMap();
                QString line = QStringLiteral("- %1 %2: %3")
                                   .arg(artifact.value(QStringLiteral("kind")).toString(), artifact.value(QStringLiteral("ref")).toString(),
                                        clip(artifact.value(QStringLiteral("summary")).toString(), 600));
                if (!artifact.value(QStringLiteral("excerpt")).toString().isEmpty()) {
                    line += QStringLiteral(" (quotes: \"%1\")").arg(clip(artifact.value(QStringLiteral("excerpt")).toString(), 600));
                }
                // Without evidence sharing, only the level shows.
                line += evidence ? QStringLiteral("\n  Evidence: %1.").arg(describeEvidence(artifact.value(QStringLiteral("evidence")).toMap()))
                                 : QStringLiteral("\n  Evidence level: %1.").arg(artifact.value(QStringLiteral("evidence")).toMap().value(QStringLiteral("level")).toString());
                lines.append(line);
            }
        }
        for (const QVariant &item : result.value(QStringLiteral("outstandingIssues")).toList()) {
            lines.append(QStringLiteral("Outstanding: %1").arg(clip(item.toString(), 600)));
        }
    }

    if (evidence) {
        const QVariantList records = provenance.value(QStringLiteral("executorRecords")).toList();
        lines.append(records.isEmpty() ? QStringLiteral("Executor record: the delegate ran no tools.")
                                       : QStringLiteral("Executor record (written by Archivist as the tools ran, not by any model):"));
        for (const QVariant &item : records) {
            const QVariantMap record = item.toMap();
            const QVariantMap summary = record.value(QStringLiteral("outputSummary")).toMap();
            QString detail = summary.value(QStringLiteral("relativePath")).toString();
            if (summary.contains(QStringLiteral("artifact"))) {
                detail += QStringLiteral(", artifact %1").arg(summary.value(QStringLiteral("artifact")).toMap().value(QStringLiteral("id")).toString());
            }
            if (detail.isEmpty() && summary.contains(QStringLiteral("taskId"))) {
                detail = QStringLiteral("task %1").arg(summary.value(QStringLiteral("taskId")).toString());
            }
            lines.append(QStringLiteral("- record %1: %2 %3%4")
                             .arg(record.value(QStringLiteral("id")).toString(), record.value(QStringLiteral("toolId")).toString(),
                                  record.value(QStringLiteral("status")).toString(),
                                  detail.isEmpty() ? QString() : QStringLiteral(" (") + detail + QLatin1Char(')')));
        }
        const QStringList commands = commandLines(database, task.value(QStringLiteral("id")).toString());
        if (!commands.isEmpty()) {
            lines.append(QStringLiteral("Commands it ran (job records, written by Archivist):"));
            lines += commands;
        }
        // Work on its own branch, as Git has it now.
        const QString work = TaskWorktreeTools::workReport(database, AgentTasks::requireTask(database, task.value(QStringLiteral("id")).toString()));
        if (!work.isEmpty()) {
            lines.append(work);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

// Review sub-tasks attached to a reviewed task, oldest first.
QVariantList reviewsOf(CoreDatabase &database, const QVariantMap &task, const QString &reviewer)
{
    QVariantList list;
    for (const QVariant &item : AgentTasks::childTasks(database, task.value(QStringLiteral("id")).toString())) {
        if (item.toMap().value(QStringLiteral("memberId")).toString() == reviewer) {
            list.append(item);
        }
    }
    return list;
}

int submissions(CoreDatabase &database, const QString &taskId)
{
    return database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_task_events WHERE task_id = ? AND event_type = 'task.result'"))
        .bind(1, taskId)
        .scalar()
        .toInt();
}

void requestReview(CoreDatabase &database, const QVariantMap &task, const QVariantMap &spec, const QVariantMap &connection, int round)
{
    const QString runId = task.value(QStringLiteral("harnessRunId")).toString();
    const QString reviewerId = connection.value(QStringLiteral("from")).toString();
    const QVariantMap reviewer = HarnessSpec::member(spec, reviewerId);
    const auto row = memberRow(database, runId, reviewerId);
    if (!row) {
        refuse(QStringLiteral("HARNESS_INVALID"), QStringLiteral("Reviewer %1 isn't bound in this run.").arg(reviewerId));
    }
    const QVariantMap assignment = task.value(QStringLiteral("assignment")).toMap();
    QVariantList context{
        QStringLiteral("You are reviewing work by %1 for this assignment: %2")
            .arg(memberName(spec, task.value(QStringLiteral("memberId")).toString()), assignment.value(QStringLiteral("objective")).toString()),
    };
    QStringList criteria;
    for (const QVariant &criterion : assignment.value(QStringLiteral("acceptanceCriteria")).toList()) {
        criteria.append(QStringLiteral("- ") + criterion.toString());
    }
    context.append(QStringLiteral("Its acceptance criteria:\n") + criteria.join(QLatin1Char('\n')));
    // What the reviewer sees follows its connection's share policy.
    context.append(QStringLiteral("The result under review:\n") + renderResult(database, task, connection.value(QStringLiteral("share")).toString()));

    // The review is a task of the run: it counts against maxTasks (its
    // slot was held when the reviewed work was delegated) and it is paid
    // from the reviewed task's cap, never beside it.
    if (database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE harness_run_id = ?")).bind(1, runId).scalar().toInt()
        >= spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxTasks")).toInt()) {
        refuse(QStringLiteral("HARNESS_LIMIT"), QStringLiteral("The run has no task left for this review (limits.maxTasks)."));
    }
    QVariant cap = isNullish(connection.value(QStringLiteral("budgetMicros"))) ? reviewer.value(QStringLiteral("budgetMicros"))
                                                                              : connection.value(QStringLiteral("budgetMicros"));
    const QVariantMap reviewedBudget = AgentTasks::requireTask(database, task.value(QStringLiteral("id")).toString()).value(QStringLiteral("budget")).toMap();
    if (!isNullish(reviewedBudget.value(QStringLiteral("limitMicros")))) {
        const qint64 available = std::max<qint64>(0, reviewedBudget.value(QStringLiteral("availableMicros")).toLongLong());
        cap = isNullish(cap) ? QVariant(available) : QVariant(std::min<qint64>(cap.toLongLong(), available));
    }
    // A reviewer scoped to the Library the work branched from reads the
    // branch itself: the worker's worktree, a checkout of that Library. It
    // gets no write access there (the worktree belongs to the reviewed task).
    const QVariantMap reviewed = AgentTasks::requireTask(database, task.value(QStringLiteral("id")).toString());
    QString reviewLibrary = libraryFor(reviewer, bindingsOf(database, runId), reviewed.value(QStringLiteral("libraryId")).toString());
    const QString worktree = reviewed.value(QStringLiteral("worktreeLibraryId")).toString();
    if (!worktree.isEmpty() && !reviewLibrary.isEmpty() && reviewLibrary == reviewed.value(QStringLiteral("libraryId")).toString()) {
        reviewLibrary = worktree;
        context.append(QStringLiteral("Your tools read the work's own branch (its worktree), not the original checkout. Run its checks there yourself where you can."));
    }
    const QVariantMap created = AgentTasks::createTask(
        database,
        {{QStringLiteral("agentId"), row->value(QStringLiteral("agent_id"))},
         {QStringLiteral("agentVersionId"), row->value(QStringLiteral("agent_version_id"))},
         {QStringLiteral("parentTaskId"), task.value(QStringLiteral("id"))},
         {QStringLiteral("runtimeDelegation"), true},
         {QStringLiteral("harnessRunId"), runId},
         {QStringLiteral("memberId"), reviewerId},
         {QStringLiteral("ceilingPermissions"), permissionsOf(spec, reviewerId)},
         {QStringLiteral("libraryId"), nullIfEmpty(reviewLibrary)},
         {QStringLiteral("idempotencyKey"), QStringLiteral("review:%1:%2").arg(task.value(QStringLiteral("id")).toString()).arg(round)},
         {QStringLiteral("assignment"),
          QVariantMap{
              {QStringLiteral("title"), clip(QStringLiteral("Review: %1").arg(task.value(QStringLiteral("title")).toString()), 200)},
              {QStringLiteral("objective"),
               QStringLiteral("Decide whether the result below meets its assignment. Archivist confirms which tools ran and what "
                              "text they retrieved; it never confirms the delegate's reading of that text. Check the claims "
                              "yourself: re-read the cited sources with your own tools where you can, compare quoted excerpts, "
                              "and treat anything UNSUPPORTED, NOT FOUND or MODIFIED as unproven. Meet the criterion only if the "
                              "result holds up; otherwise say exactly what must change in outstandingIssues.")},
              {QStringLiteral("role"), QStringLiteral("reviewer")},
              {QStringLiteral("context"), context},
              {QStringLiteral("references"),
               QVariantList{QVariantMap{
                   {QStringLiteral("kind"), QStringLiteral("task")},
                   {QStringLiteral("ref"), task.value(QStringLiteral("id"))},
                   {QStringLiteral("summary"), QStringLiteral("the work under review")},
               }}},
              {QStringLiteral("acceptanceCriteria"),
               QVariantList{QStringLiteral("The reviewed result meets every acceptance criterion of its assignment, backed by executor evidence where it claims work was done")}},
              {QStringLiteral("budget"),
               QVariantMap{{QStringLiteral("limitMicros"), cap}, {QStringLiteral("maxAttempts"), reviewer.value(QStringLiteral("maxAttempts"))}}},
          }}}
    );
    AgentTasks::recordEvent(
        database,
        task.value(QStringLiteral("id")).toString(),
        QStringLiteral("review.requested"),
        {{QStringLiteral("reviewer"), reviewerId},
         {QStringLiteral("round"), round},
         {QStringLiteral("reviewTaskId"), created.value(QStringLiteral("task")).toMap().value(QStringLiteral("id"))}}
    );
}

// Applies the verdict of a finished review to the task it reviewed.
void applyVerdict(CoreDatabase &database, const QVariantMap &task, const QVariantMap &review, const QVariantMap &connection, int round)
{
    const QString taskId = task.value(QStringLiteral("id")).toString();
    const QString status = review.value(QStringLiteral("status")).toString();
    const QVariantMap result = review.value(QStringLiteral("result")).toMap();
    const QString reviewer = connection.value(QStringLiteral("from")).toString();
    QString verdict;

    if (status == TaskLifecycle::completed && result.value(QStringLiteral("acceptanceMet")).toBool()) {
        verdict = QStringLiteral("accepted");
        AgentTasks::acceptResult(database, taskId, clip(QStringLiteral("Accepted by %1: %2").arg(reviewer, result.value(QStringLiteral("summary")).toString()), 2000));
    } else if (status == TaskLifecycle::completed && round < connection.value(QStringLiteral("maxRounds")).toInt()) {
        verdict = QStringLiteral("changes_requested");
        QStringList feedback{result.value(QStringLiteral("summary")).toString()};
        for (const QVariant &issue : result.value(QStringLiteral("outstandingIssues")).toList()) {
            feedback.append(QStringLiteral("- ") + issue.toString());
        }
        AgentTasks::requestChanges(database, taskId, clip(QStringLiteral("%1 asks for changes: %2").arg(reviewer, feedback.join(QLatin1Char('\n'))), 4000));
    } else {
        verdict = QStringLiteral("rejected");
        AgentTasks::rejectResult(
            database,
            taskId,
            status == TaskLifecycle::completed ? QStringLiteral("not accepted by %1 after %2 review round(s)").arg(reviewer).arg(round)
                                               : QStringLiteral("review by %1 ended %2").arg(reviewer, status)
        );
    }
    AgentTasks::recordEvent(
        database,
        taskId,
        QStringLiteral("review.verdict"),
        {{QStringLiteral("reviewer"), reviewer},
         {QStringLiteral("reviewTaskId"), review.value(QStringLiteral("id"))},
         {QStringLiteral("round"), round},
         {QStringLiteral("verdict"), verdict}}
    );
}
}

namespace HarnessRuns
{
QVariantMap launch(CoreDatabase &database, const QVariantMap &specInput, const LaunchOptions &options)
{
    QString reason;
    const auto parsed = HarnessSpec::parse(specInput, &reason);
    if (!parsed) {
        refuse(QStringLiteral("HARNESS_INVALID"), reason);
    }
    const QVariantMap spec = *parsed;

    return atomically(database, [&]() -> QVariantMap {
        if (!options.idempotencyKey.isEmpty()) {
            const QString existing = database.prepare(QStringLiteral("SELECT id FROM agent_harness_runs WHERE idempotency_key = ?"))
                                         .bind(1, options.idempotencyKey)
                                         .scalar()
                                         .toString();
            if (!existing.isEmpty()) {
                const QVariantMap run = *runById(database, existing);
                return {
                    {QStringLiteral("run"), run},
                    {QStringLiteral("rootTask"), AgentTasks::requireTask(database, run.value(QStringLiteral("rootTaskId")).toString())},
                    {QStringLiteral("created"), false},
                };
            }
        }

        // Every scope a member reads must be bound to a Library that exists.
        QVariantMap bindings;
        for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
            for (const QString &scope : strings(item.toMap().value(QStringLiteral("memory")).toMap().value(QStringLiteral("libraries")))) {
                const QString libraryId = options.bindings.value(scope).toString();
                if (libraryId.isEmpty() || !isUuid(libraryId) || !LibraryRepository::libraryById(database, libraryId)) {
                    refuse(QStringLiteral("HARNESS_BINDING"), QStringLiteral("Memory scope \"%1\" needs a Library bound to it.").arg(scope));
                }
                bindings.insert(scope, libraryId);
            }
        }

        const QString runId = newId();
        database
            .prepare(QStringLiteral("INSERT INTO agent_harness_runs (id, harness_id, harness_version, spec_hash, spec_json, bindings_json, idempotency_key) "
                                    "VALUES (?, ?, ?, ?, ?, ?, ?)"))
            .bind(1, runId)
            .bind(2, spec.value(QStringLiteral("id")))
            .bind(3, spec.value(QStringLiteral("revision")))
            .bind(4, spec.value(QStringLiteral("specHash")))
            .bind(5, JsonValues::toJsonString(spec))
            .bind(6, JsonValues::toJsonString(bindings))
            .bind(7, nullIfEmpty(options.idempotencyKey))
            .run();

        for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
            const QVariantMap member = item.toMap();
            const QString memberId = member.value(QStringLiteral("id")).toString();
            QString agentId;
            QString versionId;
            QVariantMap personality;

            if (member.contains(QStringLiteral("agentId"))) {
                agentId = member.value(QStringLiteral("agentId")).toString();
                const auto agent = AgentRepository::agentById(database, agentId);
                if (!agent || !isNullish(agent->value(QStringLiteral("archivedAt")))) {
                    refuse(QStringLiteral("HARNESS_BINDING"), QStringLiteral("Member %1's Agent doesn't exist or is archived.").arg(memberId));
                }
                const QVariant lockedVersion = member.value(QStringLiteral("agentVersion"));
                if (isNullish(lockedVersion)) {
                    versionId = AgentVersions::pin(database, agentId).value(QStringLiteral("id")).toString();
                } else {
                    for (const QVariant &version : AgentVersions::history(database, agentId)) {
                        if (version.toMap().value(QStringLiteral("version")).toInt() == lockedVersion.toInt()) {
                            versionId = version.toMap().value(QStringLiteral("id")).toString();
                        }
                    }
                    if (versionId.isEmpty()) {
                        refuse(QStringLiteral("HARNESS_BINDING"), QStringLiteral("Member %1 is locked to version %2, which its Agent doesn't have.").arg(memberId).arg(lockedVersion.toInt()));
                    }
                }
                // Checked against the version that will run, not the Agent's
                // current row. Permissions are the harness's to narrow, never
                // to widen: tasks run with the member's set (ceilingPermissions).
                const QVariantMap definition = AgentVersions::versionById(database, versionId)->value(QStringLiteral("definition")).toMap();
                const QVariantMap policy = AgentPolicy::fromStored(JsonValues::toJsonString(definition.value(QStringLiteral("policy"))));
                const QStringList agentPermissions = strings(policy.value(QStringLiteral("permissions")));
                const QStringList memberPermissions = strings(member.value(QStringLiteral("permissions")));
                for (const QString &permission : memberPermissions) {
                    if (!agentPermissions.contains(permission)) {
                        refuse(QStringLiteral("HARNESS_BINDING"), QStringLiteral("Member %1's Agent version isn't allowed %2.").arg(memberId, permission));
                    }
                }
                // The graph must be executable by this version's policy.
                const int depth = HarnessSpec::delegationDepth(spec, memberId);
                if (policy.value(QStringLiteral("maxDelegationDepth")).toInt() < depth
                    || (depth > 0 && policy.value(QStringLiteral("maxDelegatedTasks")).toInt() < 1)) {
                    refuse(
                        QStringLiteral("HARNESS_BINDING"),
                        QStringLiteral("Member %1 delegates %2 level(s) deep in this harness, but its Agent version allows %3.")
                            .arg(memberId)
                            .arg(depth)
                            .arg(policy.value(QStringLiteral("maxDelegationDepth")).toInt())
                    );
                }
                const QString provider = definition.value(QStringLiteral("generation")).toMap().value(QStringLiteral("provider")).toString();
                if (AIProvider::isPaid(provider)
                    && (!memberPermissions.contains(AgentPolicy::modelsPaid) || isNullish(member.value(QStringLiteral("budgetMicros")))
                        || isNullish(spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros"))))) {
                    refuse(
                        QStringLiteral("HARNESS_BINDING"),
                        QStringLiteral("Member %1's Agent version uses a paid provider (%2); the member needs models.paid and a budget, and the run a budget.")
                            .arg(memberId, provider)
                    );
                }
            } else {
                const QVariantMap locked = member.value(QStringLiteral("personality")).toMap();
                QString error;
                const auto loaded = PersonalityAssets::load(options.personalityDirectory, locked.value(QStringLiteral("id")).toString(), &error);
                if (!loaded) {
                    refuse(QStringLiteral("PERSONALITY_MISMATCH"), error);
                }
                personality = *loaded;
                if (personality.value(QStringLiteral("version")).toInt() != locked.value(QStringLiteral("version")).toInt()) {
                    refuse(
                        QStringLiteral("PERSONALITY_MISMATCH"),
                        QStringLiteral("Member %1 is written for personality %2 v%3; the file is v%4.")
                            .arg(memberId, locked.value(QStringLiteral("id")).toString())
                            .arg(locked.value(QStringLiteral("version")).toInt())
                            .arg(personality.value(QStringLiteral("version")).toInt())
                    );
                }
                if (locked.contains(QStringLiteral("sha256")) && locked.value(QStringLiteral("sha256")) != personality.value(QStringLiteral("sha256"))) {
                    refuse(
                        QStringLiteral("PERSONALITY_MISMATCH"),
                        QStringLiteral("Personality %1 v%2 changed without a new version (its sha256 differs from the harness's lock).")
                            .arg(locked.value(QStringLiteral("id")).toString())
                            .arg(locked.value(QStringLiteral("version")).toInt())
                    );
                }
                const QVariantMap agent = materialize(database, spec, member, personality, options);
                agentId = agent.value(QStringLiteral("id")).toString();
                versionId = AgentVersions::pin(database, agentId).value(QStringLiteral("id")).toString();
            }

            database
                .prepare(QStringLiteral("INSERT INTO agent_harness_members (run_id, member_id, agent_id, agent_version_id, personality_id, "
                                        "personality_version, personality_hash) VALUES (?, ?, ?, ?, ?, ?, ?)"))
                .bind(1, runId)
                .bind(2, memberId)
                .bind(3, agentId)
                .bind(4, versionId)
                .bind(5, personality.isEmpty() ? QVariant() : personality.value(QStringLiteral("id")))
                .bind(6, personality.isEmpty() ? QVariant() : personality.value(QStringLiteral("version")))
                .bind(7, personality.isEmpty() ? QVariant() : personality.value(QStringLiteral("sha256")))
                .run();
        }

        const QString coordinatorId = spec.value(QStringLiteral("coordinator")).toString();
        const QVariantMap coordinator = HarnessSpec::member(spec, coordinatorId);
        const auto row = memberRow(database, runId, coordinatorId);
        QVariantMap objective = spec.value(QStringLiteral("objective")).toMap();
        QVariantMap budget = objective.value(QStringLiteral("budget")).toMap();
        // The run's cap is the ceiling for everything below it (the spec
        // refuses an objective cap above it; this keeps it so).
        const QVariant runCap = spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros"));
        if (isNullish(budget.value(QStringLiteral("limitMicros")))
            || (!isNullish(runCap) && budget.value(QStringLiteral("limitMicros")).toLongLong() > runCap.toLongLong())) {
            budget.insert(QStringLiteral("limitMicros"), runCap);
        }
        if (isNullish(budget.value(QStringLiteral("maxAttempts")))) {
            budget.insert(QStringLiteral("maxAttempts"), coordinator.value(QStringLiteral("maxAttempts")));
        }
        objective.insert(QStringLiteral("budget"), budget);

        const QVariantMap created = AgentTasks::createTask(
            database,
            {{QStringLiteral("agentId"), row->value(QStringLiteral("agent_id"))},
             {QStringLiteral("agentVersionId"), row->value(QStringLiteral("agent_version_id"))},
             {QStringLiteral("assignment"), objective},
             {QStringLiteral("harnessRunId"), runId},
             {QStringLiteral("memberId"), coordinatorId},
             {QStringLiteral("ceilingPermissions"), coordinator.value(QStringLiteral("permissions"))},
             {QStringLiteral("libraryId"), nullIfEmpty(libraryFor(coordinator, bindings, {}))},
             {QStringLiteral("idempotencyKey"), QStringLiteral("harness:%1").arg(runId)}}
        );
        const QVariantMap rootTask = created.value(QStringLiteral("task")).toMap();
        database.prepare(QStringLiteral("UPDATE agent_harness_runs SET root_task_id = ? WHERE id = ?"))
            .bind(1, rootTask.value(QStringLiteral("id")))
            .bind(2, runId)
            .run();
        AgentTasks::recordEvent(
            database,
            rootTask.value(QStringLiteral("id")).toString(),
            QStringLiteral("harness.started"),
            {{QStringLiteral("harnessRunId"), runId},
             {QStringLiteral("harnessId"), spec.value(QStringLiteral("id"))},
             {QStringLiteral("revision"), spec.value(QStringLiteral("revision"))},
             {QStringLiteral("specHash"), spec.value(QStringLiteral("specHash"))},
             {QStringLiteral("members"), runById(database, runId)->value(QStringLiteral("members"))}}
        );

        return {
            {QStringLiteral("run"), *runById(database, runId)},
            {QStringLiteral("rootTask"), AgentTasks::requireTask(database, rootTask.value(QStringLiteral("id")).toString())},
            {QStringLiteral("created"), true},
        };
    });
}

std::optional<QVariantMap> runById(CoreDatabase &database, const QString &runId)
{
    const auto row = database.prepare(QStringLiteral("SELECT * FROM agent_harness_runs WHERE id = ?")).bind(1, runId).one();
    if (!row) {
        return std::nullopt;
    }
    QVariantList members;
    for (const QVariantMap &member :
         database.prepare(QStringLiteral("SELECT * FROM agent_harness_members WHERE run_id = ? ORDER BY rowid ASC")).bind(1, runId).all()) {
        members.append(QVariantMap{
            {QStringLiteral("memberId"), member.value(QStringLiteral("member_id"))},
            {QStringLiteral("agentId"), member.value(QStringLiteral("agent_id"))},
            {QStringLiteral("agentVersionId"), member.value(QStringLiteral("agent_version_id"))},
            {QStringLiteral("personalityId"), nullable(member.value(QStringLiteral("personality_id")))},
            {QStringLiteral("personalityVersion"), nullable(member.value(QStringLiteral("personality_version")))},
            {QStringLiteral("personalityHash"), nullable(member.value(QStringLiteral("personality_hash")))},
        });
    }
    return QVariantMap{
        {QStringLiteral("id"), row->value(QStringLiteral("id"))},
        {QStringLiteral("harnessId"), row->value(QStringLiteral("harness_id"))},
        {QStringLiteral("revision"), row->value(QStringLiteral("harness_version")).toInt()},
        {QStringLiteral("specHash"), row->value(QStringLiteral("spec_hash"))},
        {QStringLiteral("spec"), JsonValues::parseObject(row->value(QStringLiteral("spec_json")).toString())},
        {QStringLiteral("bindings"), JsonValues::parseObject(row->value(QStringLiteral("bindings_json")).toString())},
        {QStringLiteral("rootTaskId"), nullable(row->value(QStringLiteral("root_task_id")))},
        {QStringLiteral("createdAt"), row->value(QStringLiteral("created_at"))},
        {QStringLiteral("members"), members},
    };
}

QVariantList delegatesOf(CoreDatabase &database, const QVariantMap &task)
{
    const QString runId = task.value(QStringLiteral("harnessRunId")).toString();
    const QString memberId = task.value(QStringLiteral("memberId")).toString();
    if (runId.isEmpty() || memberId.isEmpty()) {
        return {};
    }
    const QVariantMap spec = specOf(database, runId);
    QVariantList list;
    for (const QVariant &item : HarnessSpec::connectionsFrom(spec, memberId, HarnessSpec::delegates)) {
        QVariantMap connection = item.toMap();
        connection.insert(QStringLiteral("name"), memberName(spec, connection.value(QStringLiteral("to")).toString()));
        list.append(connection);
    }
    return list;
}

QString delegateToolDescription()
{
    return QStringLiteral(
        "Assign a self-contained piece of work to one of your collaborators (see \"Your collaborators\"). They never see your "
        "conversation, so say everything they need. After you delegate, end your turn: Archivist wakes you with their results "
        "when the work is finished. Asking for the same work twice returns the same task."
    );
}

QVariantMap delegateToolSchema()
{
    using namespace AITools::Input;
    const QVariantMap textList{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), stringSchema(1, 2000)},
        {QStringLiteral("maxItems"), 20},
    };
    QVariantMap criteria = textList;
    criteria.insert(QStringLiteral("minItems"), 1);
    return objectSchema(
        {{QStringLiteral("to"), stringSchema(1, 64, QStringLiteral("The collaborator's member id"))},
         {QStringLiteral("title"), stringSchema(1, 200)},
         {QStringLiteral("objective"), stringSchema(1, 4000, QStringLiteral("What done looks like"))},
         {QStringLiteral("context"), textList},
         {QStringLiteral("acceptanceCriteria"), criteria}},
        {QStringLiteral("to"), QStringLiteral("title"), QStringLiteral("objective"), QStringLiteral("context"), QStringLiteral("acceptanceCriteria")}
    );
}

QVariantMap delegate(CoreDatabase &database, const QVariantMap &task, const QVariant &inputValue, const QString &callId)
{
    Q_UNUSED(callId)
    using namespace AITools::Input;
    const QVariantMap input = strictObject(
        inputValue,
        {QStringLiteral("to"), QStringLiteral("title"), QStringLiteral("objective"), QStringLiteral("context"), QStringLiteral("acceptanceCriteria")}
    );
    const QString to = stringField(input, QStringLiteral("to"), 1, 64, true);
    const QString title = stringField(input, QStringLiteral("title"), 1, 200, true);
    const QString objective = stringField(input, QStringLiteral("objective"), 1, 4000, true);
    QVariantList context;
    for (const QVariant &item : input.value(QStringLiteral("context")).toList()) {
        if (!item.toString().trimmed().isEmpty()) {
            context.append(item.toString().trimmed().left(2000));
        }
    }
    QVariantList criteria;
    for (const QVariant &item : input.value(QStringLiteral("acceptanceCriteria")).toList()) {
        if (!item.toString().trimmed().isEmpty()) {
            criteria.append(item.toString().trimmed().left(2000));
        }
    }

    const QString runId = task.value(QStringLiteral("harnessRunId")).toString();
    const QString from = task.value(QStringLiteral("memberId")).toString();
    const QString parentId = task.value(QStringLiteral("id")).toString();
    if (runId.isEmpty() || from.isEmpty()) {
        refuse(QStringLiteral("DELEGATION_REFUSED"), QStringLiteral("Only a task in a harness run can delegate to a collaborator."));
    }
    const QVariantMap spec = specOf(database, runId);

    std::optional<QVariantMap> connection;
    for (const QVariant &item : HarnessSpec::connectionsFrom(spec, from, HarnessSpec::delegates)) {
        if (item.toMap().value(QStringLiteral("to")).toString() == to) {
            connection = item.toMap();
        }
    }
    if (!connection) {
        QStringList allowed;
        for (const QVariant &item : HarnessSpec::connectionsFrom(spec, from, HarnessSpec::delegates)) {
            allowed.append(item.toMap().value(QStringLiteral("to")).toString());
        }
        refuse(
            QStringLiteral("DELEGATION_REFUSED"),
            QStringLiteral("%1 has no delegates connection to \"%2\". It may delegate to: %3.")
                .arg(from, to, allowed.isEmpty() ? QStringLiteral("nobody") : allowed.join(QStringLiteral(", ")))
        );
    }

    const QVariantMap target = HarnessSpec::member(spec, to);
    const auto row = memberRow(database, runId, to);
    if (!row) {
        refuse(QStringLiteral("HARNESS_INVALID"), QStringLiteral("Member %1 isn't bound in this run.").arg(to));
    }
    const bool reviewed = HarnessSpec::reviewerOf(spec, to).has_value();
    const QString key = QStringLiteral("delegate:%1:%2")
                            .arg(parentId, JsonValues::sha256Hex((to + QLatin1Char('\n') + title + QLatin1Char('\n') + objective).toUtf8()).left(32));

    // A repeat of an existing delegation is answered by createTask from its
    // key; anything new must fit the run with every review it may need.
    const bool repeat = database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE idempotency_key = ?")).bind(1, key).scalar().toInt() > 0;
    const int maxTasks = spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("maxTasks")).toInt();
    const int needed = 1 + reviewRounds(spec, to);
    if (!repeat && committedTasks(database, spec, runId) + needed > maxTasks) {
        refuse(
            QStringLiteral("DELEGATION_REFUSED"),
            QStringLiteral("This run can't take that work: it needs %1 task(s) with its reviews, and the harness allows %2 in all.")
                .arg(needed)
                .arg(maxTasks)
        );
    }

    // A free member of a capped run needs no money of its own; a cap of
    // nothing keeps anything it delegates from spending either.
    QVariant cap = target.value(QStringLiteral("budgetMicros"));
    const bool capped = !isNullish(task.value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")));
    if (isNullish(cap) && capped && !permissionsOf(spec, to).contains(AgentPolicy::modelsPaid)) {
        cap = 0;
    }
    const QVariantMap created = AgentTasks::createTask(
        database,
        {{QStringLiteral("agentId"), row->value(QStringLiteral("agent_id"))},
         {QStringLiteral("agentVersionId"), row->value(QStringLiteral("agent_version_id"))},
         {QStringLiteral("parentTaskId"), parentId},
         {QStringLiteral("harnessRunId"), runId},
         {QStringLiteral("memberId"), to},
         {QStringLiteral("ceilingPermissions"), target.value(QStringLiteral("permissions"))},
         {QStringLiteral("libraryId"), nullIfEmpty(libraryFor(target, bindingsOf(database, runId), task.value(QStringLiteral("libraryId")).toString()))},
         {QStringLiteral("idempotencyKey"), key},
         {QStringLiteral("assignment"),
          QVariantMap{
              {QStringLiteral("title"), title},
              {QStringLiteral("objective"), objective},
              {QStringLiteral("context"), context},
              {QStringLiteral("role"), target.value(QStringLiteral("name"))},
              {QStringLiteral("capabilities"), connection->value(QStringLiteral("capabilities"))},
              {QStringLiteral("references"),
               QVariantList{QVariantMap{
                   {QStringLiteral("kind"), QStringLiteral("task")},
                   {QStringLiteral("ref"), parentId},
                   {QStringLiteral("summary"), QStringLiteral("delegated by %1").arg(memberName(spec, from))},
               }}},
              {QStringLiteral("acceptanceCriteria"), criteria},
              // The runtime, not the delegator, decides that a reviewed
              // member's result waits for its reviewer.
              {QStringLiteral("reviewRequired"), reviewed},
              {QStringLiteral("budget"),
               QVariantMap{{QStringLiteral("limitMicros"), cap},
                           {QStringLiteral("maxAttempts"), target.value(QStringLiteral("maxAttempts"))}}},
          }}}
    );
    const QVariantMap child = created.value(QStringLiteral("task")).toMap();
    return {
        {QStringLiteral("taskId"), child.value(QStringLiteral("id"))},
        {QStringLiteral("to"), to},
        {QStringLiteral("status"), child.value(QStringLiteral("status"))},
        {QStringLiteral("created"), created.value(QStringLiteral("created"))},
        {QStringLiteral("reviewRequired"), reviewed},
        {QStringLiteral("next"), QStringLiteral("End your turn now; you will be resumed with the result when this work finishes.")},
    };
}

QVariantMap delegateSummary(const QVariantMap &output)
{
    return {
        {QStringLiteral("taskId"), output.value(QStringLiteral("taskId"))},
        {QStringLiteral("to"), output.value(QStringLiteral("to"))},
        {QStringLiteral("created"), output.value(QStringLiteral("created"))},
        {QStringLiteral("reviewRequired"), output.value(QStringLiteral("reviewRequired"))},
    };
}

QString collaborators(CoreDatabase &database, const QVariantMap &task)
{
    const QString runId = task.value(QStringLiteral("harnessRunId")).toString();
    const QString memberId = task.value(QStringLiteral("memberId")).toString();
    if (runId.isEmpty() || memberId.isEmpty()) {
        return {};
    }
    const QVariantMap spec = specOf(database, runId);
    QStringList lines;

    const QVariantList delegates = HarnessSpec::connectionsFrom(spec, memberId, HarnessSpec::delegates);
    if (!delegates.isEmpty()) {
        lines.append(QStringLiteral("You may delegate with agents_delegate to:"));
        for (const QVariant &item : delegates) {
            const QVariantMap connection = item.toMap();
            const QString to = connection.value(QStringLiteral("to")).toString();
            QString line = QStringLiteral("- %1 (member id \"%2\")").arg(memberName(spec, to), to);
            const QStringList capabilities = strings(connection.value(QStringLiteral("capabilities")));
            if (!capabilities.isEmpty()) {
                line += QStringLiteral(": can %1").arg(capabilities.join(QStringLiteral(", ")));
            }
            if (const auto reviewer = HarnessSpec::reviewerOf(spec, to)) {
                line += QStringLiteral(". Its results are reviewed by %1 before they reach you").arg(memberName(spec, reviewer->value(QStringLiteral("from")).toString()));
            }
            lines.append(line + QLatin1Char('.'));
        }
        // Seen in a real-model run: a lead asked its worker to "report
        // reviewer findings", which a worker can never see.
        lines.append(QStringLiteral("Acceptance criteria you give are about the work itself. Review is Archivist's step, after the work: never ask a delegate to "
                                    "report, quote or confirm a review."));
    }
    if (const auto reviewer = HarnessSpec::reviewerOf(spec, memberId)) {
        lines.append(QStringLiteral("Your result is reviewed by %1 before it counts; cite executor evidence for what you did.")
                         .arg(memberName(spec, reviewer->value(QStringLiteral("from")).toString())));
    }
    if (!task.value(QStringLiteral("parentTaskId")).toString().isEmpty() && !isNullish(task.value(QStringLiteral("parentTaskId")))) {
        const auto parent = AgentTasks::taskById(database, task.value(QStringLiteral("parentTaskId")).toString());
        if (parent && !parent->value(QStringLiteral("memberId")).toString().isEmpty()) {
            lines.append(QStringLiteral("You report to %1.").arg(memberName(spec, parent->value(QStringLiteral("memberId")).toString())));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString delegateResults(CoreDatabase &database, const QVariantMap &task)
{
    const QString runId = task.value(QStringLiteral("harnessRunId")).toString();
    const QVariantList children = AgentTasks::childTasks(database, task.value(QStringLiteral("id")).toString());
    if (children.isEmpty()) {
        return {};
    }
    const QVariantMap spec = runId.isEmpty() ? QVariantMap{} : specOf(database, runId);
    const QString self = task.value(QStringLiteral("memberId")).toString();
    QStringList blocks;

    for (const QVariant &item : children) {
        const QVariantMap child = item.toMap();
        const QString memberId = child.value(QStringLiteral("memberId")).toString();
        QString share = QStringLiteral("result_and_evidence");
        for (const QVariant &connection : HarnessSpec::connectionsFrom(spec, self, HarnessSpec::delegates)) {
            if (connection.toMap().value(QStringLiteral("to")).toString() == memberId) {
                share = connection.toMap().value(QStringLiteral("share")).toString();
            }
        }
        QStringList lines{
            QStringLiteral("### %1, task %2: %3")
                .arg(memberId.isEmpty() ? QStringLiteral("sub-task") : memberName(spec, memberId), child.value(QStringLiteral("id")).toString(),
                     child.value(QStringLiteral("title")).toString()),
        };
        QString status = child.value(QStringLiteral("status")).toString();
        const QString reason = child.value(QStringLiteral("statusReason")).toString();
        if (!reason.isEmpty()) {
            status += QStringLiteral(" (%1)").arg(reason);
        }
        lines.append(QStringLiteral("Status, set by Archivist: %1").arg(status));
        for (const QVariant &event : AgentTasks::events(database, child.value(QStringLiteral("id")).toString())) {
            const QVariantMap entry = event.toMap();
            if (entry.value(QStringLiteral("eventType")).toString() == QStringLiteral("review.verdict")) {
                const QVariantMap payload = entry.value(QStringLiteral("payload")).toMap();
                lines.append(QStringLiteral("Review round %1 by %2: %3")
                                 .arg(payload.value(QStringLiteral("round")).toInt())
                                 .arg(memberName(spec, payload.value(QStringLiteral("reviewer")).toString()), payload.value(QStringLiteral("verdict")).toString()));
            }
        }
        // A result its review rejected never reaches the delegator: what it
        // claims is unverified, so it can't be passed on as an answer.
        if (child.value(QStringLiteral("status")).toString() == TaskLifecycle::failed && reason == QStringLiteral("rejected")) {
            lines.append(QStringLiteral("Its result was rejected in review and is withheld, because nothing in it is verified. Don't answer from it: "
                                        "delegate again within your limits, check the source yourself if you may, or report that the answer couldn't be verified."));
        } else {
            lines.append(renderResult(database, child, share));
        }
        blocks.append(lines.join(QLatin1Char('\n')));
    }
    return blocks.join(QStringLiteral("\n\n"));
}

int reconcile(CoreDatabase &database, const QString &runId)
{
    int changed = 0;
    const QList<QVariantMap> waiting =
        database.prepare(QStringLiteral("SELECT id FROM agent_tasks WHERE status = 'reviewing' AND harness_run_id IS NOT NULL "
                                        "AND (? = '' OR harness_run_id = ?) ORDER BY created_at ASC, rowid ASC"))
            .bind(1, runId)
            .bind(2, runId)
            .all();

    for (const QVariantMap &row : waiting) {
        const QString taskId = row.value(QStringLiteral("id")).toString();
        try {
            changed += atomically(database, [&]() -> int {
                const QVariantMap task = AgentTasks::requireTask(database, taskId);
                if (task.value(QStringLiteral("status")).toString() != TaskLifecycle::reviewing) {
                    return 0;
                }
                const QVariantMap spec = specOf(database, task.value(QStringLiteral("harnessRunId")).toString());
                const auto connection = HarnessSpec::reviewerOf(spec, task.value(QStringLiteral("memberId")).toString());
                if (!connection) {
                    return 0; // a person reviews it (tasks_steer accept / request_changes)
                }
                const QVariantList reviews = reviewsOf(database, task, connection->value(QStringLiteral("from")).toString());
                const int round = submissions(database, taskId);

                if (reviews.size() < round) {
                    requestReview(database, task, spec, *connection, round);
                    return 1;
                }
                const QVariantMap latest = reviews.last().toMap();
                if (!TaskLifecycle::isTerminal(latest.value(QStringLiteral("status")).toString())) {
                    return 0;
                }
                applyVerdict(database, task, latest, *connection, round);
                return 1;
            });
        } catch (const CoreError &error) {
            // A required review that can't happen (a limit, no budget, the
            // reviewer can't be bound) fails closed: the result is rejected,
            // never let through unreviewed, and the delegator is woken with
            // the reason so the run finishes predictably.
            qWarning().noquote() << "[Harness] Review gate for" << taskId << "refused:" << error.message();
            try {
                atomically(database, [&] {
                    AgentTasks::recordEvent(database, taskId, QStringLiteral("review.unavailable"), {{QStringLiteral("reason"), error.message()}});
                    AgentTasks::rejectResult(database, taskId, QStringLiteral("review_unavailable: %1").arg(error.message()));
                });
                ++changed;
            } catch (const std::exception &) {
            }
        }
    }
    return changed;
}

QVariantMap report(CoreDatabase &database, const QString &runId)
{
    const auto run = runById(database, runId);
    if (!run) {
        refuse(QStringLiteral("HARNESS_INVALID"), QStringLiteral("Harness run not found."));
    }
    QVariantList tasks;
    const QString root = run->value(QStringLiteral("rootTaskId")).toString();
    if (!root.isEmpty()) {
        for (const QVariant &item : AgentTasks::taskTree(database, root)) {
            QVariantMap task = item.toMap();
            const QString id = task.value(QStringLiteral("id")).toString();
            const QVariantMap provenance = TaskExecutor::provenance(database, id);
            task.insert(QStringLiteral("result"), provenance.value(QStringLiteral("result")));
            task.insert(QStringLiteral("executorRecords"), provenance.value(QStringLiteral("executorRecords")));
            task.insert(QStringLiteral("events"), AgentTasks::observableEvents(database, id));
            tasks.append(task);
        }
    }
    const QVariantMap rootTask = root.isEmpty() ? QVariantMap{} : AgentTasks::requireTask(database, root);
    return {
        {QStringLiteral("run"), *run},
        {QStringLiteral("status"), rootTask.value(QStringLiteral("status"))},
        {QStringLiteral("tasks"), tasks},
    };
}
}
