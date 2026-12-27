#include "ai_tools.h"
#include "ai_tools_definition.h"
#include "ai_tools_input.h"
#include "ai_tools_read.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Support/core_values.h"
#include "Core/Support/js_compat.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QElapsedTimer>
#include <cmath>
#include <optional>

// The executor: validates input, enforces permissions, runs the tool's
// handler, translates failures and cancellation into ToolErrors, records
// ai_tool_executions and emits the tool.* lifecycle events. Tool
// definitions live with their families (see ai_tools_definition.h).
using namespace CoreValues;
using AITools::Context;
using AITools::Definition;
using AITools::ToolError;
using AITools::Input::InvalidInput;
using AITools::ReadTools::ToolCancelled;

namespace
{
const QString nowSql = QStringLiteral("strftime('%Y-%m-%dT%H:%M:%fZ', 'now')");

// ---- ai_tool_executions ----

const QString executionSelect = QStringLiteral(
    "SELECT id, run_id, tool_id, permission_level, status, input_json, output_json, error_code, error_message, "
    "requested_at, started_at, completed_at, duration_ms FROM ai_tool_executions "
);

QVariant parseStoredJson(const QVariant &value)
{
    if (isNullish(value)) {
        return QVariant::fromValue(nullptr);
    }

    bool ok = false;
    const QVariant parsed = JsonValues::parse(value.toString(), &ok);
    return ok ? parsed : QVariant::fromValue(nullptr);
}

QVariantMap mapExecution(const QVariantMap &row)
{
    return {
        {QStringLiteral("id"), row.value(QStringLiteral("id"))},
        {QStringLiteral("runId"), row.value(QStringLiteral("run_id"))},
        {QStringLiteral("toolId"), row.value(QStringLiteral("tool_id"))},
        {QStringLiteral("permission"), row.value(QStringLiteral("permission_level"))},
        {QStringLiteral("status"), row.value(QStringLiteral("status"))},
        {QStringLiteral("input"), parseStoredJson(row.value(QStringLiteral("input_json")))},
        {QStringLiteral("output"), parseStoredJson(row.value(QStringLiteral("output_json")))},
        {QStringLiteral("errorCode"), nullable(row.value(QStringLiteral("error_code")))},
        {QStringLiteral("errorMessage"), nullable(row.value(QStringLiteral("error_message")))},
        {QStringLiteral("requestedAt"), row.value(QStringLiteral("requested_at"))},
        {QStringLiteral("startedAt"), nullable(row.value(QStringLiteral("started_at")))},
        {QStringLiteral("completedAt"), nullable(row.value(QStringLiteral("completed_at")))},
        {QStringLiteral("durationMs"), nullable(row.value(QStringLiteral("duration_ms")))},
    };
}

QVariantMap requireExecution(CoreDatabase &database, const QString &executionId)
{
    const auto row = database.prepare(executionSelect + QStringLiteral("WHERE id = ?")).bind(1, executionId).one();

    if (!row) {
        throw CoreError(QStringLiteral("AI tool execution %1 could not be loaded.").arg(executionId));
    }

    return mapExecution(*row);
}

QString serialized(const QVariant &value)
{
    return value.isValid() ? JsonValues::toJsonString(value) : QStringLiteral("null");
}

double elapsedMs(const QElapsedTimer &timer)
{
    return std::round(timer.nsecsElapsed() / 1000.0) / 1000.0;
}

void finishFailed(Context &context, const Definition &tool, const ToolError &error, double durationMs)
{
    CoreDatabase &database = *context.database;
    const bool cancelled = error.code() == QStringLiteral("cancelled");
    database
        .prepare(QStringLiteral(
            "UPDATE ai_tool_executions SET status = ?, error_code = ?, error_message = ?, completed_at = %1, duration_ms = ? "
            "WHERE id = ? AND status IN ('requested', 'running')"
        ).arg(nowSql))
        .bind(1, cancelled ? QStringLiteral("cancelled") : QStringLiteral("failed"))
        .bind(2, error.code())
        .bind(3, error.message())
        .bind(4, durationMs)
        .bind(5, context.executionId)
        .run();

    if (database.changes() != 1) {
        throw CoreError(QStringLiteral("AI tool execution %1 could not be finalized.").arg(context.executionId));
    }

    if (context.emitEvent) {
        context.emitEvent(cancelled ? QStringLiteral("tool.cancelled") : QStringLiteral("tool.failed"), {
            {QStringLiteral("executionId"), context.executionId},
            {QStringLiteral("toolId"), tool.id},
            {QStringLiteral("errorCode"), error.code()},
            {QStringLiteral("message"), error.message()},
            {QStringLiteral("durationMs"), durationMs},
        });
    }
}

QVariantMap safeSummary(QVariantMap (*summarize)(const QVariantMap &), const QVariantMap &value)
{
    try {
        return summarize ? summarize(value) : QVariantMap();
    } catch (...) {
        return {{QStringLiteral("summaryUnavailable"), true}};
    }
}
}

