#include "improvement_tools.h"

#include "improvement_store.h"
#include "quartermaster.h"
#include "toolsmith.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/AI/ai_tools_input.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/core_error.h"

namespace ImprovementTools
{
namespace
{
using namespace AITools::Input;
using AITools::Context;
using AITools::Definition;
using AITools::ToolError;

CoreDatabase &databaseOf(Context &context)
{
    if (!context.database) {
        throw ToolError(QStringLiteral("execution_failed"), QStringLiteral("No database for this run."));
    }
    return *context.database;
}

// Who is asking, from the run's own record (never from the model).
QString requester(Context &context)
{
    CoreDatabase &database = databaseOf(context);
    if (!context.taskId.isEmpty()) {
        const auto agent = database.prepare(QStringLiteral("SELECT agent_id FROM agent_tasks WHERE id = ?")).bind(1, context.taskId).scalar();
        return QStringLiteral("agent:%1 (task %2)").arg(agent.toString(), context.taskId);
    }
    const auto agent = database.prepare(QStringLiteral("SELECT agent_id FROM ai_runs WHERE id = ?")).bind(1, context.runId).scalar();
    return QStringLiteral("agent:%1 (reply %2)").arg(agent.toString(), context.runId);
}

// The run's own failed calls: what the executor recorded, not what the
// model says happened.
QVariantList executorEvidence(Context &context)
{
    CoreDatabase &database = databaseOf(context);
    QVariantList evidence;
    const QString sql = context.taskId.isEmpty()
                            ? QStringLiteral("SELECT tool_id, error_code, error_message FROM ai_tool_executions WHERE run_id = ? AND status = 'failed' ORDER BY rowid DESC LIMIT 5")
                            : QStringLiteral("SELECT tool_id, error_code, error_message FROM agent_task_tool_calls WHERE task_id = ? AND status IN ('failed', 'refused') "
                                             "ORDER BY rowid DESC LIMIT 5");
    for (const QVariantMap &row : database.prepare(sql).bind(1, context.taskId.isEmpty() ? context.runId : context.taskId).all()) {
        evidence.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("tool-call")},
                                    {QStringLiteral("tool"), row.value(QStringLiteral("tool_id"))},
                                    {QStringLiteral("error"), row.value(QStringLiteral("error_code"))},
                                    {QStringLiteral("message"), row.value(QStringLiteral("error_message")).toString().left(300)},
                                    {QStringLiteral("run"), context.taskId.isEmpty() ? context.runId : context.taskId}});
    }
    return evidence;
}

QVariantMap parseRequest(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("kind"), QStringLiteral("subject"), QStringLiteral("title"), QStringLiteral("outcome"),
                                                 QStringLiteral("limitation"), QStringLiteral("alternatives"), QStringLiteral("suggestion"), QStringLiteral("benefit")});
    QVariantMap out{
        {QStringLiteral("kind"), enumField(map, QStringLiteral("kind"), ImprovementStore::requestKinds)},
        {QStringLiteral("title"), stringField(map, QStringLiteral("title"), 3, 160, true)},
        {QStringLiteral("outcome"), stringField(map, QStringLiteral("outcome"), 3, 2000, true)},
        {QStringLiteral("limitation"), stringField(map, QStringLiteral("limitation"), 3, 2000, true)},
    };
    for (const QString &key : {QStringLiteral("subject"), QStringLiteral("alternatives"), QStringLiteral("suggestion"), QStringLiteral("benefit")}) {
        out.insert(key, stringField(map, key, 0, key == QStringLiteral("subject") ? 120 : 2000, true, QString()));
    }
    return out;
}

QVariantMap fileRequest(const QVariantMap &input, Context &context)
{
    QVariantMap request = input;
    request.insert(QStringLiteral("requestedBy"), requester(context));
    request.insert(QStringLiteral("evidence"), executorEvidence(context));
    try {
        const QVariantMap filed = ImprovementStore::fileRequest(databaseOf(context), request);
        const QVariantMap stored = filed.value(QStringLiteral("request")).toMap();
        return {{QStringLiteral("id"), stored.value(QStringLiteral("id"))},
                {QStringLiteral("status"), stored.value(QStringLiteral("status"))},
                {QStringLiteral("duplicate"), filed.value(QStringLiteral("duplicate"))},
                {QStringLiteral("occurrences"), stored.value(QStringLiteral("occurrences"))},
                {QStringLiteral("evidenceAttached"), stored.value(QStringLiteral("evidence")).toList().size()},
                {QStringLiteral("next"), QStringLiteral("A person reviews requests; carry on with what you can do now.")}};
    } catch (const CoreError &error) {
        throw ToolError(QStringLiteral("invalid_input"), error.message());
    }
}

QVariantMap parseReview(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("days")});
    return {{QStringLiteral("days"), intField(map, QStringLiteral("days"), 1, 365, 30)}};
}

