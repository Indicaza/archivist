#include "task_executor.h"

#include "agent_tasks.h"
#include "harness_runs.h"
#include "task_lifecycle.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/AI/ai_tools_read.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <optional>

using namespace CoreValues;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

QStringList permissionsOf(const QVariantMap &task)
{
    QStringList list;
    for (const QVariant &item : task.value(QStringLiteral("permissions")).toList()) {
        list.append(item.toString());
    }
    return list;
}

// Library read tools: read-only and run directly (not help, workspace or
// task steering, which are read-only or safe in a Chat but not a task's).
bool isLibraryRead(const AITools::Definition &tool)
{
    return tool.permission == AITools::readOnlyPermission && tool.executionMode == AITools::directMode;
}

bool hasLibrary(const QVariantMap &task)
{
    return !isNullish(task.value(QStringLiteral("libraryId"))) && !task.value(QStringLiteral("libraryId")).toString().isEmpty();
}

// What a delegated task may run at all, whatever its permissions: Library
// reads, commands (code.execute), Git reads, its own worktree
// (code.worktree) and, inside that worktree only, the three text edits,
// which are written there instead of proposed. Never the person's
// workspace, the Studio or another chat's state.
const QStringList &taskModes()
{
    static const QStringList modes{AITools::directMode, AITools::executeMode, AITools::gitMode,     AITools::worktreeMode,
                                   AITools::proposalMode, AITools::requestsMode, AITools::toolsmithMode, AITools::integrationMode};
    return modes;
}

bool isWorktreeEdit(const QString &toolId)
{
    return toolId == QStringLiteral("edit_file") || toolId == QStringLiteral("create_file") || toolId == QStringLiteral("patch_file");
}

// The Library a call works in: the task's own worktree once it has one.
QString workingLibraryId(const QVariantMap &task)
{
    const QString worktree = task.value(QStringLiteral("worktreeLibraryId")).toString();
    return worktree.isEmpty() ? task.value(QStringLiteral("libraryId")).toString() : worktree;
}

QString libraryRootOf(CoreDatabase &database, const QVariantMap &task)
{
    if (!hasLibrary(task)) {
        return {};
    }
    const auto library = LibraryRepository::libraryById(database, workingLibraryId(task));
    return library ? library->value(QStringLiteral("rootPath")).toString() : QString();
}

bool isGitCheckout(const QString &root)
{
    for (QDir dir(root); !root.isEmpty();) {
        if (QFileInfo::exists(dir.filePath(QStringLiteral(".git")))) {
            return true;
        }
        if (!dir.cdUp()) {
            return false;
        }
    }
    return false;
}

// The engine's context for one of this task's calls.
AITools::Context contextFor(CoreDatabase &database, const QVariantMap &task)
{
    AITools::Context context;
    context.database = &database;
    context.consumer = QStringLiteral("task");
    context.allowedModes = taskModes();
    context.grantedPermissions = permissionsOf(task);
    context.taskId = task.value(QStringLiteral("id")).toString();
    context.libraryId = hasLibrary(task) ? workingLibraryId(task) : QString();
    context.libraryRoot = libraryRootOf(database, task);
    context.isolatedWorktree = !task.value(QStringLiteral("worktreeLibraryId")).toString().isEmpty();
    context.cancelled = [] { return false; };
    return context;
}

struct Grant
{
    QString permission;
    const AITools::Definition *definition = nullptr; // null for agents_delegate
};

