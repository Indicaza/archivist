#pragma once

// Deterministic stand-ins for the model in agent tests. Everything else is
// real: the task runner, the executor, the Library tools and the review gate.
//
// A ScriptedModel is told who is speaking by the personality text in the
// request, and its Script reads the request the way a model would: the
// assignment, the tool results Archivist sent back in this turn, the
// delegate results of a continuation. The scripts in the tests derive their
// answers from those inputs (the fixture files' real contents), never from
// a value the test hard-codes, so a test that changes a fixture changes
// what the agents say.

#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_model.h"
#include "Core/Support/json_values.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

namespace ScriptedAgents
{
enum class Speaker
{
    Lead,
    Manager,
    Worker,
    Reviewer,
    Unknown,
};

struct Request
{
    Speaker speaker = Speaker::Unknown;
    QString provider;
    QJsonObject body;
    QString system;
    QString user;
    // Tool results already in this turn's conversation, parsed.
    QList<QVariantMap> toolResults;
    QStringList toolNames;
    TaskModel::Callback done;
    bool aborted = false;
};

// Returns the outcome for a request, or nullopt to hold it (answer later).
using Script = std::function<std::optional<TaskModel::Outcome>(const Request &)>;

struct ModelLog
{
    QList<std::shared_ptr<Request>> requests;
    Script script;

    int count(Speaker speaker) const
    {
        int total = 0;
        for (const auto &request : requests) {
            total += request->speaker == speaker ? 1 : 0;
        }
        return total;
    }

    int open() const
    {
        int total = 0;
        for (const auto &request : requests) {
            total += request->done && !request->aborted ? 1 : 0;
        }
        return total;
    }
};

inline Speaker speakerOf(const QString &system)
{
    return system.contains(QStringLiteral("You coordinate.")) ? Speaker::Lead
        : system.contains(QStringLiteral("You manage."))       ? Speaker::Manager
        : system.contains(QStringLiteral("You are a careful worker.")) ? Speaker::Worker
        : system.contains(QStringLiteral("You review."))       ? Speaker::Reviewer
                                                               : Speaker::Unknown;
}

class ScriptedModel final : public TaskModel
{
public:
    explicit ScriptedModel(std::shared_ptr<ModelLog> log)
        : m_log(std::move(log))
    {
    }

    void send(const QString &provider, const QJsonObject &body, Callback done) override
    {
        m_request = std::make_shared<Request>();
        m_request->provider = provider;
        m_request->body = body;
        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        m_request->system = messages.at(0).toObject().value(QStringLiteral("content")).toString();
        m_request->user = messages.at(1).toObject().value(QStringLiteral("content")).toString();
        for (const QJsonValue &message : messages) {
            if (message.toObject().value(QStringLiteral("role")).toString() == QStringLiteral("tool")) {
                m_request->toolResults.append(
                    QJsonDocument::fromJson(message.toObject().value(QStringLiteral("content")).toString().toUtf8()).object().toVariantMap()
                );
            }
        }
        if (messages.isEmpty()) {
            // The Responses API's shape.
            const QJsonArray input = body.value(QStringLiteral("input")).toArray();
            m_request->system = body.value(QStringLiteral("instructions")).toString();
            m_request->user = input.at(0).toObject().value(QStringLiteral("content")).toString();
            for (const QJsonValue &item : input) {
                if (item.toObject().value(QStringLiteral("type")).toString() == QStringLiteral("function_call_output")) {
                    m_request->toolResults.append(
                        QJsonDocument::fromJson(item.toObject().value(QStringLiteral("output")).toString().toUtf8()).object().toVariantMap()
                    );
                }
            }
        }
        for (const QJsonValue &tool : body.value(QStringLiteral("tools")).toArray()) {
            const QJsonObject function = messages.isEmpty() ? tool.toObject() : tool.toObject().value(QStringLiteral("function")).toObject();
            m_request->toolNames.append(function.value(QStringLiteral("name")).toString());
        }
        m_request->speaker = speakerOf(m_request->system);
        m_request->done = std::move(done);
        m_log->requests.append(m_request);
        if (const auto outcome = m_log->script(*m_request)) {
            std::exchange(m_request->done, nullptr)(*outcome);
        }
    }