QVariantMap review(const QVariantMap &input, Context &context)
{
    Quartermaster::Options options;
    options.days = input.value(QStringLiteral("days")).toInt();
    const QVariantMap report = Quartermaster::review(databaseOf(context), options);
    QVariantList findings;
    for (const QVariant &item : report.value(QStringLiteral("findings")).toList()) {
        const QVariantMap finding = item.toMap();
        if (finding.value(QStringLiteral("status")).toString() == QStringLiteral("dismissed") || findings.size() >= 12) {
            continue;
        }
        findings.append(QVariantMap{{QStringLiteral("id"), finding.value(QStringLiteral("id"))}, {QStringLiteral("kind"), finding.value(QStringLiteral("kind"))},
                                    {QStringLiteral("subject"), finding.value(QStringLiteral("subject"))}, {QStringLiteral("severity"), finding.value(QStringLiteral("severity"))},
                                    {QStringLiteral("status"), finding.value(QStringLiteral("status"))}, {QStringLiteral("title"), finding.value(QStringLiteral("title"))},
                                    {QStringLiteral("detail"), finding.value(QStringLiteral("detail"))}});
    }
    QVariantList requests;
    for (const QVariant &item : ImprovementStore::requests(databaseOf(context))) {
        const QVariantMap request = item.toMap();
        const QString status = request.value(QStringLiteral("status")).toString();
        if (status == QStringLiteral("declined") || status == QStringLiteral("withdrawn") || status == QStringLiteral("promoted") || requests.size() >= 12) {
            continue;
        }
        requests.append(QVariantMap{{QStringLiteral("id"), request.value(QStringLiteral("id"))}, {QStringLiteral("kind"), request.value(QStringLiteral("kind"))},
                                    {QStringLiteral("subject"), request.value(QStringLiteral("subject"))}, {QStringLiteral("title"), request.value(QStringLiteral("title"))},
                                    {QStringLiteral("status"), status}, {QStringLiteral("occurrences"), request.value(QStringLiteral("occurrences"))}});
    }
    return {{QStringLiteral("coverage"), report.value(QStringLiteral("coverage"))},
            {QStringLiteral("findings"), findings},
            {QStringLiteral("insufficient"), report.value(QStringLiteral("insufficient"))},
            {QStringLiteral("requests"), requests}};
}

QVariantMap parseCandidate(const QVariant &input)
{
    const QVariantMap map = strictObject(input, {QStringLiteral("requestId"), QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("instructions")});
    return {{QStringLiteral("requestId"), stringField(map, QStringLiteral("requestId"), 36, 36, true)},
            {QStringLiteral("name"), stringField(map, QStringLiteral("name"), 1, 64, true)},
            {QStringLiteral("description"), stringField(map, QStringLiteral("description"), 10, 1024, true)},
            {QStringLiteral("instructions"), stringField(map, QStringLiteral("instructions"), 20, 20000, false)}};
}

QVariantMap writeCandidate(const QVariantMap &input, Context &context)
{
    try {
        const QVariantMap request = Toolsmith::proposeSkill(databaseOf(context), Lab::Records::defaultRoot(), input.value(QStringLiteral("requestId")).toString(),
                                                            input.value(QStringLiteral("name")).toString(), input.value(QStringLiteral("description")).toString(),
                                                            input.value(QStringLiteral("instructions")).toString());
        const QVariantMap candidate = request.value(QStringLiteral("candidate")).toMap();
        // The experiment a person (or an Agent with lab.experiment) runs to
        // evaluate it, with free engines only.
        const QString experiment = Lab::writeYaml(Toolsmith::experimentFor(request, {}));
        return {{QStringLiteral("requestId"), request.value(QStringLiteral("id"))}, {QStringLiteral("status"), request.value(QStringLiteral("status"))},
                {QStringLiteral("candidate"), QVariantMap{{QStringLiteral("name"), candidate.value(QStringLiteral("name"))}, {QStringLiteral("version"), candidate.value(QStringLiteral("version"))},
                                                          {QStringLiteral("hash"), candidate.value(QStringLiteral("hash"))}, {QStringLiteral("warnings"), candidate.value(QStringLiteral("warnings"))}}},
                {QStringLiteral("experiment"), experiment},
                {QStringLiteral("next"), QStringLiteral("The candidate isn't active. A person evaluates it from Tools and Skills (or an Agent with lab.experiment starts this experiment with lab_start); the result reaches the request from the Lab's records, and only a person promotes it.")}};
    } catch (const CoreError &error) {
        throw ToolError(QStringLiteral("invalid_input"), error.message());
    }
}

