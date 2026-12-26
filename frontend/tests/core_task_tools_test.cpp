#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_run_repository.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Orchestration/agent_draft_tool.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_prompt.h"
#include "Core/Domains/Orchestration/task_tools.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

// The tasks_* tools, executed the way a Chat run executes them: through
// AITools::execute with an ai_runs row whose Agent is the assigner.
class CoreTaskToolsTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_chatId;
    QString m_workerId;

    QVariantMap agent(const QString &name, const QVariantList &permissions, const QVariantList &approvals = {})
    {
        return AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), name},
             {QStringLiteral("generation"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("qwen")}}},
             {QStringLiteral("policy"),
              QVariantMap{{QStringLiteral("permissions"), permissions}, {QStringLiteral("approvalRequired"), approvals}}}},
            m_directory.filePath(QStringLiteral("models.json"))
        );
    }

    QString run(const QString &chatId, const QString &agentId)
    {
        const auto message = [&](const QString &role, const QString &status) {
            return ChatRepository::createMessage(
                       m_database,
                       chatId,
                       {{QStringLiteral("role"), role}, {QStringLiteral("content"), QStringLiteral("…")}, {QStringLiteral("status"), status}}
            )
                .value(QStringLiteral("id"))
                .toString();
        };
        const QString userId = message(QStringLiteral("user"), QStringLiteral("complete"));
        const QString assistantId = message(QStringLiteral("assistant"), QStringLiteral("streaming"));
        const QString runId = AIRunRepository::createRun(
                                  m_database,
                                  {
                                      {QStringLiteral("chatId"), chatId},
                                      {QStringLiteral("libraryId"), QVariant()},
                                      {QStringLiteral("agentId"), agentId},
                                      {QStringLiteral("userMessageId"), userId},
                                      {QStringLiteral("assistantMessageId"), assistantId},
                                      {QStringLiteral("contextCompiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("recent-history")}, {QStringLiteral("version"), 1}}},
                                      {QStringLiteral("provider"), QStringLiteral("local")},
                                      {QStringLiteral("model"), QStringLiteral("qwen")},
                                  }
        )
                                  .value(QStringLiteral("id"))
                                  .toString();
        // One active run per Chat: settle it so the next test can start one.
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("done"), QVariant());
        return runId;
    }

    QString chat() { return ChatRepository::createChat(m_database, {}).value(QStringLiteral("id")).toString(); }

    // Runs as the lead (holds tasks.delegate) in m_chatId, unless told otherwise.
    struct Call
    {
        QString runId;
        QString chatId;
        bool explicitTurn = true;
    };

    QVariantMap execute(const Call &call, const QString &toolId, const QVariantMap &input, QString *errorCode = nullptr)
    {
        AITools::Context context;
        context.database = &m_database;
        context.runId = call.runId;
        context.chatId = call.chatId;
        context.workspaceExplicit = call.explicitTurn;
        context.grantedPermissions = {AgentPolicy::tasksDelegate};
        try {
            return AITools::execute(context, toolId, input).value(QStringLiteral("output")).toMap();
        } catch (const AITools::ToolError &error) {
            if (errorCode) {
                *errorCode = error.code();
                return {{QStringLiteral("message"), error.message()}, {QStringLiteral("details"), error.details()}};
            }
            qWarning().noquote() << error.code() << error.message();
            return {{QStringLiteral("unexpectedError"), error.code()}};
        }
    }

    QVariantMap assignInput(const QString &title = QStringLiteral("Draft the release note"))
    {
        return {
            {QStringLiteral("agent"), QStringLiteral("worker")},
            {QStringLiteral("title"), title},
            {QStringLiteral("objective"), QStringLiteral("Summarise the change for users.")},
            {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("Mentions the new runner")}},
            {QStringLiteral("context"), QVariantList{}},
            {QStringLiteral("constraints"), QVariantList{}},
            {QStringLiteral("budgetCents"), 0},
            {QStringLiteral("reviewRequired"), true},
        };
    }

    Call lead(const QVariantList &approvals = {})
    {
        const QVariantMap leadAgent = agent(
            QStringLiteral("Lead %1").arg(newId().left(6)),
            {AgentPolicy::libraryRead, AgentPolicy::tasksDelegate},
            approvals
        );
        return {run(m_chatId, leadAgent.value(QStringLiteral("id")).toString()), m_chatId};
    }

    QVariantMap load(const QString &taskId) { return AgentTasks::requireTask(m_database, taskId); }