// Why `name` isn't available to this task, or the grant when it is. The
// engine's own policy (AITools::authorize) decides permissions and modes;
// this adds what only a task knows: its Library and work folder.
std::optional<Grant> grantFor(CoreDatabase &database, const QVariantMap &task, const QString &name, QString *why)
{
    const QStringList granted = permissionsOf(task);

    if (name == TaskExecutor::delegateTool) {
        if (!granted.contains(AgentPolicy::tasksDelegate)) {
            *why = QStringLiteral("This task isn't allowed to delegate (tasks.delegate).");
            return std::nullopt;
        }
        if (HarnessRuns::delegatesOf(database, task).isEmpty()) {
            *why = QStringLiteral("This task has nobody it may delegate to: no delegates connection in its harness.");
            return std::nullopt;
        }
        return Grant{AgentPolicy::tasksDelegate, nullptr};
    }

    const AITools::Definition *tool = AITools::findTool(name);
    if (!tool || (tool->executionMode == AITools::directMode && !isLibraryRead(*tool)) || !taskModes().contains(tool->executionMode)
        || (tool->executionMode == AITools::proposalMode && !isWorktreeEdit(tool->id))) {
        *why = QStringLiteral("\"%1\" isn't a tool tasks can use.").arg(name);
        return std::nullopt;
    }
    // Edits need the task's own worktree: elsewhere a task proposes nothing
    // and writes nothing.
    if (tool->executionMode == AITools::proposalMode && task.value(QStringLiteral("worktreeLibraryId")).toString().isEmpty()) {
        *why = granted.contains(AgentPolicy::codeWorktree)
            ? QStringLiteral("Edits are written only in the task's own worktree: call worktree_start first.")
            : QStringLiteral("A task changes files only in a worktree of its own, which needs \"Work on its own branch\" (code.worktree).");
        return std::nullopt;
    }
    if (tool->id == QStringLiteral("git_commit") && task.value(QStringLiteral("worktreeLibraryId")).toString().isEmpty()) {
        *why = QStringLiteral("A task commits only in its own worktree: call worktree_start first.");
        return std::nullopt;
    }
    const AITools::Context context = contextFor(database, task);
    if (const auto refused = AITools::authorize(tool->id, context)) {
        *why = refused->message();
        return std::nullopt;
    }
    if (!hasLibrary(task)) {
        *why = QStringLiteral("This task has no Library in its memory scope.");
        return std::nullopt;
    }
    if (tool->executionMode != AITools::directMode && !QFileInfo(context.libraryRoot).isDir()) {
        *why = QStringLiteral("The task's Library folder isn't available, so commands and Git can't run.");
        return std::nullopt;
    }
    if ((tool->executionMode == AITools::gitMode || tool->executionMode == AITools::worktreeMode) && !isGitCheckout(context.libraryRoot)) {
        *why = QStringLiteral("The task's Library isn't in a Git repository.");
        return std::nullopt;
    }
    return Grant{AITools::requiredAgentPermission(tool->id).value_or(QString()), tool};
}

// The engine reports to the task's own record (written by execute()).
struct TaskRecorder final : AITools::Recorder
{
    QString requested(const QString &, const QString &, const QString &, const QVariant &) override { return {}; }
    void started(const QVariantMap &) override {}
    void completed(const QVariantMap &, const QVariantMap &outputSummary, double) override { summary = outputSummary; }
    void failed(const AITools::ToolError &, double) override {}
    QVariantMap summary;
};

// Reads whose output is one piece of Library text: they produce an artifact.
bool isArtifactTool(const QString &name)
{
    return name == QStringLiteral("read_file") || name == QStringLiteral("read_file_range");
}

QString normalized(const QString &text)
{
    return text.simplified();
}

QVariantMap artifactOf(const QString &recordId, const QVariantMap &task, const QVariant &input, const QVariantMap &output)
{
    const QVariantMap file = output.value(QStringLiteral("file")).toMap();
    QVariantMap artifact{
        {QStringLiteral("id"), TaskExecutor::artifactPrefix + recordId},
        {QStringLiteral("kind"), QStringLiteral("library_text")},
        {QStringLiteral("taskId"), task.value(QStringLiteral("id"))},
        {QStringLiteral("libraryId"), workingLibraryId(task)},
        {QStringLiteral("fileId"), file.value(QStringLiteral("id"))},
        {QStringLiteral("relativePath"), file.value(QStringLiteral("relativePath"))},
        {QStringLiteral("contentSha256"), JsonValues::sha256Hex(output.value(QStringLiteral("content")).toString().toUtf8())},
        {QStringLiteral("truncated"), output.value(QStringLiteral("truncated")).toBool()},
    };
    const QVariantMap arguments = input.toMap();
    if (arguments.contains(QStringLiteral("startLine"))) {
        artifact.insert(QStringLiteral("startLine"), output.value(QStringLiteral("startLine"), arguments.value(QStringLiteral("startLine"))));
        artifact.insert(QStringLiteral("endLine"), output.value(QStringLiteral("endLine"), arguments.value(QStringLiteral("endLine"))));
    }
    return artifact;
}

