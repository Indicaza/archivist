#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/AI/edit_proposals.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_pricing.h"
#include "Core/Domains/Orchestration/task_prompt.h"
#include "Core/Domains/Orchestration/task_runner.h"
#include "Core/Domains/Orchestration/task_service.h"
#include "Core/Domains/Orchestration/task_worktree_tools.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"
#include "support/fake_openai.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QProcess>
#include <QStandardPaths>
#include <QtTest>

#include <atomic>

using namespace CoreValues;

namespace
{
// Records every request; the test answers them when it wants to.
struct ModelLog
{
    struct Sent
    {
        QString provider;
        QJsonObject body;
        TaskModel::Callback done;
        bool aborted = false;
    };
    QList<std::shared_ptr<Sent>> sent;

    int open() const
    {
        int count = 0;
        for (const auto &request : sent) {
            count += request->done && !request->aborted ? 1 : 0;
        }
        return count;
    }
};

class FakeTaskModel final : public TaskModel
{
public:
    explicit FakeTaskModel(std::shared_ptr<ModelLog> log)
        : m_log(std::move(log))
    {
    }

    void send(const QString &provider, const QJsonObject &body, Callback done) override
    {
        m_request = std::make_shared<ModelLog::Sent>(ModelLog::Sent{provider, body, std::move(done)});
        m_log->sent.append(m_request);
    }

    void abort() override
    {
        if (m_request) {
            m_request->aborted = true;
        }
    }

private:
    std::shared_ptr<ModelLog> m_log;
    std::shared_ptr<ModelLog::Sent> m_request;
};

QString resultJson(const QString &criterion = QStringLiteral("It works"), bool met = true)
{
    return QStringLiteral("Here is the result:\n```json\n{\"summary\": \"Done {really}.\", \"acceptance\": "
                          "[{\"criterion\": \"%1\", \"met\": %2, \"evidence\": \"Checked.\"}]}\n```")
        .arg(criterion, met ? QStringLiteral("true") : QStringLiteral("false"));
}
}

