#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/harness_runs.h"
#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_runner.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>

using namespace CoreValues;

// The agent foundation end to end (Orchestration/AGENT_FOUNDATION.md): the
// shipped three-agent harness runs through the real task runner, executor,
// Library tools, review gate and continuation, against a scripted model.
// No network and no paid calls: the model is the only thing faked.
namespace
{
// Who is asking, read from the personality text in the request.
enum class Speaker
{
    Lead,
    Worker,
    Reviewer,
    Unknown,
};

struct Request
{
    Speaker speaker = Speaker::Unknown;
    QJsonObject body;
    QString system;
    QString user;
    // Tool results already in this turn's conversation.
    QJsonArray toolResults;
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
};

class ScriptedModel final : public TaskModel
{
public:
    explicit ScriptedModel(std::shared_ptr<ModelLog> log)
        : m_log(std::move(log))
    {
    }

    void send(const QString &, const QJsonObject &body, Callback done) override
    {
        m_request = std::make_shared<Request>();
        m_request->body = body;
        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        m_request->system = messages.at(0).toObject().value(QStringLiteral("content")).toString();
        m_request->user = messages.at(1).toObject().value(QStringLiteral("content")).toString();
        for (const QJsonValue &message : messages) {
            if (message.toObject().value(QStringLiteral("role")).toString() == QStringLiteral("tool")) {
                m_request->toolResults.append(message);
            }
        }
        for (const QJsonValue &tool : body.value(QStringLiteral("tools")).toArray()) {
            m_request->toolNames.append(tool.toObject().value(QStringLiteral("function")).toObject().value(QStringLiteral("name")).toString());
        }
        m_request->speaker = m_request->system.contains(QStringLiteral("You coordinate."))       ? Speaker::Lead
            : m_request->system.contains(QStringLiteral("You are a careful worker."))            ? Speaker::Worker
            : m_request->system.contains(QStringLiteral("You review."))                          ? Speaker::Reviewer
                                                                                                 : Speaker::Unknown;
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

TaskModel::Outcome text(const QString &reply)
{
    TaskModel::Outcome outcome;
    outcome.ok = true;
    outcome.text = reply;
    outcome.inputTokens = 100;
    outcome.outputTokens = 20;
    return outcome;
}

TaskModel::Outcome toolCall(const QString &callId, const QString &name, const QVariantMap &arguments)
{
    TaskModel::Outcome outcome = text({});
    outcome.toolCalls.append({
        {QStringLiteral("callId"), callId},
        {QStringLiteral("name"), name},
        {QStringLiteral("arguments"), JsonValues::toJsonString(arguments)},
    });
    return outcome;
}

QString result(const QString &summary, const QString &criterion, bool met, const QVariantList &artifacts = {}, const QVariantList &issues = {})
{
    return JsonValues::toJsonString(QVariantMap{
        {QStringLiteral("summary"), summary},
        {QStringLiteral("artifacts"), artifacts},
        {QStringLiteral("outstandingIssues"), issues},
        {QStringLiteral("acceptance"),
         QVariantList{QVariantMap{{QStringLiteral("criterion"), criterion}, {QStringLiteral("met"), met}, {QStringLiteral("evidence"), summary}}}},
    });
}

const QString leadCriterion = QStringLiteral("The answer quotes the launch date and names the file it came from");
const QString workerCriterion = QStringLiteral("The launch date is quoted from notes/plan.md");
const QString reviewCriterion =
    QStringLiteral("The reviewed result meets every acceptance criterion of its assignment, backed by executor evidence where it claims work was done");

QVariantMap delegation(const QString &to = QStringLiteral("worker"), const QString &title = QStringLiteral("Find the launch date"))
{
    return {
        {QStringLiteral("to"), to},
        {QStringLiteral("title"), title},
        {QStringLiteral("objective"), QStringLiteral("Read notes/plan.md and quote the launch date.")},
        {QStringLiteral("context"), QVariantList{QStringLiteral("The notes are in the workspace Library.")}},
        {QStringLiteral("acceptanceCriteria"), QVariantList{workerCriterion}},
    };
}

QString criterionOf(const Request &request)
{
    // The first acceptance criterion listed in the assignment.
    const qsizetype heading = request.user.indexOf(QStringLiteral("## Acceptance criteria\n- "));
    if (heading < 0) {
        return {};
    }
    const qsizetype start = heading + QStringLiteral("## Acceptance criteria\n- ").size();
    return request.user.mid(start, request.user.indexOf(QLatin1Char('\n'), start) - start);
}
}

class CoreAgentHarnessTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;
    QString m_libraryId;
    QString m_assets;
    std::shared_ptr<ModelLog> m_log;
    std::unique_ptr<TaskRunner> m_runner;