    void abort() override
    {
        if (m_request) {
            m_request->aborted = true;
        }
    }

private:
    std::shared_ptr<ModelLog> m_log;
    std::shared_ptr<Request> m_request;
};

// --- Harness files ------------------------------------------------------

// The spec with every member on the free provider and no budgets, for tests
// about something other than providers and money.
inline QVariantMap onFreeProvider(QVariantMap spec)
{
    QVariantList members;
    for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
        QVariantMap member = item.toMap();
        member.insert(QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("llama3.2")}});
        QVariantList permissions = member.value(QStringLiteral("permissions")).toList();
        permissions.removeAll(QStringLiteral("models.paid"));
        member.insert(QStringLiteral("permissions"), permissions);
        member.remove(QStringLiteral("budgetMicros"));
        members.append(member);
    }
    spec.insert(QStringLiteral("members"), members);
    QVariantMap limits = spec.value(QStringLiteral("limits")).toMap();
    limits.insert(QStringLiteral("budgetMicros"), QVariant::fromValue(nullptr));
    spec.insert(QStringLiteral("limits"), limits);
    return spec;
}

// --- Building replies --------------------------------------------------

inline TaskModel::Outcome text(const QString &reply)
{
    TaskModel::Outcome outcome;
    outcome.ok = true;
    outcome.text = reply;
    outcome.inputTokens = 100;
    outcome.outputTokens = 20;
    return outcome;
}

inline TaskModel::Outcome toolCall(const QString &callId, const QString &name, const QVariantMap &arguments)
{
    TaskModel::Outcome outcome = text({});
    outcome.toolCalls.append({
        {QStringLiteral("callId"), callId},
        {QStringLiteral("name"), name},
        {QStringLiteral("arguments"), JsonValues::toJsonString(arguments)},
    });
    return outcome;
}

inline void addCall(TaskModel::Outcome &outcome, const QString &callId, const QString &name, const QVariantMap &arguments)
{
    outcome.toolCalls.append({
        {QStringLiteral("callId"), callId},
        {QStringLiteral("name"), name},
        {QStringLiteral("arguments"), JsonValues::toJsonString(arguments)},
    });
}

inline QVariantMap artifact(const QString &ref, const QString &summary, const QString &excerpt = {}, const QString &kind = QStringLiteral("artifact"))
{
    QVariantMap value{{QStringLiteral("kind"), kind}, {QStringLiteral("ref"), ref}, {QStringLiteral("summary"), summary}};
    if (!excerpt.isEmpty()) {
        value.insert(QStringLiteral("excerpt"), excerpt);
    }
    return value;
}

inline QString result(const QString &summary, const QString &criterion, bool met, const QVariantList &artifacts = {}, const QVariantList &issues = {})
{
    return JsonValues::toJsonString(QVariantMap{
        {QStringLiteral("summary"), summary},
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("outstandingIssues"), issues},
        {QStringLiteral("acceptance"),
         QVariantList{QVariantMap{{QStringLiteral("criterion"), criterion}, {QStringLiteral("met"), met}, {QStringLiteral("evidence"), summary}}}},
    });
}

// --- Reading requests --------------------------------------------------

// The first acceptance criterion listed in the assignment.
inline QString criterionOf(const Request &request)
{
    const QString heading = QStringLiteral("## Acceptance criteria\n- ");
    const qsizetype at = request.user.indexOf(heading);
    if (at < 0) {
        return {};
    }
    const qsizetype start = at + heading.size();
    return request.user.mid(start, request.user.indexOf(QLatin1Char('\n'), start) - start);
}

inline QString firstMatch(const QString &text, const QString &pattern, int group = 1)
{
    const QRegularExpressionMatch match = QRegularExpression(pattern).match(text);
    return match.hasMatch() ? match.captured(group) : QString();
}

// The Library path named in the objective ("Read notes/plan.md ...").
inline QString pathInObjective(const Request &request)
{
    const QString objective = firstMatch(request.user, QStringLiteral("## Objective\\n([^\\n]+)"));
    return firstMatch(objective, QStringLiteral("([\\w./-]+\\.md)"));
}

// The successful read_file results of this turn.
inline QList<QVariantMap> reads(const Request &request)
{
    QList<QVariantMap> list;
    for (const QVariantMap &item : request.toolResults) {
        if (item.value(QStringLiteral("ok")).toBool() && item.value(QStringLiteral("tool")).toString().startsWith(QStringLiteral("read_file"))) {
            list.append(item);
        }
    }
    return list;
}

inline QString contentOf(const QVariantMap &read)
{
    return read.value(QStringLiteral("result")).toMap().value(QStringLiteral("content")).toString();
}

// "The launch date is X." -> X, from a file's text.
inline QString launchDateIn(const QString &content)
{
    return firstMatch(content, QStringLiteral("launch date is ([^.\\n]+)\\."));
}
}