// Runs a recorded read again, now, against the Library on disk (the
// filesystem is authoritative). The text is compared and dropped.
struct Reread
{
    QString state; // unchanged | modified | unavailable
    QString content;
};

Reread reread(CoreDatabase &database, const QVariantMap &record, const QVariantMap &artifact)
{
    const AITools::Definition *tool = AITools::findTool(record.value(QStringLiteral("toolId")).toString());
    const QString libraryId = artifact.value(QStringLiteral("libraryId")).toString();
    if (!tool || libraryId.isEmpty()) {
        return {QStringLiteral("unavailable"), {}};
    }
    try {
        AITools::Context context;
        context.database = &database;
        context.libraryId = libraryId;
        context.executionId = newId();
        context.cancelled = [] { return false; };
        const QVariantMap output = tool->run(tool->parse(record.value(QStringLiteral("input"))), context);
        const QString content = output.value(QStringLiteral("content")).toString();
        const bool same = JsonValues::sha256Hex(content.toUtf8()) == artifact.value(QStringLiteral("contentSha256")).toString();
        return {same ? QStringLiteral("unchanged") : QStringLiteral("modified"), content};
    } catch (const AITools::Input::InvalidInput &) {
        return {QStringLiteral("unavailable"), {}};
    } catch (const AITools::ToolError &) {
        return {QStringLiteral("unavailable"), {}};
    } catch (const std::exception &) {
        return {QStringLiteral("unavailable"), {}};
    }
}

QVariant arguments(const QString &text)
{
    bool ok = false;
    const QVariant parsed = JsonValues::parse(text.isEmpty() ? QStringLiteral("{}") : text, &ok);
    return ok ? parsed : QVariant(QVariantMap{{QStringLiteral("invalidJsonArguments"), text.left(500)}});
}

QVariantMap failure(const QString &tool, const QString &recordId, const QString &code, const QString &message)
{
    return {
        {QStringLiteral("ok"), false},
        {QStringLiteral("tool"), tool},
        {QStringLiteral("recordId"), recordId},
        {QStringLiteral("error"), QVariantMap{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}},
    };
}

QVariantMap mapRecord(const QVariantMap &row)
{
    const auto parsed = [](const QVariant &value) {
        return isNullish(value) ? QVariant::fromValue(nullptr) : JsonValues::parse(value.toString());
    };
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("attempt"), row.value(QStringLiteral("attempt")).toInt()},
        {QStringLiteral("round"), row.value(QStringLiteral("round")).toInt()},
        {QStringLiteral("callId"), row.value(QStringLiteral("call_id"))},
        {QStringLiteral("toolId"), row.value(QStringLiteral("tool_id"))},
        {QStringLiteral("permission"), row.value(QStringLiteral("permission"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("input"), parsed(row.value(QStringLiteral("input_json")))},
        {QStringLiteral("outputSummary"), parsed(row.value(QStringLiteral("output_summary_json")))},
        {QStringLiteral("outputSha256"), nullable(row.value(QStringLiteral("output_sha256")))},
        {QStringLiteral("errorCode"), nullable(row.value(QStringLiteral("error_code")))},
        {QStringLiteral("errorMessage"), nullable(row.value(QStringLiteral("error_message")))},
        {QStringLiteral("startedAt"), row.value(QStringLiteral("started_at"))},
        {QStringLiteral("completedAt"), nullable(row.value(QStringLiteral("completed_at")))},
        {QStringLiteral("durationMs"), nullable(row.value(QStringLiteral("duration_ms")))},
    };
}