QList<Definition> capabilityTools()
{
    QList<Definition> tools;
    tools.append({
        QStringLiteral("capability_request"), QStringLiteral("Request a Capability"),
        QStringLiteral("Ask for a new or better skill, tool or integration when one you need is missing or keeps failing. A person reviews it; your failed calls "
                       "in this reply are attached as evidence. It doesn't change what you can do now."),
        AITools::safeLocalMutationPermission, AITools::requestsMode,
        objectSchema({{QStringLiteral("kind"), enumSchema(ImprovementStore::requestKinds)},
                      {QStringLiteral("subject"), stringSchema(0, 120, QStringLiteral("The tool or skill it is about, if any."))},
                      {QStringLiteral("title"), stringSchema(3, 160)},
                      {QStringLiteral("outcome"), stringSchema(3, 2000, QStringLiteral("What you were trying to get done."))},
                      {QStringLiteral("limitation"), stringSchema(3, 2000, QStringLiteral("What stopped you."))},
                      {QStringLiteral("alternatives"), stringSchema(0, 2000, QStringLiteral("What you tried instead."))},
                      {QStringLiteral("suggestion"), stringSchema(0, 2000)},
                      {QStringLiteral("benefit"), stringSchema(0, 2000)}},
                     {QStringLiteral("kind"), QStringLiteral("title"), QStringLiteral("outcome"), QStringLiteral("limitation")}),
        parseRequest, fileRequest, [](const QVariantMap &input) { return pick(input, {QStringLiteral("kind"), QStringLiteral("subject"), QStringLiteral("title")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("id"), QStringLiteral("duplicate"), QStringLiteral("occurrences")}); },
    });
    tools.append({
        QStringLiteral("quartermaster_review"), QStringLiteral("Review Capability Health"),
        QStringLiteral("Findings about tools and skills from Archivist's own execution records (failure rates, invalid arguments, repeated calls, slow tools, "
                       "unused skills), with evidence, and the open improvement requests."),
        AITools::safeLocalMutationPermission, AITools::toolsmithMode, objectSchema({{QStringLiteral("days"), integerSchema(1, 365)}}, {}), parseReview, review,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("days")}); },
        [](const QVariantMap &output) { return QVariantMap{{QStringLiteral("findings"), output.value(QStringLiteral("findings")).toList().size()}}; },
    });
    tools.append({
        QStringLiteral("toolsmith_skill_candidate"), QStringLiteral("Write Candidate Skill"),
        QStringLiteral("Write the candidate skill (SKILL.md body) for a skill request a person approved. It stays inactive until it is evaluated and promoted. "
                       "An improvement is named like <skill>-v2."),
        AITools::safeLocalMutationPermission, AITools::toolsmithMode,
        objectSchema({{QStringLiteral("requestId"), stringSchema(36, 36)},
                      {QStringLiteral("name"), stringSchema(1, 64, QStringLiteral("lowercase-with-hyphens"))},
                      {QStringLiteral("description"), stringSchema(10, 1024, QStringLiteral("What it does and when to use it, one or two sentences."))},
                      {QStringLiteral("instructions"), stringSchema(20, 20000, QStringLiteral("The Markdown body: steps, boundaries, how to check success."))}},
                     {QStringLiteral("requestId"), QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("instructions")}),
        parseCandidate, writeCandidate, [](const QVariantMap &input) { return pick(input, {QStringLiteral("requestId"), QStringLiteral("name")}); },
        [](const QVariantMap &output) { return pick(output, {QStringLiteral("requestId"), QStringLiteral("status")}); },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("capability_request"),
         AITools::Traits{.family = QStringLiteral("requests"), .useWhen = QStringLiteral("A capability you need is missing, or a tool or skill keeps failing you."),
                         .avoidWhen = QStringLiteral("A tool you have can do it; a one-off mistake of your own."),
                         .example = QStringLiteral("{\"kind\":\"new-tool\",\"title\":\"Rename a file\",\"outcome\":\"Rename notes.md\",\"limitation\":\"No rename tool\"}"),
                         .sideEffects = QStringLiteral("records a request for a person"), .idempotent = false}},
        {QStringLiteral("quartermaster_review"),
         AITools::Traits{.family = QStringLiteral("toolsmith"), .useWhen = QStringLiteral("Asked how tools and skills are doing, or before proposing an improvement."),
                         .example = QStringLiteral("{\"days\":30}"), .sideEffects = QStringLiteral("stores findings"), .latency = QStringLiteral("fast")}},
        {QStringLiteral("toolsmith_skill_candidate"),
         AITools::Traits{.family = QStringLiteral("toolsmith"), .useWhen = QStringLiteral("A person approved a new-skill or improve-skill request."),
                         .avoidWhen = QStringLiteral("The request isn't approved, or it is for a tool."),
                         .example = QStringLiteral("{\"requestId\":\"00000000-0000-0000-0000-000000000000\",\"name\":\"run-project-tests\",\"description\":\"Run the "
                                                   "project's tests\",\"instructions\":\"1. Call project_commands ...\"}"),
                         .sideEffects = QStringLiteral("writes an inactive candidate"), .idempotent = false}},
    });
    return tools;
}
}

void registerImprovementTools()
{
    static bool registered = false;
    if (!registered) {
        registered = true;
        AITools::registerToolFamily(capabilityTools);
    }
}
}