    void makeRunner()
    {
        auto log = m_log;
        TaskRunner::Policy policy;
        policy.concurrency = 2;
        policy.pollMs = 10;
        policy.defaultMaxOutputTokens = 500;
        m_runner = std::make_unique<TaskRunner>(
            m_database,
            [log]() { return std::make_unique<ScriptedModel>(log); },
            m_cachePath,
            policy
        );
    }

    QVariantMap shippedSpec()
    {
        QFile file(m_assets + QStringLiteral("/harnesses/three-agent-review.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        return QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
    }

    QVariantMap launch(const QVariantMap &spec, const QString &key = {})
    {
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = m_assets + QStringLiteral("/personalities");
        options.bindings = {{QStringLiteral("workspace"), m_libraryId}};
        options.modelCachePath = m_cachePath;
        options.idempotencyKey = key;
        return HarnessRuns::launch(m_database, spec, options);
    }

    QVariantMap load(const QString &taskId) { return AgentTasks::requireTask(m_database, taskId); }
    QString status(const QString &taskId) { return load(taskId).value(QStringLiteral("status")).toString(); }

    QVariantList tasksOf(const QString &rootId, const QString &memberId)
    {
        QVariantList list;
        for (const QVariant &task : AgentTasks::taskTree(m_database, rootId)) {
            if (task.toMap().value(QStringLiteral("memberId")).toString() == memberId) {
                list.append(task);
            }
        }
        return list;
    }

    int eventCount(const QString &taskId, const QString &type)
    {
        int count = 0;
        for (const QVariant &event : AgentTasks::events(m_database, taskId)) {
            count += event.toMap().value(QStringLiteral("eventType")).toString() == type ? 1 : 0;
        }
        return count;
    }

    template<typename Work>
    QString codeFrom(Work &&work)
    {
        try {
            work();
        } catch (const CoreError &error) {
            return error.details().value(QStringLiteral("code")).toString();
        }
        return {};
    }

    // The happy path: lead delegates, worker reads the file and answers,
    // reviewer accepts, lead answers from the evidence.
    Script cooperative(bool reviewerAcceptsFirst = true)
    {
        auto reviews = std::make_shared<int>(0);
        return [reviewerAcceptsFirst, reviews](const Request &request) -> std::optional<TaskModel::Outcome> {
            switch (request.speaker) {
            case Speaker::Lead:
                if (!request.user.contains(QStringLiteral("## Results from work you delegated"))) {
                    return toolCall(QStringLiteral("lead-1"), TaskExecutor::delegateTool, delegation());
                }
                return text(result(QStringLiteral("The launch date is March 3, from notes/plan.md."), leadCriterion, true));
            case Speaker::Worker:
                if (request.toolResults.isEmpty()) {
                    return toolCall(QStringLiteral("read-1"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), QStringLiteral("notes/plan.md")}});
                }
                return text(result(
                    QStringLiteral("notes/plan.md says the launch is on March 3."),
                    workerCriterion,
                    true,
                    {QVariantMap{{QStringLiteral("kind"), QStringLiteral("file")}, {QStringLiteral("ref"), QStringLiteral("notes/plan.md")}, {QStringLiteral("summary"), QStringLiteral("Launch: March 3")}},
                     QVariantMap{{QStringLiteral("kind"), QStringLiteral("note")}, {QStringLiteral("ref"), QStringLiteral("press-release")}, {QStringLiteral("summary"), QStringLiteral("The press release is ready")}}}
                ));
            case Speaker::Reviewer: {
                const bool accept = request.user.contains(QStringLiteral("VERIFIED by Archivist's executor")) && (reviewerAcceptsFirst || ++*reviews > 1);
                return text(result(
                    accept ? QStringLiteral("The date is backed by the executor's read of notes/plan.md.") : QStringLiteral("Quote the exact line."),
                    reviewCriterion,
                    accept,
                    {},
                    accept ? QVariantList{} : QVariantList{QStringLiteral("Quote the exact line from the file.")}
                ));
            }
            case Speaker::Unknown:
                break;
            }
            return text(QStringLiteral("?"));
        };
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_assets = QStringLiteral(ARCHIVIST_TEST_REPOSITORY_ROOT "/agents");
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();

        m_cachePath = m_directory.filePath(newId() + QStringLiteral(".json"));
        QFile cache(m_cachePath);
        QVERIFY(cache.open(QIODevice::WriteOnly));
        cache.write(R"({"version":1,"providers":{
            "local":{"provider":"local","models":[{"provider":"local","modelId":"llama3.2","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]}
        }})");
        cache.close();

        const QString root = m_directory.filePath(newId());
        QVERIFY(QDir().mkpath(root + QStringLiteral("/notes")));
        QFile notes(root + QStringLiteral("/notes/plan.md"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("# Plan\n\nThe launch date is March 3.\n");
        notes.close();
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, m_libraryId);

        m_log = std::make_shared<ModelLog>();
        m_log->script = cooperative();
        makeRunner();
    }

    void cleanup()
    {
        m_runner.reset();
        m_database.close();
    }

    // --- Assets and the harness file -------------------------------------

    void shippedAssetsParse()
    {
        for (const QString &id : {QStringLiteral("coordinator"), QStringLiteral("worker"), QStringLiteral("reviewer")}) {
            QString error;
            const auto personality = PersonalityAssets::load(m_assets + QStringLiteral("/personalities"), id, &error);
            QVERIFY2(personality, qPrintable(error));
            QCOMPARE(personality->value(QStringLiteral("sha256")).toString().size(), 64);
        }
        QString error;
        const auto spec = HarnessSpec::parse(shippedSpec(), &error);
        QVERIFY2(spec, qPrintable(error));
        QCOMPARE(spec->value(QStringLiteral("coordinator")).toString(), QStringLiteral("lead"));
        QCOMPARE(spec->value(QStringLiteral("specHash")).toString().size(), 64);
    }

    void personalitiesKeepRuntimePolicyOut()
    {
        QString error;
        QVERIFY(!PersonalityAssets::parse(QStringLiteral("---\nid: x\nversion: 1\npermissions: tasks.delegate\n---\nHi"), &error));
        QVERIFY(error.contains(QStringLiteral("permissions")));
        QVERIFY(!PersonalityAssets::parse(QStringLiteral("---\nid: x\nversion: 0\n---\nHi"), &error));
        QVERIFY(!PersonalityAssets::parse(QStringLiteral("id: x\n"), &error));
        const auto crlf = PersonalityAssets::parse(QStringLiteral("---\r\nid: x\r\nversion: 2\r\n---\r\nHello\r\n"));
        const auto lf = PersonalityAssets::parse(QStringLiteral("---\nid: x\nversion: 2\n---\nHello\n"));
        QVERIFY(crlf && lf);
        QCOMPARE(crlf->value(QStringLiteral("sha256")), lf->value(QStringLiteral("sha256")));
    }

    void harnessValidationNamesTheProblem_data()
    {
        QTest::addColumn<QString>("change");
        QTest::addColumn<QString>("expected");
        QTest::newRow("unknown key") << "typo" << "unknown key";
        QTest::newRow("delegate to coordinator") << "toCoordinator" << "nobody delegates to it";
        QTest::newRow("widening") << "widen" << "can't widen";
        QTest::newRow("no delegate permission") << "noDelegate" << "lacks the tasks.delegate";
        QTest::newRow("undeclared scope") << "scope" << "isn't declared";
        QTest::newRow("missing member") << "ghost" << "no member";
        QTest::newRow("newer version") << "version" << "reads harness version 1";
        QTest::newRow("paid without budget") << "paid" << "models.paid";
    }

    void harnessValidationNamesTheProblem()
    {
        QFETCH(QString, change);
        QFETCH(QString, expected);
        QVariantMap spec = shippedSpec();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantList connections = spec.value(QStringLiteral("connections")).toList();
        const auto setMember = [&](int index, const QString &key, const QVariant &value) {
            QVariantMap member = members.at(index).toMap();
            member.insert(key, value);
            members[index] = member;
        };

        if (change == QStringLiteral("typo")) {
            setMember(1, QStringLiteral("permisions"), QVariantList{});
        } else if (change == QStringLiteral("toCoordinator")) {
            connections.append(QVariantMap{{QStringLiteral("from"), QStringLiteral("worker")}, {QStringLiteral("to"), QStringLiteral("lead")}, {QStringLiteral("kind"), QStringLiteral("delegates")}});
        } else if (change == QStringLiteral("widen")) {
            setMember(1, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("workspace.arrange")});
        } else if (change == QStringLiteral("noDelegate")) {
            setMember(0, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read")});
        } else if (change == QStringLiteral("scope")) {
            setMember(1, QStringLiteral("memory"), QVariantMap{{QStringLiteral("libraries"), QVariantList{QStringLiteral("secrets")}}});
        } else if (change == QStringLiteral("ghost")) {
            connections.append(QVariantMap{{QStringLiteral("from"), QStringLiteral("lead")}, {QStringLiteral("to"), QStringLiteral("ghost")}, {QStringLiteral("kind"), QStringLiteral("delegates")}});
        } else if (change == QStringLiteral("version")) {
            spec.insert(QStringLiteral("version"), 2);
        } else if (change == QStringLiteral("paid")) {
            setMember(2, QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("openai")}, {QStringLiteral("model"), QStringLiteral("gpt-x")}});
        }
        spec.insert(QStringLiteral("members"), members);
        spec.insert(QStringLiteral("connections"), connections);

        QString error;
        QVERIFY(!HarnessSpec::parse(spec, &error));
        QVERIFY2(error.contains(expected), qPrintable(error));
    }