void finishRecord(
    CoreDatabase &database,
    const QString &recordId,
    const QString &status,
    const QVariant &summary,
    const QString &sha,
    const QString &code,
    const QString &message,
    double durationMs
)
{
    database
        .prepare(QStringLiteral("UPDATE agent_task_tool_calls SET status = ?, output_summary_json = ?, output_sha256 = ?, "
                                "error_code = ?, error_message = ?, completed_at = %1, duration_ms = ? WHERE id = ?")
                     .arg(nowSql))
        .bind(1, status)
        .bind(2, summary.isValid() ? QVariant(JsonValues::toJsonString(summary)) : QVariant())
        .bind(3, sha.isEmpty() ? QVariant() : QVariant(sha))
        .bind(4, code.isEmpty() ? QVariant() : QVariant(code))
        .bind(5, message.isEmpty() ? QVariant() : QVariant(message.left(2000)))
        .bind(6, durationMs)
        .bind(7, recordId)
        .run();
}
}

namespace TaskExecutor
{
QVariantList toolsFor(CoreDatabase &database, const QVariantMap &task)
{
    QVariantList tools;
    QString why;

    for (const AITools::Definition &tool : AITools::definitions()) {
        if (!taskModes().contains(tool.executionMode)) {
            continue;
        }
        if (const auto grant = grantFor(database, task, tool.id, &why)) {
            tools.append(QVariantMap{
                {QStringLiteral("name"), tool.id},
                {QStringLiteral("description"), tool.description},
                {QStringLiteral("parameters"), tool.schema},
                {QStringLiteral("permission"), grant->permission},
            });
        }
    }

    if (grantFor(database, task, delegateTool, &why)) {
        tools.append(QVariantMap{
            {QStringLiteral("name"), delegateTool},
            {QStringLiteral("description"), HarnessRuns::delegateToolDescription()},
            {QStringLiteral("parameters"), HarnessRuns::delegateToolSchema()},
            {QStringLiteral("permission"), AgentPolicy::tasksDelegate},
        });
    }

    std::sort(tools.begin(), tools.end(), [](const QVariant &left, const QVariant &right) {
        return left.toMap().value(QStringLiteral("name")).toString() < right.toMap().value(QStringLiteral("name")).toString();
    });
    return tools;
}

int nextRound(CoreDatabase &database, const QString &taskId)
{
    return database.prepare(QStringLiteral("SELECT COALESCE(MAX(round), 0) + 1 FROM agent_task_tool_calls WHERE task_id = ?"))
        .bind(1, taskId)
        .scalar()
        .toInt();
}

QVariantMap execute(CoreDatabase &database, const QVariantMap &task, int round, const Call &call, const std::function<bool()> &cancelled)
{
    const QString taskId = task.value(QStringLiteral("id")).toString();
    const QString name = call.name.left(128);
    const QVariant input = arguments(call.arguments);
    const QString recordId = newId();
    QElapsedTimer timer;
    timer.start();
    LiveEvents::Step span(QStringLiteral("agents"), QStringLiteral("task-tool"), {
        {QStringLiteral("tool"), name.left(64)},
        {QStringLiteral("round"), round},
    });

    QString why;
    const auto grant = grantFor(database, task, name, &why);
    if (AgentTasks::requireTask(database, taskId).value(QStringLiteral("status")).toString() != TaskLifecycle::running) {
        why = QStringLiteral("The task is no longer running.");
    }

    database
        .prepare(QStringLiteral("INSERT INTO agent_task_tool_calls (id, task_id, attempt, round, call_id, tool_id, permission, status, input_json) "
                                "VALUES (?, ?, ?, ?, ?, ?, ?, 'running', ?)"))
        .bind(1, recordId)
        .bind(2, taskId)
        .bind(3, task.value(QStringLiteral("attempt")).toInt())
        .bind(4, round)
        .bind(5, call.callId.isEmpty() ? recordId : call.callId.left(128))
        .bind(6, name.isEmpty() ? QStringLiteral("(none)") : name)
        .bind(7, grant ? grant->permission : QString())
        .bind(8, JsonValues::toJsonString(input))
        .run();

    const QVariantMap identity{
        {QStringLiteral("recordId"), recordId},
        {QStringLiteral("callId"), call.callId.left(128)},
        {QStringLiteral("toolId"), name},
        {QStringLiteral("round"), round},
    };

    if (!grant || !why.isEmpty()) {
        finishRecord(database, recordId, QStringLiteral("refused"), {}, {}, QStringLiteral("permission_denied"), why, timer.nsecsElapsed() / 1e6);
        QVariantMap payload = identity;
        payload.insert(QStringLiteral("reason"), why);
        AgentTasks::recordEvent(database, taskId, QStringLiteral("tool.refused"), payload);
        span.done(0, {{QStringLiteral("errorCode"), QStringLiteral("permission_denied")}});
        return failure(name, recordId, QStringLiteral("permission_denied"), why);
    }

    AgentTasks::recordEvent(database, taskId, QStringLiteral("tool.started"), identity);

    QVariantMap output;
    QVariantMap summary;
    QString code;
    QString message;

    try {
        if (!grant->definition) {
            output = HarnessRuns::delegate(database, task, input, call.callId);
            summary = HarnessRuns::delegateSummary(output);
        } else {
            // The shared engine: the same parsing, policy, run, error and
            // cancellation rules as a chat; the record is this task's.
            AITools::Context context = contextFor(database, task);
            context.executionId = recordId;
            if (cancelled) {
                context.cancelled = cancelled;
            }
            TaskRecorder recorder;
            output = AITools::invoke(context, grant->definition->id, input, recorder);
            summary = recorder.summary;
        }
    } catch (const AITools::Input::InvalidInput &issue) {
        code = QStringLiteral("invalid_input");
        message = QStringLiteral("Invalid input: %1").arg(JsonValues::toJsonString(issue.issue).left(500));
    } catch (const AITools::ReadTools::ToolCancelled &) {
        code = QStringLiteral("cancelled");
        message = QStringLiteral("The tool was cancelled.");
    } catch (const AITools::ToolError &error) {
        code = error.code();
        message = error.message();
        // What to fix, in the message the model sees: the issues and a
        // valid example (invalid input), or the engine's recovery hints.
        QVariantMap details = error.details();
        details.remove(QStringLiteral("grantedPermissions"));
        if (!details.isEmpty()) {
            message += QStringLiteral(" ") + JsonValues::toJsonString(details).left(1500);
        }
    } catch (const CoreError &error) {
        code = error.details().value(QStringLiteral("code")).toString().isEmpty()
            ? QStringLiteral("execution_failed")
            : error.details().value(QStringLiteral("code")).toString();
        message = error.message();
    } catch (const std::exception &error) {
        code = QStringLiteral("execution_failed");
        message = QString::fromUtf8(error.what());
    }

    const double durationMs = std::round(timer.nsecsElapsed() / 1e3) / 1e3;

    if (!code.isEmpty()) {
        finishRecord(database, recordId, QStringLiteral("failed"), {}, {}, code, message, durationMs);
        QVariantMap payload = identity;
        payload.insert(QStringLiteral("errorCode"), code);
        payload.insert(QStringLiteral("durationMs"), durationMs);
        AgentTasks::recordEvent(database, taskId, QStringLiteral("tool.failed"), payload);
        span.done(0, {{QStringLiteral("errorCode"), code.left(32)}});
        return failure(name, recordId, code, message.isEmpty() ? QStringLiteral("The tool failed.") : message);
    }

    const QByteArray serialized = JsonValues::toJson(output);
    const QString sha = JsonValues::sha256Hex(serialized);
    // A read that retrieved text becomes an artifact: a scoped id, where
    // the text came from and the hash of exactly what the model was shown.
    // Never the text itself.
    QVariantMap artifact;
    if (grant->definition && isArtifactTool(name)) {
        artifact = artifactOf(recordId, task, input, output);
        summary.insert(QStringLiteral("artifact"), artifact);
    }
    finishRecord(database, recordId, QStringLiteral("completed"), summary, sha, {}, {}, durationMs);
    QVariantMap payload = identity;
    if (!artifact.isEmpty()) {
        payload.insert(QStringLiteral("artifactId"), artifact.value(QStringLiteral("id")));
        payload.insert(QStringLiteral("contentSha256"), artifact.value(QStringLiteral("contentSha256")));
    }
    payload.insert(QStringLiteral("outputSha256"), sha);
    payload.insert(QStringLiteral("outputBytes"), serialized.size());
    payload.insert(QStringLiteral("durationMs"), durationMs);
    AgentTasks::recordEvent(database, taskId, QStringLiteral("tool.completed"), payload);
    span.done(1, {{QStringLiteral("resultBytes"), serialized.size()}});

    QVariantMap response{
        {QStringLiteral("ok"), true},
        {QStringLiteral("tool"), name},
        {QStringLiteral("recordId"), recordId},
        {QStringLiteral("result"), output},
    };
    if (!artifact.isEmpty()) {
        response.insert(QStringLiteral("artifactId"), artifact.value(QStringLiteral("id")));
    }
    return response;
}

QVariantList records(CoreDatabase &database, const QString &taskId)
{
    QVariantList list;
    for (const QVariantMap &row :
         database
             .prepare(QStringLiteral("SELECT * FROM agent_task_tool_calls WHERE task_id = ? ORDER BY round ASC, started_at ASC, rowid ASC"))
             .bind(1, taskId)
             .all()) {
        list.append(mapRecord(row));
    }
    return list;
}

QVariantList recordsInScope(CoreDatabase &database, const QString &taskId)
{
    QVariantList list;
    for (const QVariantMap &row :
         database
             .prepare(QStringLiteral(
                 "WITH RECURSIVE below(id) AS (SELECT ? UNION ALL "
                 "SELECT t.id FROM agent_tasks t JOIN below b ON t.parent_task_id = b.id) "
                 "SELECT * FROM agent_task_tool_calls WHERE task_id IN (SELECT id FROM below) AND status = 'completed' "
                 "ORDER BY started_at ASC, rowid ASC"
             ))
             .bind(1, taskId)
             .all()) {
        QVariantMap record = mapRecord(row);
        record.insert(QStringLiteral("taskId"), row.value(QStringLiteral("task_id")));
        list.append(record);
    }
    return list;
}

QVariantMap provenance(CoreDatabase &database, const QString &taskId)
{
    const QVariantMap task = AgentTasks::requireTask(database, taskId);
    QVariantMap result = task.value(QStringLiteral("result")).toMap();
    const QVariantList all = records(database, taskId);
    const QVariantList scope = recordsInScope(database, taskId);

    // A claim matches only an exact, scoped id: an artifact id or record id
    // from this task or work it delegated, or a call id of this task's own.
    // Paths, names and look-alike strings never match.
    const auto match = [&](const QVariantMap &claim) -> std::optional<QVariantMap> {
        const QString ref = claim.value(QStringLiteral("ref")).toString().trimmed();
        for (const QVariant &item : scope) {
            const QVariantMap record = item.toMap();
            const QString artifactId = record.value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("artifact")).toMap().value(QStringLiteral("id")).toString();
            const bool own = record.value(QStringLiteral("taskId")).toString() == taskId;
            if ((!artifactId.isEmpty() && ref == artifactId) || ref == record.value(QStringLiteral("id")).toString()
                || (own && ref == record.value(QStringLiteral("callId")).toString())) {
                return record;
            }
        }
        return std::nullopt;
    };

