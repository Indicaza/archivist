#include "ai_run_work.h"

#include "ai_tools.h"
#include "ai_tools_definition.h"
#include "Core/Database/core_database.h"

#include <QHash>
#include <QSet>

namespace AIRunWork
{
namespace
{
struct Tally
{
    int toolCalls = 0;
    QSet<QString> files;
    int searches = 0;
    int gitReads = 0;
    int edits = 0;
    int failed = 0;
    QStringList skills;
    // jobId -> {status, passed, failed}; the last record of a job wins.
    QHash<QString, QVariantMap> jobs;
    QStringList jobOrder;
};

QVariantMap toMap(const Tally &tally)
{
    int commandsFailed = 0;
    int testsPassed = 0;
    int testsFailed = 0;
    // What was enforced (CommandSandbox::Policy): blocked, allowed or
    // not-blocked (no sandbox).
    int networkAllowed = 0;
    int unsandboxed = 0;
    for (const QString &jobId : tally.jobOrder) {
        const QVariantMap job = tally.jobs.value(jobId);
        const QString network = job.value(QStringLiteral("network")).toString();
        networkAllowed += network == QStringLiteral("allowed") ? 1 : 0;
        unsandboxed += network == QStringLiteral("not-blocked") ? 1 : 0;
        const QString status = job.value(QStringLiteral("status")).toString();
        commandsFailed += status != QStringLiteral("completed") && status != QStringLiteral("running") && status != QStringLiteral("queued") ? 1 : 0;
        testsPassed += job.value(QStringLiteral("passed")).toInt();
        testsFailed += job.value(QStringLiteral("testsFailed")).toInt();
    }
    return {
        {QStringLiteral("toolCalls"), tally.toolCalls},
        {QStringLiteral("files"), tally.files.size()},
        {QStringLiteral("searches"), tally.searches},
        {QStringLiteral("commands"), tally.jobOrder.size()},
        {QStringLiteral("commandsFailed"), commandsFailed},
        {QStringLiteral("testsPassed"), testsPassed},
        {QStringLiteral("testsFailed"), testsFailed},
        {QStringLiteral("commandsNetworkAllowed"), networkAllowed},
        {QStringLiteral("commandsUnsandboxed"), unsandboxed},
        {QStringLiteral("gitReads"), tally.gitReads},
        {QStringLiteral("edits"), tally.edits},
        {QStringLiteral("failed"), tally.failed},
        {QStringLiteral("skills"), tally.skills},
    };
}
}

QVariantMap byMessage(CoreDatabase &database, const QStringList &assistantMessageIds)
{
    if (assistantMessageIds.isEmpty()) {
        return {};
    }
    QStringList marks;
    for (qsizetype index = 0; index < assistantMessageIds.size(); ++index) {
        marks.append(QStringLiteral("?"));
    }
    // Only the fields counted here: a read's output holds the whole text.
    auto query = database.prepare(QStringLiteral(
        "SELECT r.assistant_message_id AS message_id, e.tool_id, e.status, "
        "COALESCE(json_extract(e.output_json, '$.relativePath'), json_extract(e.input_json, '$.fileId'), json_extract(e.input_json, '$.path')) AS path, "
        "json_extract(e.input_json, '$.name') AS name, json_extract(e.output_json, '$.jobId') AS job_id, "
        "json_extract(e.output_json, '$.status') AS job_status, json_extract(e.output_json, '$.tests.passed') AS passed, "
        "json_extract(e.output_json, '$.tests.failed') AS tests_failed, json_extract(e.output_json, '$.network') AS network "
        "FROM ai_runs r JOIN ai_tool_executions e ON e.run_id = r.id "
        "WHERE r.assistant_message_id IN (%1) ORDER BY e.rowid").arg(marks.join(QLatin1Char(','))));
    for (qsizetype index = 0; index < assistantMessageIds.size(); ++index) {
        query.bind(static_cast<int>(index + 1), assistantMessageIds.at(index));
    }
    QHash<QString, Tally> tallies;
    for (const QVariantMap &row : query.all()) {
        Tally &tally = tallies[row.value(QStringLiteral("message_id")).toString()];
        const QString toolId = row.value(QStringLiteral("tool_id")).toString();
        const QString status = row.value(QStringLiteral("status")).toString();
        ++tally.toolCalls;
        if (status == QStringLiteral("failed")) {
            ++tally.failed;
            continue;
        }
        if (status != QStringLiteral("completed")) {
            continue;
        }
        const AITools::Definition *tool = AITools::findTool(toolId);
        const QString family = tool ? tool->traits.family : QString();
        const QString mode = tool ? tool->executionMode : QString();
        if (family == QStringLiteral("read") && toolId != QStringLiteral("list_directory")) {
            const QString path = row.value(QStringLiteral("path")).toString();
            if (!path.isEmpty()) {
                tally.files.insert(path);
            }
        } else if (family == QStringLiteral("search")) {
            ++tally.searches;
        } else if (family == QStringLiteral("git")) {
            ++tally.gitReads;
        } else if (mode == AITools::proposalMode) {
            ++tally.edits;
        } else if (toolId == QStringLiteral("skills_load")) {
            const QString name = row.value(QStringLiteral("name")).toString();
            if (!name.isEmpty() && !tally.skills.contains(name)) {
                tally.skills.append(name);
            }
        }
        const QString jobId = row.value(QStringLiteral("job_id")).toString();
        // run_command starts a job; job_wait and job_cancel only update one,
        // and job_show only looks at one.
        if (!jobId.isEmpty() && (toolId == QStringLiteral("run_command") || (tally.jobs.contains(jobId) && toolId != QStringLiteral("job_show")))) {
            if (!tally.jobs.contains(jobId)) {
                tally.jobOrder.append(jobId);
            }
            const QVariant network = row.value(QStringLiteral("network")).isNull() ? tally.jobs.value(jobId).value(QStringLiteral("network")) : row.value(QStringLiteral("network"));
            tally.jobs.insert(jobId, {{QStringLiteral("status"), row.value(QStringLiteral("job_status"))},
                                      {QStringLiteral("network"), network},
                                      {QStringLiteral("passed"), row.value(QStringLiteral("passed"))},
                                      {QStringLiteral("testsFailed"), row.value(QStringLiteral("tests_failed"))}});
        }
    }
    QVariantMap result;
    for (auto iterator = tallies.cbegin(); iterator != tallies.cend(); ++iterator) {
        result.insert(iterator.key(), toMap(iterator.value()));
    }
    return result;
}

QVariantList attach(CoreDatabase &database, const QVariantList &messages)
{
    QStringList ids;
    for (const QVariant &value : messages) {
        const QVariantMap message = value.toMap();
        if (message.value(QStringLiteral("role")).toString() == QStringLiteral("assistant")) {
            ids.append(message.value(QStringLiteral("id")).toString());
        }
    }
    const QVariantMap work = byMessage(database, ids);
    if (work.isEmpty()) {
        return messages;
    }
    QVariantList result;
    result.reserve(messages.size());
    for (const QVariant &value : messages) {
        QVariantMap message = value.toMap();
        const auto found = work.constFind(message.value(QStringLiteral("id")).toString());
        if (found != work.cend()) {
            message.insert(QStringLiteral("work"), found.value());
        }
        result.append(message);
    }
    return result;
}
}