namespace
{
// The chat's recorder: ai_tool_executions and the run's tool.* events, as
// the chat has always recorded them (the contract snapshot pins both).
class ChatRecorder final : public AITools::Recorder
{
public:
    explicit ChatRecorder(Context &context)
        : m_context(context)
    {
    }

    QString requested(const QString &toolId, const QString &permission, const QString &mode, const QVariant &rawInput) override
    {
        m_toolId = toolId;
        m_context.executionId = newId();
        m_context.database
            ->prepare(QStringLiteral(
                "INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, status, input_json) "
                "VALUES (?, ?, ?, ?, 'requested', ?)"
            ))
            .bind(1, m_context.executionId)
            .bind(2, m_context.runId)
            .bind(3, toolId)
            .bind(4, permission)
            .bind(5, serialized(rawInput))
            .run();
        const Definition *tool = AITools::findTool(toolId);
        if (m_context.emitEvent) {
            m_context.emitEvent(QStringLiteral("tool.requested"), {
                {QStringLiteral("executionId"), m_context.executionId},
                {QStringLiteral("toolId"), toolId},
                {QStringLiteral("toolName"), tool ? tool->name : toolId},
                {QStringLiteral("permission"), permission},
                {QStringLiteral("executionMode"), mode},
            });
        }
        m_permission = permission;
        m_mode = mode;
        return m_context.executionId;
    }

    void started(const QVariantMap &inputSummary) override
    {
        CoreDatabase &database = *m_context.database;
        database
            .prepare(QStringLiteral(
                "UPDATE ai_tool_executions SET status = 'running', started_at = %1 WHERE id = ? AND status = 'requested'"
            ).arg(nowSql))
            .bind(1, m_context.executionId)
            .run();

        if (database.changes() != 1) {
            throw CoreError(QStringLiteral("AI tool execution %1 could not be started.").arg(m_context.executionId));
        }

        const Definition *tool = AITools::findTool(m_toolId);
        if (m_context.emitEvent) {
            m_context.emitEvent(QStringLiteral("tool.started"), {
                {QStringLiteral("executionId"), m_context.executionId},
                {QStringLiteral("toolId"), m_toolId},
                {QStringLiteral("toolName"), tool ? tool->name : m_toolId},
                {QStringLiteral("permission"), m_permission},
                {QStringLiteral("executionMode"), m_mode},
                {QStringLiteral("input"), inputSummary},
            });
        }
    }

    void completed(const QVariantMap &output, const QVariantMap &outputSummary, double durationMs) override
    {
        CoreDatabase &database = *m_context.database;
        database
            .prepare(QStringLiteral(
                "UPDATE ai_tool_executions SET status = 'completed', output_json = ?, error_code = NULL, error_message = NULL, "
                "completed_at = %1, duration_ms = ? WHERE id = ? AND status = 'running'"
            ).arg(nowSql))
            .bind(1, serialized(output))
            .bind(2, durationMs)
            .bind(3, m_context.executionId)
            .run();

        if (database.changes() != 1) {
            throw CoreError(QStringLiteral("AI tool execution %1 could not be completed.").arg(m_context.executionId));
        }

        const Definition *tool = AITools::findTool(m_toolId);
        if (m_context.emitEvent) {
            m_context.emitEvent(QStringLiteral("tool.completed"), {
                {QStringLiteral("executionId"), m_context.executionId},
                {QStringLiteral("toolId"), m_toolId},
                {QStringLiteral("toolName"), tool ? tool->name : m_toolId},
                {QStringLiteral("durationMs"), durationMs},
                {QStringLiteral("output"), outputSummary},
            });
        }
    }

    void failed(const ToolError &error, double durationMs) override
    {
        const Definition *tool = AITools::findTool(m_toolId);
        if (tool) {
            finishFailed(m_context, *tool, error, durationMs);
        }
    }

private:
    Context &m_context;
    QString m_toolId;
    QString m_permission;
    QString m_mode;
};
}