    int supported = 0;
    int unsupported = 0;
    QVariantList artifacts;
    for (const QVariant &item : result.value(QStringLiteral("artifacts")).toList()) {
        QVariantMap claim = item.toMap();
        QVariantMap evidence{{QStringLiteral("interpretation"), QStringLiteral("model_claim")}};
        const auto record = match(claim);
        if (!record) {
            evidence.insert(QStringLiteral("level"), QStringLiteral("unsupported"));
            ++unsupported;
        } else {
            ++supported;
            evidence.insert(QStringLiteral("action"), QVariantMap{
                {QStringLiteral("recordId"), record->value(QStringLiteral("id"))},
                {QStringLiteral("taskId"), record->value(QStringLiteral("taskId"))},
                {QStringLiteral("toolId"), record->value(QStringLiteral("toolId"))},
                {QStringLiteral("outputSha256"), record->value(QStringLiteral("outputSha256"))},
            });
            const QVariantMap artifact = record->value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("artifact")).toMap();
            if (artifact.isEmpty()) {
                evidence.insert(QStringLiteral("level"), QStringLiteral("executor_action"));
            } else {
                evidence.insert(QStringLiteral("level"), QStringLiteral("executor_artifact"));
                QVariantMap checked = artifact;
                const Reread now = reread(database, *record, artifact);
                checked.insert(QStringLiteral("source"), now.state);
                // Deterministic checks the runtime can make on the claim.
                const QString excerpt = claim.value(QStringLiteral("excerpt")).toString();
                QString excerptCheck = QStringLiteral("none_given");
                if (!excerpt.trimmed().isEmpty()) {
                    excerptCheck = now.state != QStringLiteral("unchanged")
                        ? QStringLiteral("not_checked")
                        : normalized(now.content).contains(normalized(excerpt)) ? QStringLiteral("found")
                                                                               : QStringLiteral("not_found");
                }
                checked.insert(QStringLiteral("excerpt"), excerptCheck);
                evidence.insert(QStringLiteral("artifact"), checked);
            }
        }
        claim.insert(QStringLiteral("evidence"), evidence);
        artifacts.append(claim);
    }
    if (!result.isEmpty()) {
        result.insert(QStringLiteral("artifacts"), artifacts);
    }

    // The model's own checks stay claims; the record list says what ran.
    QVariantList verification;
    for (const QVariant &item : result.value(QStringLiteral("verification")).toList()) {
        QVariantMap check = item.toMap();
        check.insert(QStringLiteral("evidence"), QVariantMap{{QStringLiteral("interpretation"), QStringLiteral("model_claim")}});
        verification.append(check);
    }
    if (!result.isEmpty()) {
        result.insert(QStringLiteral("verification"), verification);
    }

    return {
        {QStringLiteral("result"), result.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(result)},
        {QStringLiteral("executorRecords"), all},
        {QStringLiteral("supportedArtifacts"), supported},
        {QStringLiteral("unsupportedArtifacts"), unsupported},
    };
}