private slots:
    void initTestCase()
    {
        TaskTools::registerTaskTools();
        TaskTools::registerTaskTools();
        AgentDraftTool::registerAgentDraftTool();
        const QStringList problems = AITools::validateCatalog();
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    }

    void init()
    {
        QVERIFY(m_directory.isValid());
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        QFile cache(m_directory.filePath(QStringLiteral("models.json")));
        QVERIFY(cache.open(QIODevice::WriteOnly | QIODevice::Truncate));
        cache.write(R"({"version":1,"providers":{"local":{"provider":"local","models":[
            {"provider":"local","modelId":"qwen","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]}}})");
        cache.close();
        m_chatId = chat();
        m_workerId = agent(QStringLiteral("Worker"), {AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits})
                         .value(QStringLiteral("id"))
                         .toString();
    }

    void cleanup() { m_database.close(); }

    // Registered once (a second registration is a no-op), and offered only
    // when the run asks for the tasks family.
    void toolsAreOfferedOnlyForTasks()
    {
        const auto names = [](const QVariantList &tools) {
            QStringList list;
            for (const QVariant &tool : tools) {
                const QVariantMap map = tool.toMap();
                list.append(map.value(QStringLiteral("name"), map.value(QStringLiteral("function")).toMap().value(QStringLiteral("name"))).toString());
            }
            return list;
        };
        AITools::Availability standard;
        standard.mutationProposals = true;
        standard.workspace = true;
        standard.help = true;
        for (const QString &name : names(AITools::providerTools(standard))) {
            QVERIFY2(!name.startsWith(QStringLiteral("tasks_")), qPrintable(name));
        }

        AITools::Availability tasksOnly;
        tasksOnly.discovery = false;
        tasksOnly.fullFileRead = false;
        tasksOnly.verification = false;
        tasksOnly.tasks = true;
        QStringList offered = names(AITools::providerTools(tasksOnly));
        offered.sort();
        QCOMPARE(offered, (QStringList{QStringLiteral("tasks_assign"), QStringLiteral("tasks_get"), QStringLiteral("tasks_list"), QStringLiteral("tasks_steer")}));
    }

    void assignCreatesBoundedRootTask()
    {
        const Call call = lead();
        const QVariantMap output = execute(call, QStringLiteral("tasks_assign"), assignInput());
        QVERIFY2(!output.contains(QStringLiteral("unexpectedError")), qPrintable(output.value(QStringLiteral("unexpectedError")).toString()));
        QCOMPARE(output.value(QStringLiteral("created")).toBool(), true);

        const QString taskId = output.value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        const QVariantMap task = load(taskId);
        QCOMPARE(task.value(QStringLiteral("status")).toString(), TaskLifecycle::queued);
        QCOMPARE(task.value(QStringLiteral("agentId")).toString(), m_workerId);
        QCOMPARE(task.value(QStringLiteral("originChatId")).toString(), m_chatId);
        QVERIFY(task.value(QStringLiteral("parentTaskId")).isNull());
        // The worker could propose edits, but the lead can't: the task can't either.
        QCOMPARE(task.value(QStringLiteral("permissions")).toStringList(), QStringList{AgentPolicy::libraryRead});
        QCOMPARE(task.value(QStringLiteral("assignment")).toMap().value(QStringLiteral("reviewRequired")).toBool(), true);

        // The same call again in the same run is the same task.
        const QVariantMap again = execute(call, QStringLiteral("tasks_assign"), assignInput());
        QCOMPARE(again.value(QStringLiteral("created")).toBool(), false);
        QCOMPARE(again.value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString(), taskId);
    }

    void assignIsRefusedWithoutDelegate()
    {
        const QString plain = agent(QStringLiteral("Plain"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const Call call{run(m_chatId, plain), m_chatId};
        QString code;
        execute(call, QStringLiteral("tasks_assign"), assignInput(), &code);
        QCOMPARE(code, QStringLiteral("permission_denied"));
        execute(call, QStringLiteral("tasks_list"), {{QStringLiteral("filter"), QStringLiteral("all")}}, &code);
        QCOMPARE(code, QStringLiteral("permission_denied"));
        QCOMPARE(AgentTasks::chatTasks(m_database, m_chatId).size(), 0);
    }

    void approvalPolicyHoldsTheTaskForAPerson()
    {
        const Call call = lead({AgentPolicy::tasksDelegate});
        const QVariantMap output = execute(call, QStringLiteral("tasks_assign"), assignInput());
        const QString taskId = output.value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(load(taskId).value(QStringLiteral("status")).toString(), TaskLifecycle::waitingInput);
        QCOMPARE(load(taskId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("approval_required"));
        QCOMPARE(output.value(QStringLiteral("task")).toMap().value(QStringLiteral("needsPerson")).toBool(), true);

        // The model can't answer its way past an approval...
        QString code;
        execute(
            call,
            QStringLiteral("tasks_steer"),
            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("answer")}, {QStringLiteral("message"), QStringLiteral("approved")}},
            &code
        );
        QCOMPARE(code, QStringLiteral("permission_denied"));
        // ...and neither can anything else that answers.
        QVERIFY_THROWS_EXCEPTION(CoreError, AgentTasks::provideInput(m_database, taskId, QStringLiteral("approved")));
        QCOMPARE(load(taskId).value(QStringLiteral("status")).toString(), TaskLifecycle::waitingInput);

        // A person's approval releases it.
        QCOMPARE(AgentTasks::approve(m_database, taskId).value(QStringLiteral("status")).toString(), TaskLifecycle::queued);
    }

    void listAndGetStayInThisConversation()
    {
        const Call call = lead();
        const QString taskId = execute(call, QStringLiteral("tasks_assign"), assignInput())
                                   .value(QStringLiteral("task"))
                                   .toMap()
                                   .value(QStringLiteral("id"))
                                   .toString();

        const QVariantMap listed = execute(call, QStringLiteral("tasks_list"), {{QStringLiteral("filter"), QStringLiteral("unfinished")}});
        QCOMPARE(listed.value(QStringLiteral("tasks")).toList().size(), 1);
        QCOMPARE(listed.value(QStringLiteral("tasks")).toList().first().toMap().value(QStringLiteral("agentName")).toString(), QStringLiteral("Worker"));
        bool workerOffered = false;
        for (const QVariant &value : listed.value(QStringLiteral("agents")).toList()) {
            workerOffered = workerOffered || value.toMap().value(QStringLiteral("id")).toString() == m_workerId;
        }
        QVERIFY(workerOffered);

        const QVariantMap got = execute(call, QStringLiteral("tasks_get"), {{QStringLiteral("taskId"), taskId}});
        QCOMPARE(got.value(QStringLiteral("task")).toMap().value(QStringLiteral("assignment")).toMap().value(QStringLiteral("title")).toString(),
                 QStringLiteral("Draft the release note"));
        QVERIFY(!got.value(QStringLiteral("task")).toMap().value(QStringLiteral("recentEvents")).toList().isEmpty());

        // Another conversation's Agent sees none of it, and can't steer it.
        const QString otherChat = chat();
        const QVariantMap otherLead = agent(QStringLiteral("Other lead"), {AgentPolicy::libraryRead, AgentPolicy::tasksDelegate});
        const Call other{run(otherChat, otherLead.value(QStringLiteral("id")).toString()), otherChat};
        QCOMPARE(execute(other, QStringLiteral("tasks_list"), {{QStringLiteral("filter"), QStringLiteral("all")}})
                     .value(QStringLiteral("tasks"))
                     .toList()
                     .size(),
                 0);
        QString code;
        const QVariantMap refused = execute(other, QStringLiteral("tasks_steer"),
                                            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("pause")}, {QStringLiteral("message"), QString()}},
                                            &code);
        QCOMPARE(code, QStringLiteral("execution_failed"));
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("TASK_NOT_FOUND"));
        QCOMPARE(load(taskId).value(QStringLiteral("status")).toString(), TaskLifecycle::queued);
    }

    void steerPausesResumesAndCancels()
    {
        const Call call = lead();
        const QString taskId = execute(call, QStringLiteral("tasks_assign"), assignInput())
                                   .value(QStringLiteral("task"))
                                   .toMap()
                                   .value(QStringLiteral("id"))
                                   .toString();
        const auto steer = [&](const QString &action, const QString &message = {}, QString *code = nullptr, bool explicitTurn = true) {
            Call turn = call;
            turn.explicitTurn = explicitTurn;
            return execute(turn, QStringLiteral("tasks_steer"),
                           {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), action}, {QStringLiteral("message"), message}}, code)
                .value(QStringLiteral("task"))
                .toMap()
                .value(QStringLiteral("status"))
                .toString();
        };

        QCOMPARE(steer(QStringLiteral("pause"), QStringLiteral("hold on")), TaskLifecycle::paused);
        QCOMPARE(steer(QStringLiteral("resume")), TaskLifecycle::queued);

        // Outside a turn the person sent, cancelling is theirs alone.
        QString code;
        steer(QStringLiteral("cancel"), {}, &code, false);
        QCOMPARE(code, QStringLiteral("permission_denied"));
        QCOMPARE(load(taskId).value(QStringLiteral("status")).toString(), TaskLifecycle::queued);

        QCOMPARE(steer(QStringLiteral("cancel"), QStringLiteral("not needed")), TaskLifecycle::cancelled);
        // A refused move comes back as the task runtime's code.
        const QVariantMap refused = execute(call, QStringLiteral("tasks_steer"),
                                            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("resume")}, {QStringLiteral("message"), QString()}},
                                            &code);
        QCOMPARE(code, QStringLiteral("execution_failed"));
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("INVALID_TRANSITION"));
    }

    // A question the task asked: answered through the tool, and carried into
    // the next attempt's prompt with the question.
    void answerReachesTheNextAttempt()
    {
        const Call call = lead();
        const QString taskId = execute(call, QStringLiteral("tasks_assign"), assignInput())
                                   .value(QStringLiteral("task"))
                                   .toMap()
                                   .value(QStringLiteral("id"))
                                   .toString();
        AgentTasks::start(m_database, taskId);
        AgentTasks::requestInput(m_database, taskId, QStringLiteral("Which release?"));

        const QVariantMap listed = execute(call, QStringLiteral("tasks_list"), {{QStringLiteral("filter"), QStringLiteral("unfinished")}});
        QCOMPARE(listed.value(QStringLiteral("tasks")).toList().first().toMap().value(QStringLiteral("question")).toString(), QStringLiteral("Which release?"));

        QString code;
        const QVariantMap empty = execute(call, QStringLiteral("tasks_steer"),
                                          {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("answer")}, {QStringLiteral("message"), QString()}},
                                          &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));

        const QVariantMap answered = execute(call, QStringLiteral("tasks_steer"),
                                             {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("answer")}, {QStringLiteral("message"), QStringLiteral("2.4")}});
        QCOMPARE(answered.value(QStringLiteral("task")).toMap().value(QStringLiteral("status")).toString(), TaskLifecycle::queued);
        const QString prompt = TaskPrompt::input(load(taskId));
        QVERIFY2(prompt.contains(QStringLiteral("Which release?")) && prompt.contains(QStringLiteral("Answer: 2.4")), qPrintable(prompt));
    }

    void reviewIsSettledThroughSteer()
    {
        const Call call = lead();
        const QString taskId = execute(call, QStringLiteral("tasks_assign"), assignInput())
                                   .value(QStringLiteral("task"))
                                   .toMap()
                                   .value(QStringLiteral("id"))
                                   .toString();
        const QVariantMap result{
            {QStringLiteral("summary"), QStringLiteral("Wrote it.")},
            {QStringLiteral("acceptance"),
             QVariantList{QVariantMap{{QStringLiteral("criterion"), QStringLiteral("Mentions the new runner")}, {QStringLiteral("met"), true}, {QStringLiteral("evidence"), QStringLiteral("Line 1")}}}},
        };
        AgentTasks::start(m_database, taskId);
        QCOMPARE(AgentTasks::submitResult(m_database, taskId, result).value(QStringLiteral("status")).toString(), TaskLifecycle::reviewing);

        const QVariantMap changes = execute(call, QStringLiteral("tasks_steer"),
                                            {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("request_changes")}, {QStringLiteral("message"), QStringLiteral("Shorter.")}});
        QCOMPARE(changes.value(QStringLiteral("task")).toMap().value(QStringLiteral("status")).toString(), TaskLifecycle::queued);

        AgentTasks::start(m_database, taskId);
        AgentTasks::submitResult(m_database, taskId, result);
        const QVariantMap accepted = execute(call, QStringLiteral("tasks_steer"),
                                             {{QStringLiteral("taskId"), taskId}, {QStringLiteral("action"), QStringLiteral("accept")}, {QStringLiteral("message"), QStringLiteral("Good.")}});
        QCOMPARE(accepted.value(QStringLiteral("task")).toMap().value(QStringLiteral("status")).toString(), TaskLifecycle::completed);
    }

    QVariantMap draftInput()
    {
        return {
            {QStringLiteral("name"), QStringLiteral("Security Reviewer")},
            {QStringLiteral("role"), QStringLiteral("Reviews changes for security problems.")},
            {QStringLiteral("personality"), QStringLiteral("Pragmatic and calm.")},
            {QStringLiteral("instructions"), QStringLiteral("- Find what an attacker would find first.\n- Never edit files yourself.")},
            {QStringLiteral("tuning"), QVariantMap{{QStringLiteral("hexaco"), QVariantMap{{QStringLiteral("agreeableness"), 0.2}}}}},
            {QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}},
        };
    }

    // agents_draft proposes and saves nothing; its link finds the proposal,
    // and only a completed agents_draft execution's.
    void draftProposesAnAgentWithoutSavingIt()
    {
        const auto names = [](const AITools::Availability &availability) {
            QStringList list;
            for (const QVariant &tool : AITools::providerTools(availability)) {
                list.append(tool.toMap().value(QStringLiteral("name")).toString());
            }
            return list;
        };
        AITools::Availability standard;
        QVERIFY(!names(standard).contains(AgentDraftTool::toolId));
        AITools::Availability drafts;
        drafts.discovery = false;
        drafts.fullFileRead = false;
        drafts.verification = false;
        drafts.agentDrafts = true;
        QCOMPARE(names(drafts), (QStringList{AgentDraftTool::toolId, AgentDraftTool::editToolId}));

        const Call call = lead();
        const int before = AgentRepository::activeAgents(m_database).size();
        AITools::Context context;
        context.database = &m_database;
        context.runId = call.runId;
        context.chatId = call.chatId;
        const QVariantMap execution = AITools::execute(context, AgentDraftTool::toolId, draftInput());
        const QVariantMap output = execution.value(QStringLiteral("output")).toMap();
        QCOMPARE(AgentRepository::activeAgents(m_database).size(), before);
        QCOMPARE(output.value(QStringLiteral("saved")).toBool(), false);

        const QString executionId = execution.value(QStringLiteral("id")).toString();
        QCOMPARE(output.value(QStringLiteral("link")).toString(), AgentDraftTool::linkPrefix + executionId);

        const QVariantMap draft = output.value(QStringLiteral("draft")).toMap();
        QCOMPARE(draft.value(QStringLiteral("name")).toString(), QStringLiteral("Security Reviewer"));
        QCOMPARE(draft.value(QStringLiteral("role")).toString(), QStringLiteral("Reviews changes for security problems."));
        QCOMPARE(draft.value(QStringLiteral("personality")).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Pragmatic and calm."));
        QVERIFY(draft.value(QStringLiteral("instructions")).toString().contains(QStringLiteral("attacker")));
        const QVariantMap hexaco = draft.value(QStringLiteral("personality")).toMap().value(QStringLiteral("extensions")).toMap().value(QStringLiteral("hexaco")).toMap();
        QVERIFY(hexaco.value(QStringLiteral("enabled")).toBool());
        QCOMPARE(hexaco.value(QStringLiteral("traits")).toMap().value(QStringLiteral("agreeableness")).toDouble(), 0.2);
        QCOMPARE(draft.value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList(), QStringList{AgentPolicy::libraryRead});
        // The proposal is a definition only: no identity, no format 1 fields.
        QVERIFY(!draft.contains(QStringLiteral("id")));
        QVERIFY(!draft.contains(QStringLiteral("identity")));

        const auto opened = AgentDraftTool::draftFromExecution(m_database, executionId);
        QVERIFY(opened);
        QCOMPARE(opened->value(QStringLiteral("name")).toString(), QStringLiteral("Security Reviewer"));

        // Another tool's execution, or an unknown id, opens nothing.
        // The draft ran with no permissions at all; listing tasks needs tasks.delegate.
        context.grantedPermissions = {AgentPolicy::tasksDelegate};
        const QVariantMap listed = AITools::execute(context, QStringLiteral("tasks_list"), QVariantMap{{QStringLiteral("filter"), QStringLiteral("all")}});
        QVERIFY(!AgentDraftTool::draftFromExecution(m_database, listed.value(QStringLiteral("id")).toString()));
        QVERIFY(!AgentDraftTool::draftFromExecution(m_database, newId()));
    }

    void draftRefusesWhatCreatingWouldRefuse()
    {
        const Call call = lead();
        QString code;
        // Audit finding 7: editing the open draft from a conversation needs
        // "Edit drafts", as the Studio's tools do; this agent lacks it.
        const QVariantMap refused = execute(call, AgentDraftTool::editToolId, {
            {QStringLiteral("draft_id"), QStringLiteral("draft")},
            {QStringLiteral("expected_revision"), 0},
            {QStringLiteral("commands"), QStringLiteral("[{\"op\":\"agent.set\",\"field\":\"role\",\"value\":\"x\"}]")},
        }, &code);
        QCOMPARE(code, QStringLiteral("permission_denied"));
        QCOMPARE(refused.value(QStringLiteral("details")).toMap().value(QStringLiteral("requiredPermission")).toString(), AgentPolicy::studioEdit);
        QVariantMap input = draftInput();
        input.insert(QStringLiteral("permissions"), QVariantList{QStringLiteral("files.delete")});
        execute(call, AgentDraftTool::toolId, input, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));

        input = draftInput();
        input.insert(QStringLiteral("name"), QString());
        execute(call, AgentDraftTool::toolId, input, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));

        // A failed draft opens nothing.
        const QVariantList executions = AITools::executionsByRun(m_database, call.runId);
        for (const QVariant &value : executions) {
            QVERIFY(!AgentDraftTool::draftFromExecution(m_database, value.toMap().value(QStringLiteral("id")).toString()));
        }
    }

    void unknownOrAmbiguousAgentIsInvalid()
    {
        const Call call = lead();
        QVariantMap input = assignInput();
        input.insert(QStringLiteral("agent"), QStringLiteral("Nobody"));
        QString code;
        execute(call, QStringLiteral("tasks_assign"), input, &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));

        agent(QStringLiteral("worker"), {AgentPolicy::libraryRead});
        execute(call, QStringLiteral("tasks_assign"), assignInput(), &code);
        QCOMPARE(code, QStringLiteral("invalid_input"));

        input = assignInput();
        input.insert(QStringLiteral("agent"), m_workerId);
        QCOMPARE(execute(call, QStringLiteral("tasks_assign"), input).value(QStringLiteral("created")).toBool(), true);
    }
};

QTEST_GUILESS_MAIN(CoreTaskToolsTest)
#include "core_task_tools_test.moc"
