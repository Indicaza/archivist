#include "task_executor.h"

#include "agent_tasks.h"
#include "harness_runs.h"
#include "task_lifecycle.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/AI/ai_tools_read.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QElapsedTimer>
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

struct Grant
{
    QString permission;
    const AITools::Definition *definition = nullptr; // null for agents_delegate
};

// Why `name` isn't available to this task, or the grant when it is.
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
    if (!tool || !isLibraryRead(*tool)) {
        *why = QStringLiteral("\"%1\" isn't a tool tasks can use.").arg(name);
        return std::nullopt;
    }
    if (!granted.contains(AgentPolicy::libraryRead)) {
        *why = QStringLiteral("This task may not read Libraries (library.read).");
        return std::nullopt;
    }
    if (!hasLibrary(task)) {
        *why = QStringLiteral("This task has no Library in its memory scope.");
        return std::nullopt;
    }
    return Grant{AgentPolicy::libraryRead, tool};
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
        if (isLibraryRead(tool) && grantFor(database, task, tool.id, &why)) {
            tools.append(QVariantMap{
                {QStringLiteral("name"), tool.id},
                {QStringLiteral("description"), tool.description},
                {QStringLiteral("parameters"), tool.schema},
                {QStringLiteral("permission"), AgentPolicy::libraryRead},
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
            const AITools::Definition &tool = *grant->definition;
            AITools::Context context;
            context.database = &database;
            context.libraryId = task.value(QStringLiteral("libraryId")).toString();
            context.executionId = recordId;
            context.cancelled = cancelled ? cancelled : [] { return false; };
            const QVariantMap parsed = tool.parse(input);
            output = tool.run(parsed, context);
            summary = tool.summarizeOutput ? tool.summarizeOutput(output) : QVariantMap{};
            if (context.cancelled()) {
                throw AITools::ReadTools::ToolCancelled{};
            }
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
    finishRecord(database, recordId, QStringLiteral("completed"), summary, sha, {}, {}, durationMs);
    QVariantMap payload = identity;
    payload.insert(QStringLiteral("outputSha256"), sha);
    payload.insert(QStringLiteral("outputBytes"), serialized.size());
    payload.insert(QStringLiteral("durationMs"), durationMs);
    AgentTasks::recordEvent(database, taskId, QStringLiteral("tool.completed"), payload);
    span.done(1, {{QStringLiteral("resultBytes"), serialized.size()}});

    return {
        {QStringLiteral("ok"), true},
        {QStringLiteral("tool"), name},
        {QStringLiteral("recordId"), recordId},
        {QStringLiteral("result"), output},
    };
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

QVariantMap provenance(CoreDatabase &database, const QString &taskId)
{
    const QVariantMap task = AgentTasks::requireTask(database, taskId);
    QVariantMap result = task.value(QStringLiteral("result")).toMap();
    const QVariantList all = records(database, taskId);

    QVariantList completed;
    for (const QVariant &item : all) {
        if (item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("completed")) {
            completed.append(item);
        }
    }

    const auto match = [&](const QVariantMap &artifact) -> std::optional<QVariantMap> {
        const QString kind = artifact.value(QStringLiteral("kind")).toString();
        const QString ref = artifact.value(QStringLiteral("ref")).toString().trimmed();
        for (const QVariant &item : completed) {
            const QVariantMap record = item.toMap();
            if (kind == QStringLiteral("tool_call")
                && (ref == record.value(QStringLiteral("callId")).toString() || ref == record.value(QStringLiteral("id")).toString())) {
                return record;
            }
            const QString path = record.value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("relativePath")).toString();
            if (!path.isEmpty() && record.value(QStringLiteral("toolId")).toString().startsWith(QStringLiteral("read_file"))
                && (ref == path || ref.endsWith(QLatin1Char('/') + path))) {
                return record;
            }
        }
        return std::nullopt;
    };

    int verified = 0;
    int asserted = 0;
    QVariantList artifacts;
    for (const QVariant &item : result.value(QStringLiteral("artifacts")).toList()) {
        QVariantMap artifact = item.toMap();
        if (const auto record = match(artifact)) {
            artifact.insert(QStringLiteral("provenance"), QStringLiteral("executor"));
            artifact.insert(QStringLiteral("recordId"), record->value(QStringLiteral("id")));
            artifact.insert(QStringLiteral("toolId"), record->value(QStringLiteral("toolId")));
            artifact.insert(QStringLiteral("outputSha256"), record->value(QStringLiteral("outputSha256")));
            ++verified;
        } else {
            artifact.insert(QStringLiteral("provenance"), QStringLiteral("asserted"));
            ++asserted;
        }
        artifacts.append(artifact);
    }
    if (!result.isEmpty()) {
        result.insert(QStringLiteral("artifacts"), artifacts);
    }

    // A check the model says passed is backed only when the executor ran
    // something for this task; the record list says what.
    QVariantList verification;
    for (const QVariant &item : result.value(QStringLiteral("verification")).toList()) {
        QVariantMap check = item.toMap();
        check.insert(QStringLiteral("provenance"), completed.isEmpty() ? QStringLiteral("asserted") : QStringLiteral("asserted_with_executor_records"));
        verification.append(check);
    }
    if (!result.isEmpty()) {
        result.insert(QStringLiteral("verification"), verification);
    }

    return {
        {QStringLiteral("result"), result.isEmpty() ? QVariant::fromValue(nullptr) : QVariant(result)},
        {QStringLiteral("executorRecords"), all},
        {QStringLiteral("verifiedArtifacts"), verified},
        {QStringLiteral("assertedArtifacts"), asserted},
    };
}
}