QString progress(CoreDatabase &database, const QString &taskId)
{
    QStringList lines;
    for (const QVariant &item : records(database, taskId)) {
        const QVariantMap record = item.toMap();
        const QVariantMap summary = record.value(QStringLiteral("outputSummary")).toMap();
        const QVariantMap artifact = summary.value(QStringLiteral("artifact")).toMap();
        QString line = QStringLiteral("- attempt %1, round %2: %3(%4) %5")
                           .arg(record.value(QStringLiteral("attempt")).toInt())
                           .arg(record.value(QStringLiteral("round")).toInt())
                           .arg(record.value(QStringLiteral("toolId")).toString(),
                                JsonValues::toJsonString(record.value(QStringLiteral("input"))).left(300),
                                record.value(QStringLiteral("status")).toString());
        if (!artifact.isEmpty()) {
            line += QStringLiteral(", artifact %1 (%2, content sha256 %3)")
                        .arg(artifact.value(QStringLiteral("id")).toString(), artifact.value(QStringLiteral("relativePath")).toString(),
                             artifact.value(QStringLiteral("contentSha256")).toString().left(16));
        } else if (summary.contains(QStringLiteral("taskId"))) {
            line += QStringLiteral(", task %1").arg(summary.value(QStringLiteral("taskId")).toString());
        } else if (!record.value(QStringLiteral("errorCode")).toString().isEmpty()) {
            line += QStringLiteral(" (%1)").arg(record.value(QStringLiteral("errorCode")).toString());
        }
        // A command's call "completes" when the job starts. Say what the job
        // itself did, from its row: after a crash it is interrupted, with
        // an unknown outcome, and must not read as done.
        const QString jobId = summary.value(QStringLiteral("jobId")).toString();
        if (!jobId.isEmpty()) {
            const QVariantMap job = CommandJobs::job(database, jobId);
            if (!job.isEmpty()) {
                line += QStringLiteral("; command %1").arg(job.value(QStringLiteral("status")).toString());
                if (job.contains(QStringLiteral("exitCode")) && !job.value(QStringLiteral("exitCode")).isNull()) {
                    line += QStringLiteral(", exit code %1").arg(job.value(QStringLiteral("exitCode")).toInt());
                }
                const QString note = job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("note")).toString();
                if (!note.isEmpty()) {
                    line += QStringLiteral(" (%1)").arg(note);
                }
            }
        }
        lines.append(line);
    }
    return lines.join(QLatin1Char('\n'));
}
}