namespace AITools
{
std::optional<ToolError> authorize(const QString &toolId, const Context &context)
{
    const Definition *tool = findTool(toolId);
    if (!tool) {
        return ToolError(QStringLiteral("tool_not_found"), QStringLiteral("AI tool \"%1\" is not registered.").arg(toolId));
    }

    // The Agent's own permissions decide, never the tool's risk level alone:
    // a person sees and changes them in the agent editor.
    const auto needed = AITools::requiredAgentPermission(tool->id);

    if (!needed || (!needed->isEmpty() && !context.grantedPermissions.contains(*needed))) {
        const QString message = needed
            ? QStringLiteral("This agent lacks the \"%1\" permission (%2), which AI tool \"%3\" needs. Turn it on under Permissions in the agent editor.")
                  .arg(AgentPolicy::permissionTitle(*needed), *needed, tool->id)
            : QStringLiteral("AI tool \"%1\" isn't tied to any agent permission, so Archivist refuses it.").arg(tool->id);
        return ToolError(
            QStringLiteral("permission_denied"),
            message,
            {
                {QStringLiteral("requiredPermission"), needed.value_or(QString())},
                {QStringLiteral("grantedPermissions"), QVariant(context.grantedPermissions)},
            }
        );
    }

    // The permission says the Agent may work in the Studio; this says which
    // conversation is the Studio's. Another chat never reaches the draft.
    if (tool->executionMode == AITools::studioMode && !context.studio) {
        return ToolError(
            QStringLiteral("permission_denied"),
            QStringLiteral("AI tool \"%1\" only works in the Studio's own conversation. Open the Studio and ask there.").arg(tool->id),
            {{QStringLiteral("requiredConversation"), QStringLiteral("studio")}}
        );
    }

    // What this kind of caller may run at all (a task never arranges the
    // person's workspace, for instance), whatever its permissions.
    if (!context.allowedModes.isEmpty() && !context.allowedModes.contains(tool->executionMode)) {
        return ToolError(
            QStringLiteral("permission_denied"),
            QStringLiteral("AI tool \"%1\" isn't available to a %2.").arg(tool->id, context.consumer == QStringLiteral("task") ? QStringLiteral("delegated task") : context.consumer),
            {{QStringLiteral("consumer"), context.consumer}, {QStringLiteral("executionMode"), tool->executionMode}}
        );
    }

    return std::nullopt;
}

QVariantMap invoke(Context &context, const QString &toolId, const QVariant &input, Recorder &recorder)
{
    const Definition *found = findTool(toolId);

    if (!found) {
        throw ToolError(QStringLiteral("tool_not_found"), QStringLiteral("AI tool \"%1\" is not registered.").arg(toolId));
    }

    const Definition &tool = *found;
    context.toolId = tool.id;
    QElapsedTimer timer;
    timer.start();
    recorder.requested(tool.id, tool.permission, tool.executionMode, input);

    QVariantMap parsed;

    try {
        parsed = tool.parse(input);
    } catch (const InvalidInput &issue) {
        QVariantMap details{{QStringLiteral("issues"), QVariantList{issue.issue}}};
        // A valid call to copy, so a model can correct itself in one round.
        if (!tool.traits.example.isEmpty()) {
            details.insert(QStringLiteral("example"), tool.traits.example);
        }
        const ToolError error(
            QStringLiteral("invalid_input"),
            QStringLiteral("AI tool \"%1\" received invalid input.").arg(tool.id),
            details
        );
        recorder.failed(error, elapsedMs(timer));
        throw error;
    }

    if (const auto refused = authorize(tool.id, context)) {
        recorder.failed(*refused, elapsedMs(timer));
        throw *refused;
    }

    recorder.started(safeSummary(tool.summarizeInput, parsed));

    std::optional<ToolError> failure;
    QVariantMap output;

    try {
        output = tool.run(parsed, context);

        if (context.cancelled && context.cancelled()) {
            throw ToolCancelled{};
        }
    } catch (const ToolCancelled &) {
        failure.emplace(QStringLiteral("cancelled"), QStringLiteral("The AI tool was cancelled."));
    } catch (const ToolError &error) {
        failure = error;
    } catch (const CoreError &error) {
        failure.emplace(
            QStringLiteral("execution_failed"),
            JsCompat::isBlank(error.message()) ? QStringLiteral("The AI tool failed unexpectedly.") : error.message(),
            error.details()
        );
    } catch (const std::exception &error) {
        const QString message = QString::fromUtf8(error.what());
        failure.emplace(
            QStringLiteral("execution_failed"),
            JsCompat::isBlank(message) ? QStringLiteral("The AI tool failed unexpectedly.") : message
        );
    }

    if (failure && context.cancelled && context.cancelled()) {
        failure.emplace(QStringLiteral("cancelled"), QStringLiteral("The AI tool was cancelled."));
    }

    if (failure) {
        recorder.failed(*failure, elapsedMs(timer));
        throw *failure;
    }

    recorder.completed(output, safeSummary(tool.summarizeOutput, output), elapsedMs(timer));
    return output;
}

QVariantMap execute(Context context, const QString &toolId, const QVariant &input)
{
    if (!findTool(toolId)) {
        throw ToolError(QStringLiteral("tool_not_found"), QStringLiteral("AI tool \"%1\" is not registered.").arg(toolId));
    }

    ChatRecorder recorder(context);
    const QVariantMap output = invoke(context, toolId, input, recorder);
    QVariantMap execution = requireExecution(*context.database, context.executionId);
    execution.insert(QStringLiteral("output"), output);
    return execution;
}

QVariantList executionsByRun(CoreDatabase &database, const QString &runId)
{
    QVariantList result;

    for (const QVariantMap &row :
         database.prepare(executionSelect + QStringLiteral("WHERE run_id = ? ORDER BY requested_at ASC, rowid ASC")).bind(1, runId).all()) {
        result.append(mapExecution(row));
    }

    return result;
}
}