    void delegationLoopsAreRefused()
    {
        QVariantMap spec = shippedSpec();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap worker = members.at(1).toMap();
        worker.insert(QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")});
        members[1] = worker;
        QVariantMap reviewer = members.at(2).toMap();
        reviewer.insert(QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")});
        members[2] = reviewer;
        spec.insert(QStringLiteral("members"), members);
        spec.insert(
            QStringLiteral("connections"),
            QVariantList{
                QVariantMap{{QStringLiteral("from"), QStringLiteral("lead")}, {QStringLiteral("to"), QStringLiteral("worker")}, {QStringLiteral("kind"), QStringLiteral("delegates")}},
                QVariantMap{{QStringLiteral("from"), QStringLiteral("worker")}, {QStringLiteral("to"), QStringLiteral("reviewer")}, {QStringLiteral("kind"), QStringLiteral("delegates")}},
                QVariantMap{{QStringLiteral("from"), QStringLiteral("reviewer")}, {QStringLiteral("to"), QStringLiteral("worker")}, {QStringLiteral("kind"), QStringLiteral("delegates")}},
            }
        );
        QString error;
        QVERIFY(!HarnessSpec::parse(spec, &error));
        QVERIFY2(error.contains(QStringLiteral("loops")), qPrintable(error));
    }

    void aChangedPersonalityNeedsANewVersion()
    {
        QTemporaryDir assets;
        QVERIFY(QDir().mkpath(assets.filePath(QStringLiteral("personalities"))));
        for (const QString &id : {QStringLiteral("coordinator"), QStringLiteral("worker"), QStringLiteral("reviewer")}) {
            QVERIFY(QFile::copy(m_assets + QStringLiteral("/personalities/") + id + QStringLiteral(".md"),
                                assets.filePath(QStringLiteral("personalities/") + id + QStringLiteral(".md"))));
        }
        const auto worker = PersonalityAssets::load(assets.filePath(QStringLiteral("personalities")), QStringLiteral("worker"));
        QVERIFY(worker);

        // Lock the worker to its current text, then edit the file.
        QVariantMap spec = shippedSpec();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap member = members.at(1).toMap();
        member.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("id"), QStringLiteral("worker")}, {QStringLiteral("version"), 1}, {QStringLiteral("sha256"), worker->value(QStringLiteral("sha256"))}});
        members[1] = member;
        spec.insert(QStringLiteral("members"), members);