// The task runner against a scripted model: claiming, pricing, money,
// results, retries, cancellation mid-request and recovery (ORCHESTRATION.md).
class CoreTaskRunnerTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;
    std::shared_ptr<ModelLog> m_log;
    std::unique_ptr<TaskRunner> m_runner;

    void makeRunner(int concurrency = 2)
    {
        auto log = m_log;
        TaskRunner::Policy policy;
        policy.concurrency = concurrency;
        policy.pollMs = 20;
        policy.defaultMaxOutputTokens = 1000;
        m_runner = std::make_unique<TaskRunner>(
            m_database,
            [log]() { return std::make_unique<FakeTaskModel>(log); },
            m_cachePath,
            policy
        );
    }

    QVariantMap agent(const QString &provider, const QString &model, const QVariantMap &policy = {})
    {
        QVariantMap effective = policy;
        if (!effective.contains(QStringLiteral("permissions"))) {
            effective.insert(
                QStringLiteral("permissions"),
                provider == QStringLiteral("local") ? QVariantList{AgentPolicy::libraryRead}
                                                    : QVariantList{AgentPolicy::libraryRead, AgentPolicy::modelsPaid}
            );
        }
        return AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), QStringLiteral("Worker")},
             {QStringLiteral("generation"), QVariantMap{{QStringLiteral("provider"), provider}, {QStringLiteral("model"), model}}},
             {QStringLiteral("policy"), effective}},
            m_cachePath
        );
    }

    QString task(const QVariantMap &agentValue, const QVariantMap &extra = {})
    {
        QVariantMap assignment{
            {QStringLiteral("title"), QStringLiteral("Write the release note")},
            {QStringLiteral("objective"), QStringLiteral("Summarise the change for users.")},
            {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("It works")}},
        };
        for (auto entry = extra.constBegin(); entry != extra.constEnd(); ++entry) {
            assignment.insert(entry.key(), entry.value());
        }
        return AgentTasks::createTask(
                   m_database,
                   {{QStringLiteral("agentId"), agentValue.value(QStringLiteral("id"))}, {QStringLiteral("assignment"), assignment}}
        )
            .value(QStringLiteral("task"))
            .toMap()
            .value(QStringLiteral("id"))
            .toString();
    }

    QVariantMap load(const QString &taskId) { return AgentTasks::requireTask(m_database, taskId); }
    QString status(const QString &taskId) { return load(taskId).value(QStringLiteral("status")).toString(); }
    qint64 budget(const QString &taskId, const QString &key)
    {
        return load(taskId).value(QStringLiteral("budget")).toMap().value(key).toLongLong();
    }

    void answer(int index, const TaskModel::Outcome &outcome)
    {
        QVERIFY(index < m_log->sent.size());
        auto request = m_log->sent.at(index);
        QVERIFY(request->done);
        auto done = std::exchange(request->done, nullptr);
        done(outcome);
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        m_log = std::make_shared<ModelLog>();

        // gpt-priced costs 2 USD per million input tokens and 8 per million
        // output; gpt-unpriced has no price.
        m_cachePath = m_directory.filePath(newId() + QStringLiteral(".json"));
        QFile cache(m_cachePath);
        QVERIFY(cache.open(QIODevice::WriteOnly));
        cache.write(R"({"version":1,"providers":{
            "openai":{"provider":"openai","models":[
              {"provider":"openai","modelId":"gpt-priced","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null,
               "pricing":{"inputMicrosPerMillionTokens":2000000,"outputMicrosPerMillionTokens":8000000}},
              {"provider":"openai","modelId":"gpt-unpriced","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]},
            "local":{"provider":"local","models":[{"provider":"local","modelId":"local-test","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]}
        }})");
        cache.close();
        makeRunner();
    }

    void cleanup()
    {
        m_runner.reset();
        m_database.close();
    }

    // --- Prompt and pricing -----------------------------------------------

    void theRequestCarriesTheAssignmentNotAConversation()
    {
        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"));
        const QString id = task(worker, {{QStringLiteral("constraints"), QVariantList{QStringLiteral("No jargon")}}});
        const QVariantMap definition = AgentTasks::pinnedAgent(m_database, id).value(QStringLiteral("definition")).toMap();

        const QJsonObject chat = TaskPrompt::requestBody(definition, load(id), true);
        const QJsonArray messages = chat.value(QStringLiteral("messages")).toArray();
        QCOMPARE(messages.size(), 2);
        QVERIFY(messages.at(0).toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("exactly one JSON object")));
        const QString user = messages.at(1).toObject().value(QStringLiteral("content")).toString();
        QVERIFY(user.contains(QStringLiteral("# Task: Write the release note")));
        QVERIFY(user.contains(QStringLiteral("- No jargon")));
        QVERIFY(user.contains(QStringLiteral("- It works")));
        QVERIFY(chat.value(QStringLiteral("stream_options")).toObject().value(QStringLiteral("include_usage")).toBool());

        const QJsonObject responses = TaskPrompt::requestBody(definition, load(id), false);
        QVERIFY(responses.contains(QStringLiteral("instructions")));
        QCOMPARE(responses.value(QStringLiteral("store")).toBool(true), false);
    }

    void resultsAreFoundInTheReplyAndValidated()
    {
        const auto parsed = TaskPrompt::parseResult(resultJson());
        QVERIFY(parsed);
        QCOMPARE(parsed->value(QStringLiteral("summary")).toString(), QStringLiteral("Done {really}."));

        QString error;
        QVERIFY(!TaskPrompt::parseResult(QStringLiteral("I finished it."), &error));
        QVERIFY(error.contains(QStringLiteral("no JSON")));
        QVERIFY(!TaskPrompt::parseResult(QStringLiteral("{\"decisions\": []}"), &error));
        QVERIFY(error.startsWith(QStringLiteral("summary")));
    }

    void pricesRoundUpAndLocalIsFree()
    {
        QCOMPARE(TaskPricing::priceFor(QStringLiteral("local"), QStringLiteral("anything"), m_cachePath)->inputMicrosPerMillion, 0);
        QVERIFY(!TaskPricing::priceFor(QStringLiteral("openai"), QStringLiteral("gpt-unpriced"), m_cachePath));
        const auto price = TaskPricing::priceFor(QStringLiteral("openai"), QStringLiteral("gpt-priced"), m_cachePath);
        QVERIFY(price);
        QCOMPARE(TaskPricing::cost(*price, 1000, 500), 2000 + 4000);
        QCOMPARE(TaskPricing::cost(*price, 1, 0), 2); // never rounds down to free
    }

    // The real model adapter reads token usage even when nothing is
    // tracing (it used to be read only during an Observatory recording).
    void theProviderModelStreamsTextAndReportsUsage()
    {
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        const auto event = [](const QString &type, QJsonObject fields) {
            fields.insert(QStringLiteral("type"), type);
            return fields;
        };
        openai.responses.append(FakeOpenAI::sse({
            event(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), QStringLiteral("r1")}}}}),
            event(QStringLiteral("response.output_text.delta"), {{QStringLiteral("delta"), QStringLiteral("{\"summary\": ")}}),
            event(QStringLiteral("response.output_text.delta"), {{QStringLiteral("delta"), QStringLiteral("\"ok\"}")}}),
            event(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{
                {QStringLiteral("id"), QStringLiteral("r1")},
                {QStringLiteral("usage"), QJsonObject{{QStringLiteral("input_tokens"), 321}, {QStringLiteral("output_tokens"), 7}}},
            }}}),
        }));

        QNetworkAccessManager network;
        ProviderTaskModel model(&network, m_database.path());
        std::optional<TaskModel::Outcome> outcome;
        model.send(QStringLiteral("openai"), QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-priced")}, {QStringLiteral("stream"), true}},
                   [&](const TaskModel::Outcome &result) { outcome = result; });
        QTRY_VERIFY(outcome.has_value());
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");

        QVERIFY2(outcome->ok, qPrintable(outcome->message));
        QCOMPARE(outcome->text, QStringLiteral("{\"summary\": \"ok\"}"));
        QCOMPARE(outcome->inputTokens, 321);
        QCOMPARE(outcome->outputTokens, 7);
        QCOMPARE(openai.paths.value(0), QStringLiteral("/v1/responses"));
    }

    // A tool call in the stream reaches the runner, so a task can use tools.
    void theProviderModelReportsToolCalls()
    {
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        const auto event = [](const QString &type, QJsonObject fields) {
            fields.insert(QStringLiteral("type"), type);
            return fields;
        };
        openai.responses.append(FakeOpenAI::sse({
            event(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), QStringLiteral("r2")}}}}),
            event(QStringLiteral("response.output_item.done"), {{QStringLiteral("item"), QJsonObject{
                {QStringLiteral("type"), QStringLiteral("function_call")},
                {QStringLiteral("call_id"), QStringLiteral("call-7")},
                {QStringLiteral("name"), QStringLiteral("read_file")},
                {QStringLiteral("arguments"), QStringLiteral("{\"fileId\":\"a.md\"}")},
            }}}),
            event(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), QStringLiteral("r2")}}}}),
        }));

        QNetworkAccessManager network;
        ProviderTaskModel model(&network, m_database.path());
        std::optional<TaskModel::Outcome> outcome;
        model.send(QStringLiteral("openai"), QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-priced")}, {QStringLiteral("stream"), true}},
                   [&](const TaskModel::Outcome &result) { outcome = result; });
        QTRY_VERIFY(outcome.has_value());
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");

        QVERIFY2(outcome->ok, qPrintable(outcome->message));
        QCOMPARE(outcome->toolCalls.size(), 1);
        QCOMPARE(outcome->toolCalls.first().value(QStringLiteral("callId")).toString(), QStringLiteral("call-7"));
        QCOMPARE(outcome->toolCalls.first().value(QStringLiteral("name")).toString(), QStringLiteral("read_file"));
        QCOMPARE(outcome->toolCalls.first().value(QStringLiteral("arguments")).toString(), QStringLiteral("{\"fileId\":\"a.md\"}"));
    }

    // --- Running ----------------------------------------------------------

    void runsAQueuedTaskToACompletedResult()
    {
        const QString id = task(agent(QStringLiteral("local"), QStringLiteral("local-test")));
        QSignalSpy changed(m_runner.get(), &TaskRunner::taskChanged);

        m_runner->tick();
        QCOMPARE(status(id), TaskLifecycle::running);
        QCOMPARE(m_log->sent.size(), 1);
        QCOMPARE(m_log->sent.first()->provider, QStringLiteral("local"));
        // The Agent's own output cap (the default Agent's 4000).
        QCOMPARE(m_log->sent.first()->body.value(QStringLiteral("max_tokens")).toInt(), 4000);

        answer(0, {true, resultJson(), 120, 40, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::completed);

        const QVariantMap done = load(id);
        QCOMPARE(done.value(QStringLiteral("result")).toMap().value(QStringLiteral("summary")).toString(), QStringLiteral("Done {really}."));
        QCOMPARE(done.value(QStringLiteral("usage")).toMap().value(QStringLiteral("inputTokens")).toLongLong(), 120);
        QCOMPARE(budget(id, QStringLiteral("chargedMicros")), 0);
        QCOMPARE(m_runner->activeCount(), 0);
        QVERIFY(changed.size() >= 2);
    }

    void aBadReplyIsRetriedWithItsReason()
    {
        const QString id = task(agent(QStringLiteral("local"), QStringLiteral("local-test"), {{QStringLiteral("maxAttempts"), 2}}));

        m_runner->tick();
        answer(0, {true, resultJson(QStringLiteral("Something else")), 10, 10, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::queued);
        QVERIFY(load(id).value(QStringLiteral("checkpoint")).toMap().value(QStringLiteral("lastError")).toString().contains(QStringLiteral("It works")));

        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 2);
        const QString retryPrompt =
            m_log->sent.at(1)->body.value(QStringLiteral("messages")).toArray().at(1).toObject().value(QStringLiteral("content")).toString();
        QVERIFY(retryPrompt.contains(QStringLiteral("previous attempt was not accepted")));

        answer(1, {true, QStringLiteral("no json at all"), 10, 10, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::failed);
        QCOMPARE(load(id).value(QStringLiteral("attempt")).toInt(), 2);
    }

    void providerFailuresUseAttemptsAndUnbilledOnesCostNothing()
    {
        const QVariantMap worker = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"), {{QStringLiteral("maxAttempts"), 1}});
        const QString id = task(worker, {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}});

        m_runner->tick();
        QVERIFY(budget(id, QStringLiteral("reservedMicros")) > 0);
        answer(0, {false, {}, -1, -1, QStringLiteral("Connection refused")});
        QTRY_COMPARE(status(id), TaskLifecycle::failed);
        QCOMPARE(budget(id, QStringLiteral("chargedMicros")), 0);
        QCOMPARE(budget(id, QStringLiteral("reservedMicros")), 0);
    }

    // One that may have been billed for an unknown amount is charged the
    // most it could have cost: a cap is never passed unnoticed.
    void aRequestThatMayBeBilledIsChargedItsReservation()
    {
        const QVariantMap worker = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"), {{QStringLiteral("maxAttempts"), 1}});
        const QString id = task(worker, {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}});

        m_runner->tick();
        const qint64 reserved = budget(id, QStringLiteral("reservedMicros"));
        QVERIFY(reserved > 0);
        TaskModel::Outcome lost{false, {}, -1, -1, QStringLiteral("Timed out")};
        lost.mayBeBilled = true;
        answer(0, lost);
        QTRY_COMPARE(status(id), TaskLifecycle::failed);
        QCOMPARE(budget(id, QStringLiteral("chargedMicros")), reserved);
        QCOMPARE(budget(id, QStringLiteral("reservedMicros")), 0);
    }

    // The real adapter tells a refusal from a request that vanished, and
    // doesn't resend the second kind on a paid connection.
    void theProviderModelSaysWhatMayBeBilled()
    {
        QTcpServer vanishing; // reads a request, then hangs up
        int received = 0;
        connect(&vanishing, &QTcpServer::newConnection, this, [&] {
            while (QTcpSocket *socket = vanishing.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [socket, &received] {
                    if (socket->readAll().contains("\"model\"")) {
                        ++received;
                        socket->abort();
                    }
                });
            }
        });
        QVERIFY(vanishing.listen(QHostAddress::LocalHost));
        FakeOpenAI refusing;
        refusing.statuses = {400};

        const auto send = [&](const QString &baseUrl) {
            QNetworkAccessManager network; // its own, so no connection is reused
            ProviderTaskModel model(&network, [baseUrl](const QString &) { return AIProvider::OpenAIConfig{QStringLiteral("test-key"), QUrl(baseUrl)}; });
            std::optional<TaskModel::Outcome> outcome;
            model.send(QStringLiteral("openai"), QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-priced")}, {QStringLiteral("stream"), true}},
                       [&](const TaskModel::Outcome &result) { outcome = result; });
            // Windows takes about 2 s to report each refused connection, and
            // both Qt and the transport try again before giving up.
            (void)QTest::qWaitFor([&] { return outcome.has_value(); }, 60000);
            return outcome;
        };

        const auto refused = send(refusing.baseUrl());
        QVERIFY2(refused, "no answer in time");
        QVERIFY(!refused->ok);
        QVERIFY(!refused->mayBeBilled);

        const auto lost = send(QStringLiteral("http://127.0.0.1:%1/v1").arg(vanishing.serverPort()));
        QVERIFY2(lost, "no answer in time");
        QVERIFY(!lost->ok);
        QVERIFY(lost->mayBeBilled);
        QTest::qWait(1500); // longer than the first retry's delay
        QCOMPARE(received, 1);

        const quint16 port = vanishing.serverPort();
        vanishing.close();
        const auto unreached = send(QStringLiteral("http://127.0.0.1:%1/v1").arg(port));
        QVERIFY2(unreached, "no answer in time");
        QVERIFY(!unreached->ok);
        QVERIFY2(!unreached->mayBeBilled, qPrintable(unreached->message));
    }

    // A reasoning model's thinking goes back with its tool calls, exactly as
    // it came (docs: store is off, so nothing is kept at the provider).
    void reasoningIsSentBackWithToolResults()
    {
        ModelCatalogCache::applyDiscovery(
            m_cachePath, QStringLiteral("openai"),
            {QVariantMap{{QStringLiteral("modelId"), QStringLiteral("gpt-6.1-terra")}, {QStringLiteral("createdAt"), 0}, {QStringLiteral("ownedBy"), QStringLiteral("openai")}}}
        );
        const QString id = task(agent(QStringLiteral("openai"), QStringLiteral("gpt-6.1-terra")), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}});
        m_runner->tick();
        QCOMPARE(m_log->sent.size(), 1);
        QCOMPARE(m_log->sent.first()->body.value(QStringLiteral("include")).toArray(), QJsonArray{QStringLiteral("reasoning.encrypted_content")});

        const QJsonObject reasoning{{QStringLiteral("type"), QStringLiteral("reasoning")}, {QStringLiteral("id"), QStringLiteral("rs_1")}, {QStringLiteral("summary"), QJsonArray{}}, {QStringLiteral("encrypted_content"), QStringLiteral("opaque")}};
        const QJsonObject call{{QStringLiteral("type"), QStringLiteral("function_call")}, {QStringLiteral("id"), QStringLiteral("fc_1")}, {QStringLiteral("call_id"), QStringLiteral("c1")}, {QStringLiteral("name"), QStringLiteral("read_file")}, {QStringLiteral("arguments"), QStringLiteral("{}")}};
        TaskModel::Outcome round{true, {}, 100, 20, {}};
        round.toolCalls = {{{QStringLiteral("callId"), QStringLiteral("c1")}, {QStringLiteral("name"), QStringLiteral("read_file")}, {QStringLiteral("arguments"), QStringLiteral("{}")}}};
        round.outputItems = {reasoning, call};
        answer(0, round);
        QTRY_COMPARE(m_log->sent.size(), 2);

        const QJsonArray input = m_log->sent.at(1)->body.value(QStringLiteral("input")).toArray();
        QCOMPARE(input.size(), 4);
        QCOMPARE(input.at(1).toObject(), reasoning);
        QCOMPARE(input.at(2).toObject(), call);
        QCOMPARE(input.at(3).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("function_call_output"));
        QCOMPARE(input.at(3).toObject().value(QStringLiteral("call_id")).toString(), QStringLiteral("c1"));
        // It isn't kept in Archivist's records either.
        QVERIFY(!QJsonDocument::fromVariant(AgentTasks::events(m_database, id)).toJson().contains("opaque"));
    }

    // A delegated task runs commands on the shared engine: the round holds
    // (no model request, nothing polled) until the job ends, and the next
    // request carries the job's final outcome, not "still running".
    void aTaskWaitsForItsCommandWithoutPolling()
    {
        const QString python = QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()
            ? QStandardPaths::findExecutable(QStringLiteral("python")) : QStandardPaths::findExecutable(QStringLiteral("python3"));
        if (python.isEmpty()) {
            QSKIP("python3 is needed to run a portable command");
        }
        ExecutionTools::registerExecutionTools();
        QTemporaryDir folder;
        QFile script(folder.filePath(QStringLiteral("check.py")));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("import time\ntime.sleep(0.6)\nprint('3 checks passed')\n");
        script.close();
        const QString libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("name"), QStringLiteral("Checks")}, {QStringLiteral("rootPath"), folder.path()}})
                                      .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        QVERIFY(!libraryId.isEmpty());

        // Without code.execute it isn't offered.
        const QString readOnly = AgentTasks::createTask(m_database, {{QStringLiteral("agentId"), agent(QStringLiteral("local"), QStringLiteral("local-test")).value(QStringLiteral("id"))},
                                                                     {QStringLiteral("libraryId"), libraryId},
                                                                     {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Look")}, {QStringLiteral("objective"), QStringLiteral("Look.")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("Looked")}}}}})
                                     .value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        QStringList names;
        for (const QVariant &tool : TaskExecutor::toolsFor(m_database, load(readOnly))) {
            names.append(tool.toMap().value(QStringLiteral("name")).toString());
        }
        QVERIFY(names.contains(QStringLiteral("read_file")));
        QVERIFY(!names.contains(QStringLiteral("run_command")));
        // Asked for anyway: refused by the engine's policy and recorded.
        AgentTasks::start(m_database, readOnly);
        const QVariantMap refused = TaskExecutor::execute(m_database, load(readOnly), 1, {QStringLiteral("x1"), QStringLiteral("run_command"), QStringLiteral("{\"argv\":[\"ls\"]}")});
        QCOMPARE(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("permission_denied"));
        QVERIFY2(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("message")).toString().contains(QStringLiteral("code.execute")),
                 qPrintable(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("message")).toString()));
        QCOMPARE(TaskExecutor::records(m_database, readOnly).value(0).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("refused"));
        AgentTasks::cancel(m_database, readOnly);

        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"),
                                         {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed}}});
        const QString id = AgentTasks::createTask(m_database, {{QStringLiteral("agentId"), worker.value(QStringLiteral("id"))},
                                                               {QStringLiteral("libraryId"), libraryId},
                                                               {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Run the checks")}, {QStringLiteral("objective"), QStringLiteral("Run check.py.")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("The checks ran")}}}}})
                               .value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 1);
        QVERIFY(QJsonDocument(m_log->sent.first()->body).toJson().contains("\"run_command\""));

        TaskModel::Outcome round{true, {}, 100, 20, {}};
        const QString arguments = QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("argv"), QJsonArray{python, QStringLiteral("check.py")}}, {QStringLiteral("cwd"), QString()}, {QStringLiteral("kind"), QStringLiteral("test")}, {QStringLiteral("timeoutSeconds"), 60}, {QStringLiteral("waitSeconds"), 30}, {QStringLiteral("network"), false}}).toJson(QJsonDocument::Compact));
        round.toolCalls = {{{QStringLiteral("callId"), QStringLiteral("c1")}, {QStringLiteral("name"), QStringLiteral("run_command")}, {QStringLiteral("arguments"), arguments}}};
        QElapsedTimer timer;
        timer.start();
        answer(0, round);
        // The runner's thread isn't blocked by the command, and no request
        // goes out while it runs.
        QVERIFY2(timer.elapsed() < 500, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(m_log->sent.size(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(m_log->sent.size(), 2, 15000);

        const QJsonArray messages = m_log->sent.at(1)->body.value(QStringLiteral("messages")).toArray();
        const QByteArray toolOutput = messages.last().toObject().value(QStringLiteral("content")).toString().toUtf8();
        QVERIFY2(toolOutput.contains("\"status\":\"completed\""), toolOutput.left(1500).constData());
        QVERIFY(toolOutput.contains("3 checks passed"));
        QVERIFY(!toolOutput.contains("Still running"));
        bool waited = false;
        for (const QVariant &event : AgentTasks::events(m_database, id)) {
            waited = waited || event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("tool.waiting");
        }
        QVERIFY(waited);
        AgentTasks::cancel(m_database, id);
    }

    // Scenario C, deterministic: a task with "Work on its own branch" starts
    // a worktree, runs the fixture's test (fails), fixes the code with
    // edit_file (written directly there, no proposal), runs the test again
    // (passes) and commits. The person's checkout is never touched.
    void aTaskFixesABugOnItsOwnBranch()
    {
        const QString python = QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()
            ? QStandardPaths::findExecutable(QStringLiteral("python")) : QStandardPaths::findExecutable(QStringLiteral("python3"));
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (python.isEmpty() || git.isEmpty()) {
            QSKIP("python3 and git are needed");
        }
        ExecutionTools::registerExecutionTools();
        TaskWorktreeTools::registerTaskWorktreeTools();
        QTemporaryDir parent;
        const QString repo = parent.filePath(QStringLiteral("calc"));
        QDir().mkpath(repo);
        const auto run = [&](const QStringList &arguments) {
            QProcess process;
            process.setWorkingDirectory(repo);
            process.start(git, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Fixture"), QStringLiteral("-c"), QStringLiteral("user.email=fixture@example.invalid")} + arguments);
            process.waitForFinished(30000);
            return process.exitCode();
        };
        const auto write = [&](const QString &name, const QByteArray &text) {
            QFile file(QDir(repo).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        QCOMPARE(run({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")}), 0);
        write(QStringLiteral("calc.py"), "def add(a, b):\n    return a - b\n");
        // The independent check: the task can't redefine success.
        write(QStringLiteral("test_calc.py"), "import sys\nfrom calc import add\nok = add(2, 3) == 5\nprint('1 passed' if ok else 'FAILED: add(2, 3) != 5')\nsys.exit(0 if ok else 1)\n");
        QCOMPARE(run({QStringLiteral("add"), QStringLiteral(".")}), 0);
        QCOMPARE(run({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Fixture")}), 0);
        const QString libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), repo}}).value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, libraryId);

        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"),
                                         {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed, AgentPolicy::codeWorktree}}});
        const QString id = AgentTasks::createTask(m_database, {{QStringLiteral("agentId"), worker.value(QStringLiteral("id"))},
                                                               {QStringLiteral("libraryId"), libraryId},
                                                               {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Fix add")}, {QStringLiteral("objective"), QStringLiteral("Make test_calc.py pass.")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("test_calc.py passes")}}}}})
                               .value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 1);
        const QByteArray offered = QJsonDocument(m_log->sent.first()->body).toJson();
        QVERIFY(offered.contains("\"worktree_start\""));
        // No edits before the worktree exists.
        QVERIFY(!offered.contains("\"edit_file\""));

        const auto call = [](const QString &name, const QJsonObject &arguments) {
            TaskModel::Outcome round{true, {}, 100, 20, {}};
            round.toolCalls = {{{QStringLiteral("callId"), QStringLiteral("c-") + name}, {QStringLiteral("name"), name},
                                {QStringLiteral("arguments"), QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}}};
            return round;
        };
        // -B: a same-size edit within the same second would otherwise reuse
        // the stale bytecode from the first run.
        const QJsonObject test{{QStringLiteral("argv"), QJsonArray{python, QStringLiteral("-B"), QStringLiteral("test_calc.py")}}, {QStringLiteral("cwd"), QString()}, {QStringLiteral("kind"), QStringLiteral("test")},
                               {QStringLiteral("timeoutSeconds"), 60}, {QStringLiteral("waitSeconds"), 30}, {QStringLiteral("network"), false}};
        const auto lastOutput = [this](int index) {
            const QJsonArray messages = m_log->sent.at(index)->body.value(QStringLiteral("messages")).toArray();
            return messages.last().toObject().value(QStringLiteral("content")).toString();
        };

        answer(0, call(QStringLiteral("worktree_start"), {{QStringLiteral("branch"), QString()}}));
        QTRY_COMPARE(m_log->sent.size(), 2);
        QVERIFY2(lastOutput(1).contains(QStringLiteral("\"created\":true")), qPrintable(lastOutput(1)));
        QVERIFY(QJsonDocument(m_log->sent.at(1)->body).toJson().contains("\"edit_file\""));

        answer(1, call(QStringLiteral("run_command"), test));
        QTRY_COMPARE_WITH_TIMEOUT(m_log->sent.size(), 3, 15000);
        QVERIFY2(lastOutput(2).contains(QStringLiteral("\"status\":\"failed\"")), qPrintable(lastOutput(2)));

        answer(2, call(QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("calc.py")},
                                                      {QStringLiteral("edits"), QJsonArray{QJsonObject{{QStringLiteral("oldText"), QStringLiteral("a - b")}, {QStringLiteral("newText"), QStringLiteral("a + b")}}}}}));
        QTRY_COMPARE(m_log->sent.size(), 4);
        QVERIFY2(lastOutput(3).contains(QStringLiteral("\"applied\":true")), qPrintable(lastOutput(3)));

        answer(3, call(QStringLiteral("run_command"), test));
        QTRY_COMPARE_WITH_TIMEOUT(m_log->sent.size(), 5, 15000);
        QVERIFY2(lastOutput(4).contains(QStringLiteral("\"status\":\"completed\"")), qPrintable(lastOutput(4)));

        answer(4, call(QStringLiteral("git_commit"), {{QStringLiteral("message"), QStringLiteral("Fix add")}, {QStringLiteral("paths"), QJsonArray{}}}));
        QTRY_COMPARE(m_log->sent.size(), 6);
        QVERIFY2(lastOutput(5).contains(QStringLiteral("\"pushed\":false")), qPrintable(lastOutput(5)));

        // The person's checkout still has the bug and no new commit; the
        // branch has the fix, with the task in its trailer.
        QFile original(QDir(repo).filePath(QStringLiteral("calc.py")));
        QVERIFY(original.open(QIODevice::ReadOnly));
        QVERIFY(original.readAll().contains("a - b"));
        const QVariantMap task = load(id);
        const auto library = LibraryRepository::libraryById(m_database, task.value(QStringLiteral("worktreeLibraryId")).toString());
        QVERIFY(library);
        QFile changed(QDir(library->value(QStringLiteral("rootPath")).toString()).filePath(QStringLiteral("calc.py")));
        QVERIFY(changed.open(QIODevice::ReadOnly));
        QVERIFY(changed.readAll().contains("a + b"));
        QProcess log;
        log.start(git, {QStringLiteral("-C"), library->value(QStringLiteral("rootPath")).toString(), QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")});
        log.waitForFinished(30000);
        QVERIFY(QString::fromUtf8(log.readAllStandardOutput()).contains(QStringLiteral("Archivist-Task: ") + id));
        QCOMPARE(run({QStringLiteral("rev-list"), QStringLiteral("--count"), QStringLiteral("main")}), 0);
        QVERIFY(AIEditProposals::proposalsByChat(m_database, QString()).isEmpty());

        // Audit §14: what a reviewer is shown tells committed, uncommitted
        // and failed work apart, from Git and the job records.
        QFile leftover(QDir(library->value(QStringLiteral("rootPath")).toString()).filePath(QStringLiteral("notes.txt")));
        QVERIFY(leftover.open(QIODevice::WriteOnly));
        leftover.write("unfinished\n");
        leftover.close();
        const QString report = TaskWorktreeTools::workReport(m_database, load(id));
        QVERIFY2(report.contains(QStringLiteral("Commits:\n")) && report.contains(QStringLiteral("Fix add")), qPrintable(report));
        QVERIFY2(report.contains(QStringLiteral("Uncommitted:\n")) && report.contains(QStringLiteral("notes.txt")), qPrintable(report));
        QStringList statuses;
        for (const QVariant &job : CommandJobs::jobs(m_database, QString(), id, 20)) {
            statuses.prepend(job.toMap().value(QStringLiteral("status")).toString());
        }
        QCOMPARE(statuses, (QStringList{CommandJobs::failed, CommandJobs::completed}));
        AgentTasks::cancel(m_database, id);
    }

    void paidRequestsAreReservedAndChargedFromReportedUsage()
    {
        // An Agent with no output cap gets the runner's, so the request has
        // a price ceiling.
        QVariantMap worker = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"));
        worker = AgentRepository::updateAgent(
            m_database,
            worker.value(QStringLiteral("id")).toString(),
            {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("maxOutputTokens"), QVariant::fromValue(nullptr)}}}},
            m_cachePath
        );
        const QString id = task(worker, {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}});

        m_runner->tick();
        QCOMPARE(m_log->sent.first()->body.value(QStringLiteral("max_output_tokens")).toInt(), 1000);
        // Prompt estimate plus the whole output cap at 8 USD per million.
        QVERIFY(budget(id, QStringLiteral("reservedMicros")) >= 8000);

        answer(0, {true, resultJson(), 1000, 500, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::completed);
        QCOMPARE(budget(id, QStringLiteral("chargedMicros")), 6000);
        QCOMPARE(budget(id, QStringLiteral("confirmedMicros")), 0); // the provider gave tokens, not a bill
        QCOMPARE(budget(id, QStringLiteral("reservedMicros")), 0);
    }

    void unknownPricesAndShortBudgetsWaitForAPerson()
    {
        const QString unpriced = task(
            agent(QStringLiteral("openai"), QStringLiteral("gpt-unpriced")),
            {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}}
        );
        const QString poor = task(
            agent(QStringLiteral("openai"), QStringLiteral("gpt-priced")),
            {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100}}}}
        );

        m_runner->tick();
        QVERIFY(m_log->sent.isEmpty());
        QCOMPARE(status(unpriced), TaskLifecycle::waitingInput);
        QCOMPARE(load(unpriced).value(QStringLiteral("statusReason")).toString(), QStringLiteral("price_unknown"));
        QCOMPARE(status(poor), TaskLifecycle::waitingInput);
        QCOMPARE(load(poor).value(QStringLiteral("statusReason")).toString(), QStringLiteral("budget_exhausted"));
        QCOMPARE(budget(poor, QStringLiteral("chargedMicros")), 0);
    }

    void concurrencyIsLimited()
    {
        makeRunner(1);
        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"));
        const QString first = task(worker);
        const QString second = task(worker);

        m_runner->tick();
        m_runner->tick();
        QCOMPARE(m_log->sent.size(), 1);
        QCOMPARE(status(second), TaskLifecycle::queued);

        answer(0, {true, resultJson(), 1, 1, {}});
        QTRY_COMPARE(status(first), TaskLifecycle::completed);
        QTRY_COMPARE(m_log->sent.size(), 2); // the runner woke itself
        QCOMPARE(status(second), TaskLifecycle::running);
    }

    void cancellingMidRequestAbortsItAndChargesTheReservation()
    {
        const QVariantMap worker = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"));
        const QString id = task(worker, {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1'000'000}}}});

        m_runner->tick();
        const qint64 reserved = budget(id, QStringLiteral("reservedMicros"));
        AgentTasks::cancel(m_database, id, QStringLiteral("redirected"));

        m_runner->tick();
        QVERIFY(m_log->sent.first()->aborted);
        QCOMPARE(m_runner->activeCount(), 0);
        QCOMPARE(status(id), TaskLifecycle::cancelled);
        QCOMPARE(budget(id, QStringLiteral("chargedMicros")), reserved);

        // A late answer from the aborted request changes nothing.
        answer(0, {true, resultJson(), 1, 1, {}});
        QTest::qWait(30);
        QCOMPARE(status(id), TaskLifecycle::cancelled);
    }

    void pausingMidRequestAbortsAndResumeRunsItAgain()
    {
        const QString id = task(agent(QStringLiteral("local"), QStringLiteral("local-test")));
        m_runner->tick();
        AgentTasks::pause(m_database, id);
        m_runner->tick();
        QVERIFY(m_log->sent.first()->aborted);
        QCOMPARE(status(id), TaskLifecycle::paused);

        AgentTasks::resume(m_database, id);
        m_runner->tick();
        QCOMPARE(m_log->sent.size(), 2);
        answer(1, {true, resultJson(), 1, 1, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::completed);
    }

    void theServiceStartsOnItsOwnThreadAndStopsCleanly()
    {
        // A task left running by a "previous process" is recovered on start.
        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"));
        const QString id = task(worker);
        AgentTasks::start(m_database, id);

        // Nothing listens here, so the retried round fails fast and offline.
        qputenv("ARCHIVIST_LOCAL_AI_URL", "http://127.0.0.1:9/v1");
        TaskService service;
        QVERIFY(service.start(m_database.path()));
        QVERIFY(service.ready());

        const auto reasons = [&] {
            QStringList list;
            for (const QVariant &event : AgentTasks::events(m_database, id)) {
                list.append(event.toMap().value(QStringLiteral("payload")).toMap().value(QStringLiteral("reason")).toString());
            }
            return list;
        };
        QVERIFY(reasons().contains(QStringLiteral("interrupted")));
        // Then the runner claimed it again on its own thread, and the
        // unreachable server used up its last attempt.
        QTRY_COMPARE_WITH_TIMEOUT(status(id), TaskLifecycle::failed, 15000);
        QCOMPARE(load(id).value(QStringLiteral("attempt")).toInt(), 2);
        service.stop();
        qunsetenv("ARCHIVIST_LOCAL_AI_URL");
        QVERIFY(!service.ready());
    }

    // Quitting the app is a deliberate stop, not a crash: the task in
    // flight is checkpointed and the next start continues the same attempt.
    void quittingTheAppCheckpointsRunningWork()
    {
        const QString id = task(agent(QStringLiteral("local"), QStringLiteral("local-test")));

        // A model that never answers, on the service's own thread.
        struct Held
        {
            std::atomic<int> sent{0};
            std::atomic<int> aborted{0};
        };
        auto held = std::make_shared<Held>();
        class HeldModel final : public TaskModel
        {
        public:
            explicit HeldModel(std::shared_ptr<Held> held)
                : m_held(std::move(held))
            {
            }
            void send(const QString &, const QJsonObject &, Callback done) override
            {
                m_done = std::move(done);
                ++m_held->sent;
            }
            void abort() override { ++m_held->aborted; }

        private:
            std::shared_ptr<Held> m_held;
            Callback m_done;
        };

        TaskService service;
        service.setModelFactory([held]() { return std::make_unique<HeldModel>(held); });
        QVERIFY(service.start(m_database.path()));
        QTRY_COMPARE_WITH_TIMEOUT(held->sent.load(), 1, 5000);
        QCOMPARE(status(id), TaskLifecycle::running);

        QElapsedTimer timer;
        timer.start();
        service.stop(TaskRunner::Shutdown::Graceful, 200); // what the app's aboutToQuit calls
        QVERIFY(timer.elapsed() < 5000);
        QCOMPARE(held->aborted.load(), 1);
        QCOMPARE(status(id), TaskLifecycle::queued);
        QCOMPARE(load(id).value(QStringLiteral("statusReason")).toString(), QStringLiteral("shutdown"));
        QVERIFY(load(id).value(QStringLiteral("checkpoint")).toMap().value(QStringLiteral("continuation")).toBool());

        // The next start continues it: no recovery, no attempt spent.
        TaskService next;
        next.setModelFactory([held]() { return std::make_unique<HeldModel>(held); });
        QVERIFY(next.start(m_database.path()));
        QTRY_COMPARE_WITH_TIMEOUT(held->sent.load(), 2, 5000);
        QCOMPARE(load(id).value(QStringLiteral("attempt")).toInt(), 1);
        QCOMPARE(load(id).value(QStringLiteral("statusReason")).toString(), QStringLiteral("continuing"));
        next.stop(TaskRunner::Shutdown::Checkpoint);
        bool recovered = false;
        for (const QVariant &event : AgentTasks::events(m_database, id)) {
            recovered = recovered || event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("task.recovered");
        }
        QVERIFY(!recovered);
    }

    // A task on a Library that is a subfolder of a repository: its worktree
    // opens at the same subfolder, and its Git status, commit and the
    // reviewer's report cover only that folder, even when something else in
    // the worktree changed.
    void aSubfolderTaskKeepsItsGitToItsFolder()
    {
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (git.isEmpty()) {
            QSKIP("git is needed");
        }
        ExecutionTools::registerExecutionTools();
        TaskWorktreeTools::registerTaskWorktreeTools();
        QTemporaryDir parent;
        const QString repo = parent.filePath(QStringLiteral("mono"));
        const auto run = [&](const QString &where, const QStringList &arguments) {
            QProcess process;
            process.setWorkingDirectory(where);
            process.start(git, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Fixture"), QStringLiteral("-c"), QStringLiteral("user.email=fixture@example.invalid")} + arguments);
            process.waitForFinished(30000);
            return QString::fromUtf8(process.readAllStandardOutput());
        };
        const auto write = [](const QString &path, const QByteArray &text) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(text);
        };
        QDir().mkpath(repo);
        run(repo, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        write(QDir(repo).filePath(QStringLiteral("app/calc.py")), "def add(a, b):\n    return a - b\n");
        write(QDir(repo).filePath(QStringLiteral("private/secret.txt")), "PRIVMARK one\n");
        run(repo, {QStringLiteral("add"), QStringLiteral("-A")});
        run(repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Fixture")});
        const QString libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), QDir(repo).filePath(QStringLiteral("app"))}})
                                      .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, libraryId);
        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"),
                                         {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::codeWorktree}}});
        const QString id = AgentTasks::createTask(m_database, {{QStringLiteral("agentId"), worker.value(QStringLiteral("id"))},
                                                               {QStringLiteral("libraryId"), libraryId},
                                                               {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Fix add")}, {QStringLiteral("objective"), QStringLiteral("Fix add.")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("add adds")}}}}})
                               .value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        const auto call = [](const QString &name, const QJsonObject &arguments) {
            TaskModel::Outcome round{true, {}, 100, 20, {}};
            round.toolCalls = {{{QStringLiteral("callId"), QStringLiteral("c-") + name}, {QStringLiteral("name"), name},
                                {QStringLiteral("arguments"), QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}}};
            return round;
        };
        const auto lastOutput = [this](int index) {
            return m_log->sent.at(index)->body.value(QStringLiteral("messages")).toArray().last().toObject().value(QStringLiteral("content")).toString();
        };
        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 1);
        answer(0, call(QStringLiteral("worktree_start"), {{QStringLiteral("branch"), QString()}}));
        QTRY_COMPARE(m_log->sent.size(), 2);
        const auto library = LibraryRepository::libraryById(m_database, load(id).value(QStringLiteral("worktreeLibraryId")).toString());
        QVERIFY(library);
        const QString root = library->value(QStringLiteral("rootPath")).toString();
        // The worktree Library is the same subfolder, not the whole checkout.
        QCOMPARE(QFileInfo(root).fileName(), QStringLiteral("app"));
        const QString top = QFileInfo(root).absolutePath();
        // Something outside the Library changed in the worktree.
        write(QDir(top).filePath(QStringLiteral("private/secret.txt")), "PRIVMARK changed\n");

        answer(1, call(QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("calc.py")},
                                                      {QStringLiteral("edits"), QJsonArray{QJsonObject{{QStringLiteral("oldText"), QStringLiteral("a - b")}, {QStringLiteral("newText"), QStringLiteral("a + b")}}}}}));
        QTRY_COMPARE(m_log->sent.size(), 3);
        answer(2, call(QStringLiteral("git_status"), {}));
        QTRY_COMPARE(m_log->sent.size(), 4);
        QVERIFY2(lastOutput(3).contains(QStringLiteral("calc.py")), qPrintable(lastOutput(3)));
        QVERIFY2(!lastOutput(3).contains(QStringLiteral("private")), qPrintable(lastOutput(3)));
        answer(3, call(QStringLiteral("git_commit"), {{QStringLiteral("message"), QStringLiteral("Fix add")}, {QStringLiteral("paths"), QJsonArray{}}}));
        QTRY_COMPARE(m_log->sent.size(), 5);
        QVERIFY2(lastOutput(4).contains(QStringLiteral("\"pushed\":false")), qPrintable(lastOutput(4)));
        QVERIFY2(!lastOutput(4).contains(QStringLiteral("private")), qPrintable(lastOutput(4)));

        // The commit holds only the Library's change; the outside change
        // stays uncommitted, and the reviewer's report doesn't name it.
        QCOMPARE(run(top, {QStringLiteral("show"), QStringLiteral("--name-only"), QStringLiteral("--format="), QStringLiteral("HEAD")}).trimmed(), QStringLiteral("app/calc.py"));
        QVERIFY(run(top, {QStringLiteral("status"), QStringLiteral("--porcelain")}).contains(QStringLiteral("private/secret.txt")));
        const QString report = TaskWorktreeTools::workReport(m_database, load(id));
        QVERIFY2(report.contains(QStringLiteral("Fix add")) && report.contains(QStringLiteral("calc.py")), qPrintable(report));
        QVERIFY2(!report.contains(QStringLiteral("private")) && !report.contains(QStringLiteral("PRIVMARK")), qPrintable(report));
        // The person's checkout is untouched.
        QVERIFY(run(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}).trimmed().isEmpty());
        AgentTasks::cancel(m_database, id);
    }

    // Scenario G: Archivist dies while a task's command runs. On the next
    // start the task is recovered, the command is reported as interrupted
    // with an unknown outcome (never as passed, never run again on its own),
    // and the retried attempt is told so.
    void aCrashWhileACommandRunsLeavesNoClaimedResult()
    {
        const QString python = QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()
            ? QStandardPaths::findExecutable(QStringLiteral("python")) : QStandardPaths::findExecutable(QStringLiteral("python3"));
        if (python.isEmpty()) {
            QSKIP("python3 is needed to run a portable command");
        }
        ExecutionTools::registerExecutionTools();
        QTemporaryDir folder;
        QFile script(folder.filePath(QStringLiteral("slow.py")));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("import time\ntime.sleep(30)\nprint('all passed')\n");
        script.close();
        const QString libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("name"), QStringLiteral("Slow")}, {QStringLiteral("rootPath"), folder.path()}})
                                      .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        const QVariantMap worker = agent(QStringLiteral("local"), QStringLiteral("local-test"),
                                         {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed}}});
        const QString id = AgentTasks::createTask(m_database, {{QStringLiteral("agentId"), worker.value(QStringLiteral("id"))},
                                                               {QStringLiteral("libraryId"), libraryId},
                                                               {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Run the suite")}, {QStringLiteral("objective"), QStringLiteral("Run slow.py.")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("The suite ran")}}}}})
                               .value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 1);
        TaskModel::Outcome round{true, {}, 100, 20, {}};
        const QString arguments = QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("argv"), QJsonArray{python, QStringLiteral("slow.py")}}, {QStringLiteral("cwd"), QString()}, {QStringLiteral("kind"), QStringLiteral("test")}, {QStringLiteral("timeoutSeconds"), 120}, {QStringLiteral("waitSeconds"), 0}, {QStringLiteral("network"), false}}).toJson(QJsonDocument::Compact));
        round.toolCalls = {{{QStringLiteral("callId"), QStringLiteral("c1")}, {QStringLiteral("name"), QStringLiteral("run_command")}, {QStringLiteral("arguments"), arguments}}};
        answer(0, round);
        const auto jobOf = [&] {
            return m_database.prepare(QStringLiteral("SELECT id, status FROM tool_jobs WHERE task_id = ?")).bind(1, id).all().value(0);
        };
        QTRY_COMPARE(jobOf().value(QStringLiteral("status")).toString(), CommandJobs::running);
        const QString jobId = jobOf().value(QStringLiteral("id")).toString();

        // The process dies: the runner goes without a word, the task stays
        // running, and the row still says running. (Here the child is
        // stopped and the row put back as a dead process would leave it.)
        m_runner.reset();
        QVERIFY(CommandJobs::cancel(jobId));
        QTRY_VERIFY(jobOf().value(QStringLiteral("status")).toString() != CommandJobs::running);
        m_database.prepare(QStringLiteral("UPDATE tool_jobs SET status = 'running', finished_at = NULL, created_at = '2000-01-01T00:00:00.000Z' WHERE id = ?")).bind(1, jobId).run();
        QCOMPARE(status(id), TaskLifecycle::running);

        makeRunner();
        QCOMPARE(m_runner->recover(), 1);
        QCOMPARE(status(id), TaskLifecycle::queued);
        m_runner->tick();
        QTRY_COMPARE(m_log->sent.size(), 2);

        // The command's record says what is known: it didn't finish.
        const QVariantMap job = CommandJobs::job(m_database, jobId);
        QCOMPARE(job.value(QStringLiteral("status")).toString(), CommandJobs::interrupted);
        QVERIFY(job.value(QStringLiteral("summary")).toMap().value(QStringLiteral("note")).toString().contains(QStringLiteral("unknown")));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) AS n FROM tool_jobs WHERE task_id = ?")).bind(1, id).all().value(0).value(QStringLiteral("n")).toInt(), 1);

        // The retried attempt hears that its earlier command was cut off.
        const QByteArray retried = QJsonDocument(m_log->sent.at(1)->body).toJson();
        QVERIFY2(retried.contains("interrupted"), retried.left(3000).constData());
        QVERIFY(!retried.contains("all passed"));
        AgentTasks::cancel(m_database, id);
    }

    void aRestartRecoversWhatWasRunning()
    {
        const QString id = task(agent(QStringLiteral("local"), QStringLiteral("local-test")));
        m_runner->tick();
        QCOMPARE(status(id), TaskLifecycle::running);

        // The app quits mid-request: the task stays running in the database.
        m_runner.reset();
        QCOMPARE(status(id), TaskLifecycle::running);

        makeRunner();
        QCOMPARE(m_runner->recover(), 1);
        QCOMPARE(status(id), TaskLifecycle::queued);
        m_runner->tick();
        answer(1, {true, resultJson(), 1, 1, {}});
        QTRY_COMPARE(status(id), TaskLifecycle::completed);
    }
};

QTEST_GUILESS_MAIN(CoreTaskRunnerTest)

#include "core_task_runner_test.moc"