        QFile file(assets.filePath(QStringLiteral("personalities/worker.md")));
        QVERIFY(file.open(QIODevice::Append));
        file.write("\nAlso, be brief.\n");
        file.close();

        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = assets.filePath(QStringLiteral("personalities"));
        options.bindings = {{QStringLiteral("workspace"), m_libraryId}};
        options.modelCachePath = m_cachePath;
        QCOMPARE(codeFrom([&] { HarnessRuns::launch(m_database, spec, options); }), QStringLiteral("PERSONALITY_MISMATCH"));

        // A harness written for v2 refuses the v1 file.
        member.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("id"), QStringLiteral("worker")}, {QStringLiteral("version"), 2}});
        members[1] = member;
        spec.insert(QStringLiteral("members"), members);
        QCOMPARE(codeFrom([&] { HarnessRuns::launch(m_database, spec, options); }), QStringLiteral("PERSONALITY_MISMATCH"));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_harness_runs")).scalar().toInt(), 0);
    }

    void launchingNeedsEveryScopeBound()
    {
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = m_assets + QStringLiteral("/personalities");
        options.modelCachePath = m_cachePath;
        QCOMPARE(codeFrom([&] { HarnessRuns::launch(m_database, shippedSpec(), options); }), QStringLiteral("HARNESS_BINDING"));
    }

    // --- The three-agent run ----------------------------------------------

    void threeAgentsCooperateThroughTheRealRuntime()
    {
        const QVariantMap launched = launch(shippedSpec());
        const QString runId = launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString();
        const QString rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(status(rootId), TaskLifecycle::queued);

        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        // Exactly one request per step: nobody polled while waiting.
        QCOMPARE(m_log->count(Speaker::Lead), 2);
        QCOMPARE(m_log->count(Speaker::Worker), 2);
        QCOMPARE(m_log->count(Speaker::Reviewer), 1);
        QCOMPARE(m_log->count(Speaker::Unknown), 0);

        // Capabilities follow grants and connections.
        for (const auto &request : m_log->requests) {
            if (request->speaker == Speaker::Lead) {
                QVERIFY(request->toolNames.contains(TaskExecutor::delegateTool));
            } else if (request->speaker == Speaker::Worker) {
                QVERIFY(request->toolNames.contains(QStringLiteral("read_file")));
                QVERIFY(!request->toolNames.contains(TaskExecutor::delegateTool));
            } else if (request->speaker == Speaker::Reviewer) {
                QVERIFY(request->toolNames.isEmpty()); // no Library in its memory scope
                QVERIFY(request->user.contains(QStringLiteral("VERIFIED by Archivist's executor")));
                QVERIFY(request->user.contains(QStringLiteral("ASSERTED by the delegate only")));
            }
        }
        // Agents know their collaborators.
        QVERIFY(m_log->requests.first()->user.contains(QStringLiteral("You may delegate with agents_delegate to:\n- Worker (member id \"worker\"): can read_file")));

        // The worker ran a real Library read; the result cites it.
        const QVariantList workers = tasksOf(rootId, QStringLiteral("worker"));
        QCOMPARE(workers.size(), 1);
        const QString workerId = workers.first().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(status(workerId), TaskLifecycle::completed);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("accepted"));
        const QVariantList records = TaskExecutor::records(m_database, workerId);
        QCOMPARE(records.size(), 1);
        const QVariantMap read = records.first().toMap();
        QCOMPARE(read.value(QStringLiteral("toolId")).toString(), QStringLiteral("read_file"));
        QCOMPARE(read.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(read.value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("relativePath")).toString(), QStringLiteral("notes/plan.md"));
        QCOMPARE(read.value(QStringLiteral("outputSha256")).toString().size(), 64);
        // The record keeps a summary and a hash, never the file's text.
        const QString stored = m_database.prepare(QStringLiteral("SELECT COALESCE(output_summary_json, '') || input_json FROM agent_task_tool_calls")).scalar().toString();
        QVERIFY(!stored.contains(QStringLiteral("March 3")));

        const QVariantMap provenance = TaskExecutor::provenance(m_database, workerId);
        QCOMPARE(provenance.value(QStringLiteral("verifiedArtifacts")).toInt(), 1);
        QCOMPARE(provenance.value(QStringLiteral("assertedArtifacts")).toInt(), 1);
        const QVariantList artifacts = provenance.value(QStringLiteral("result")).toMap().value(QStringLiteral("artifacts")).toList();
        QCOMPARE(artifacts.at(0).toMap().value(QStringLiteral("provenance")).toString(), QStringLiteral("executor"));
        QCOMPARE(artifacts.at(0).toMap().value(QStringLiteral("outputSha256")), read.value(QStringLiteral("outputSha256")));
        QCOMPARE(artifacts.at(1).toMap().value(QStringLiteral("provenance")).toString(), QStringLiteral("asserted"));

        // The reviewer ran as a sub-task of the work it reviewed.
        const QVariantList reviews = tasksOf(rootId, QStringLiteral("reviewer"));
        QCOMPARE(reviews.size(), 1);
        QCOMPARE(reviews.first().toMap().value(QStringLiteral("parentTaskId")).toString(), workerId);
        QCOMPARE(eventCount(workerId, QStringLiteral("review.verdict")), 1);

        // The lead parked, was woken once, continued the same attempt, and
        // its continuation carried the evidence apart from the claims.
        QCOMPARE(load(rootId).value(QStringLiteral("attempt")).toInt(), 1);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.awaiting_delegates")), 1);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.delegates_finished")), 1);
        QCOMPARE(eventCount(rootId, QStringLiteral("harness.started")), 1);
        const auto continuation = m_log->requests.last();
        QCOMPARE(continuation->speaker, Speaker::Lead);
        QVERIFY(continuation->user.contains(QStringLiteral("Status, set by Archivist: completed (accepted)")));
        QVERIFY(continuation->user.contains(QStringLiteral("Review round 1 by Reviewer: accepted")));
        QVERIFY(continuation->user.contains(QStringLiteral("Executor record (written by Archivist")));
        QVERIFY(continuation->user.contains(QStringLiteral("read_file completed sha256 ")));
        QVERIFY(load(rootId).value(QStringLiteral("result")).toMap().value(QStringLiteral("summary")).toString().contains(QStringLiteral("March 3")));

        // The run, as an observer reads it: identities, versions, events.
        const QVariantMap report = HarnessRuns::report(m_database, runId);
        QCOMPARE(report.value(QStringLiteral("status")).toString(), TaskLifecycle::completed);
        QCOMPARE(report.value(QStringLiteral("tasks")).toList().size(), 3);
        const QVariantList members = report.value(QStringLiteral("run")).toMap().value(QStringLiteral("members")).toList();
        QCOMPARE(members.size(), 3);
        for (const QVariant &member : members) {
            QCOMPARE(member.toMap().value(QStringLiteral("personalityVersion")).toInt(), 1);
            QCOMPARE(member.toMap().value(QStringLiteral("personalityHash")).toString().size(), 64);
        }
        for (const QVariant &task : report.value(QStringLiteral("tasks")).toList()) {
            const QVariantMap entry = task.toMap();
            QCOMPARE(entry.value(QStringLiteral("harnessRunId")).toString(), runId);
            QVERIFY(!entry.value(QStringLiteral("memberId")).toString().isEmpty());
            QVERIFY(!entry.value(QStringLiteral("events")).toList().isEmpty());
        }
    }

    void identitiesSurviveAModelChangeAcrossRuns()
    {
        const QVariantMap first = launch(shippedSpec());
        QVariantMap spec = shippedSpec();
        spec.insert(QStringLiteral("revision"), 2);
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap worker = members.at(1).toMap();
        worker.insert(QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("llama3.2")}, {QStringLiteral("maxOutputTokens"), 300}});
        members[1] = worker;
        spec.insert(QStringLiteral("members"), members);
        const QVariantMap second = launch(spec);

        const auto memberOf = [](const QVariantMap &launched, const QString &id) {
            for (const QVariant &member : launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("members")).toList()) {
                if (member.toMap().value(QStringLiteral("memberId")).toString() == id) {
                    return member.toMap();
                }
            }
            return QVariantMap{};
        };
        // Same individual, new definition version for the changed engine.
        QCOMPARE(memberOf(second, QStringLiteral("worker")).value(QStringLiteral("agentId")), memberOf(first, QStringLiteral("worker")).value(QStringLiteral("agentId")));
        QVERIFY(memberOf(second, QStringLiteral("worker")).value(QStringLiteral("agentVersionId")) != memberOf(first, QStringLiteral("worker")).value(QStringLiteral("agentVersionId")));
        QCOMPARE(memberOf(second, QStringLiteral("lead")).value(QStringLiteral("agentVersionId")), memberOf(first, QStringLiteral("lead")).value(QStringLiteral("agentVersionId")));

        // A spec parse() already returned launches the same way (the CLI's path).
        const auto parsed = HarnessSpec::parse(shippedSpec());
        QVERIFY(parsed);
        QCOMPARE(launch(*parsed).value(QStringLiteral("run")).toMap().value(QStringLiteral("specHash")), parsed->value(QStringLiteral("specHash")));

        // Same key, same run.
        const QVariantMap keyed = launch(shippedSpec(), QStringLiteral("k1"));
        const QVariantMap again = launch(shippedSpec(), QStringLiteral("k1"));
        QCOMPARE(again.value(QStringLiteral("created")).toBool(), false);
        QCOMPARE(again.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")), keyed.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")));
    }

    // --- Guards -----------------------------------------------------------

    void connectionsAndScopesAreEnforcedByTheRuntime()
    {
        // The lead tries to delegate to the reviewer (no connection); the
        // worker tries to delegate at all and the reviewer tries to read.
        m_log->script = [](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Lead && request.toolResults.isEmpty()) {
                TaskModel::Outcome outcome = toolCall(QStringLiteral("bad"), TaskExecutor::delegateTool, delegation(QStringLiteral("reviewer")));
                return outcome;
            }
            return std::nullopt;
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_VERIFY_WITH_TIMEOUT(m_log->requests.size() >= 2, 5000);

        const QVariantList records = TaskExecutor::records(m_database, rootId);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records.first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QCOMPARE(records.first().toMap().value(QStringLiteral("errorCode")).toString(), QStringLiteral("DELEGATION_REFUSED"));
        QVERIFY(records.first().toMap().value(QStringLiteral("errorMessage")).toString().contains(QStringLiteral("It may delegate to: worker")));
        QVERIFY(AgentTasks::childTasks(m_database, rootId).isEmpty());
        // The refusal went back to the model, which is still in its turn.
        QVERIFY(m_log->requests.at(1)->toolResults.first().toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("DELEGATION_REFUSED")));
        m_runner->stop();

        // Direct calls outside a task's grants are refused and recorded.
        const QVariantMap worker = AgentTasks::createTask(
            m_database,
            {{QStringLiteral("agentId"), HarnessRuns::runById(m_database, load(rootId).value(QStringLiteral("harnessRunId")).toString())->value(QStringLiteral("members")).toList().at(2).toMap().value(QStringLiteral("agentId"))},
             {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Peek")}, {QStringLiteral("objective"), QStringLiteral("Read")}, {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("x")}}}},
             {QStringLiteral("libraryId"), m_libraryId}}
        ).value(QStringLiteral("task")).toMap();
        const QString reviewerTask = worker.value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, reviewerTask);
        const QVariantMap refused = TaskExecutor::execute(
            m_database,
            load(reviewerTask),
            1,
            {QStringLiteral("c1"), QStringLiteral("read_file"), QStringLiteral("{\"fileId\":\"notes/plan.md\"}")}
        );
        QCOMPARE(refused.value(QStringLiteral("ok")).toBool(), false);
        QCOMPARE(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("permission_denied"));
        QCOMPARE(TaskExecutor::records(m_database, reviewerTask).first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("refused"));
        const QVariantMap unknown = TaskExecutor::execute(m_database, load(reviewerTask), 1, {QStringLiteral("c2"), QStringLiteral("create_file"), QStringLiteral("{}")});
        QCOMPARE(unknown.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("permission_denied"));
        QVERIFY(TaskExecutor::toolsFor(m_database, load(reviewerTask)).isEmpty());
    }

    void theReviewerCanSendWorkBack()
    {
        m_log->script = cooperative(false);
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(tasksOf(rootId, QStringLiteral("reviewer")).size(), 2);
        QCOMPARE(eventCount(workerId, QStringLiteral("review.changes_requested")), 1);
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 2);
        // The second attempt was told what to change.
        bool toldWhy = false;
        for (const auto &request : m_log->requests) {
            toldWhy = toldWhy || (request->speaker == Speaker::Worker && request->user.contains(QStringLiteral("Quote the exact line from the file.")));
        }
        QVERIFY(toldWhy);
        QCOMPARE(m_log->count(Speaker::Lead), 2);
    }

    void aResultTheReviewerNeverAcceptsIsRejected()
    {
        m_log->script = [](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Reviewer) {
                return text(result(QStringLiteral("No."), reviewCriterion, false, {}, {QStringLiteral("Still wrong.")}));
            }
            return std::nullopt;
        };
        const auto inner = cooperative();
        auto fallback = m_log->script;
        m_log->script = [inner, fallback](const Request &request) { return request.speaker == Speaker::Reviewer ? fallback(request) : inner(request); };

        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(status(workerId), TaskLifecycle::failed);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("rejected"));
        QCOMPARE(tasksOf(rootId, QStringLiteral("reviewer")).size(), 2); // maxRounds 2
        // The lead was still woken, and told the work was rejected.
        QVERIFY(m_log->requests.last()->user.contains(QStringLiteral("Status, set by Archivist: failed (rejected)")));
    }

    // --- Cancellation, recovery, duplicates -------------------------------

    void cancellingTheRunStopsEveryoneMidRequest()
    {
        auto script = cooperative();
        m_log->script = [script](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker) {
                return std::nullopt; // hold the worker's request
            }
            return script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(status(workerId), TaskLifecycle::running);

        AgentTasks::cancel(m_database, rootId, QStringLiteral("person"));
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QTRY_VERIFY_WITH_TIMEOUT(m_log->requests.last()->aborted, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(m_runner->activeCount(), 0, 2000);

        // A late answer changes nothing.
        auto late = m_log->requests.last();
        if (late->done) {
            std::exchange(late->done, nullptr)(text(result(QStringLiteral("late"), workerCriterion, true)));
        }
        QTest::qWait(50);
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QVERIFY(load(workerId).value(QStringLiteral("result")).isNull() || load(workerId).value(QStringLiteral("result")).toMap().isEmpty());
        QCOMPARE(status(rootId), TaskLifecycle::cancelled);
    }

    void aCrashMidWorkRecoversWithoutRepeatingTheDelegation()
    {
        auto script = cooperative();
        auto hold = std::make_shared<bool>(true);
        m_log->script = [script, hold](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker && *hold) {
                return std::nullopt;
            }
            return script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);

        // The process dies with the worker's request in flight.
        m_runner->stop();
        m_runner.reset();
        *hold = false;
        makeRunner();
        QVERIFY(m_runner->recover() >= 1);
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        QCOMPARE(tasksOf(rootId, QStringLiteral("worker")).size(), 1);
        QCOMPARE(m_log->count(Speaker::Lead), 2);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.delegates_finished")), 1);
        // Repeating the same delegation returns the same task.
        const QVariantMap again = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("x"));
        QCOMPARE(again.value(QStringLiteral("created")).toBool(), false);
        QCOMPARE(again.value(QStringLiteral("taskId")), tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")));
    }

    void twoDelegatesWakeTheLeadOnce()
    {
        auto script = cooperative();
        m_log->script = [script](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Lead && !request.user.contains(QStringLiteral("## Results from work you delegated"))) {
                TaskModel::Outcome outcome = toolCall(QStringLiteral("a"), TaskExecutor::delegateTool, delegation());
                outcome.toolCalls.append({
                    {QStringLiteral("callId"), QStringLiteral("b")},
                    {QStringLiteral("name"), TaskExecutor::delegateTool},
                    {QStringLiteral("arguments"), JsonValues::toJsonString(delegation(QStringLiteral("worker"), QStringLiteral("Double-check the launch date")))},
                });
                return outcome;
            }
            return script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        QCOMPARE(tasksOf(rootId, QStringLiteral("worker")).size(), 2);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.delegates_finished")), 1);
        QCOMPARE(m_log->count(Speaker::Lead), 2);
        QCOMPARE(load(rootId).value(QStringLiteral("attempt")).toInt(), 1);

        // A finished task can't complete twice.
        QCOMPARE(codeFrom([&] { AgentTasks::submitResult(m_database, rootId, {{QStringLiteral("summary"), QStringLiteral("again")}}); }),
                 QStringLiteral("INVALID_TRANSITION"));
    }

    // --- Shutdown strategies ----------------------------------------------

    void checkpointShutdownResumesTheSameAttempt()
    {
        auto script = cooperative();
        auto hold = std::make_shared<bool>(true);
        m_log->script = [script, hold](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker && *hold) {
                return std::nullopt;
            }
            return script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();

        m_runner->shutdown(TaskRunner::Shutdown::Checkpoint);
        QVERIFY(m_log->requests.last()->aborted);
        QCOMPARE(status(workerId), TaskLifecycle::queued);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("shutdown"));
        QCOMPARE(eventCount(workerId, QStringLiteral("task.suspended")), 1);
        QCOMPARE(status(rootId), TaskLifecycle::waitingDependencies);

        m_runner.reset();
        *hold = false;
        makeRunner();
        QCOMPARE(m_runner->recover(), 0); // nothing was left running
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        // The worker allows 2 attempts; the shutdown spent none of them.
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 1);
    }

    void immediateShutdownCancels()
    {
        auto script = cooperative();
        m_log->script = [script](const Request &request) -> std::optional<TaskModel::Outcome> {
            return request.speaker == Speaker::Worker ? std::nullopt : script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();
        m_runner->shutdown(TaskRunner::Shutdown::Immediate);
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("shutdown"));
    }

    void gracefulShutdownKeepsWorkThatFinishesInTime()
    {
        // The worker's first request answers with a tool call after 30 ms:
        // the read runs and is kept, then the task is suspended.
        auto script = cooperative();
        m_log->script = [script](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker && request.toolResults.isEmpty()) {
                return std::nullopt;
            }
            return script(request);
        };
        const QString rootId = launch(shippedSpec()).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = tasksOf(rootId, QStringLiteral("worker")).first().toMap().value(QStringLiteral("id")).toString();
        auto pending = m_log->requests.last();
        QTimer::singleShot(30, [pending] {
            if (pending->done) {
                std::exchange(pending->done, nullptr)(toolCall(QStringLiteral("read-1"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), QStringLiteral("notes/plan.md")}}));
            }
        });
        m_runner->shutdown(TaskRunner::Shutdown::Graceful, 2000);

        QCOMPARE(TaskExecutor::records(m_database, workerId).size(), 1);
        QCOMPARE(status(workerId), TaskLifecycle::queued);
        QCOMPARE(m_log->count(Speaker::Worker), 1); // no new request during the drain
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 1);
    }
};

QTEST_GUILESS_MAIN(CoreAgentHarnessTest)
#include "core_agent_harness_test.moc"
