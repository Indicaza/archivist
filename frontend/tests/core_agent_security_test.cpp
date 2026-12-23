#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Orchestration/harness_runs.h"
#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_runner.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"
#include "support/scripted_agents.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;
using namespace ScriptedAgents;

// Trying to break the agent runtime: every test here is an attack or a
// boundary, and each names the check that stops it. Most of them fail when
// that check is removed (AGENT_FOUNDATION.md lists the mutation runs).
class CoreAgentSecurityTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;
    QString m_libraryRoot;
    QString m_libraryId;
    QString m_assets;
    std::shared_ptr<ModelLog> m_log;

    QVariantMap shippedSpec()
    {
        QFile file(m_assets + QStringLiteral("/harnesses/three-agent-review.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        return onFreeProvider(QJsonDocument::fromJson(file.readAll()).object().toVariantMap());
    }

    QVariantMap launch(const QVariantMap &spec)
    {
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = m_assets + QStringLiteral("/personalities");
        options.bindings = {{QStringLiteral("workspace"), m_libraryId}};
        options.modelCachePath = m_cachePath;
        return HarnessRuns::launch(m_database, spec, options);
    }

    QVariantMap setMember(QVariantMap spec, int index, const QString &key, const QVariant &value)
    {
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap entry = members.at(index).toMap();
        if (value.isValid()) {
            entry.insert(key, value);
        } else {
            entry.remove(key);
        }
        members[index] = entry;
        spec.insert(QStringLiteral("members"), members);
        return spec;
    }

    // The worker as an existing Agent instead of one the harness builds.
    QVariantMap withExistingWorker(const QString &agentId, const QVariant &version = {})
    {
        QVariantMap spec = setMember(shippedSpec(), 1, QStringLiteral("personality"), {});
        spec = setMember(spec, 1, QStringLiteral("engine"), {});
        spec = setMember(spec, 1, QStringLiteral("agentId"), agentId);
        if (version.isValid()) {
            spec = setMember(spec, 1, QStringLiteral("agentVersion"), version);
        }
        return spec;
    }

    QVariantMap agent(const QString &provider, const QString &model, const QVariantList &permissions, const QVariantMap &extraPolicy = {})
    {
        QVariantMap policy = extraPolicy;
        policy.insert(QStringLiteral("permissions"), permissions);
        return AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), QStringLiteral("Existing")},
             {QStringLiteral("systemInstructions"), QStringLiteral("You are a careful worker.")},
             {QStringLiteral("generation"), QVariantMap{{QStringLiteral("provider"), provider}, {QStringLiteral("model"), model}}},
             {QStringLiteral("policy"), policy}},
            m_cachePath
        );
    }

    QVariantMap assignment(const QString &title = QStringLiteral("Look"))
    {
        return {
            {QStringLiteral("title"), title},
            {QStringLiteral("objective"), QStringLiteral("Read notes/plan.md.")},
            {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("x")}},
        };
    }

    QString plainTask(const QString &agentId, const QVariantMap &extra = {})
    {
        QVariantMap input{{QStringLiteral("agentId"), agentId}, {QStringLiteral("assignment"), assignment()}, {QStringLiteral("libraryId"), m_libraryId}};
        for (auto entry = extra.constBegin(); entry != extra.constEnd(); ++entry) {
            input.insert(entry.key(), entry.value());
        }
        return AgentTasks::createTask(m_database, input).value(QStringLiteral("task")).toMap().value(QStringLiteral("id")).toString();
    }

    QVariantMap load(const QString &taskId) { return AgentTasks::requireTask(m_database, taskId); }
    QString status(const QString &taskId) { return load(taskId).value(QStringLiteral("status")).toString(); }

    QStringList permissionsOf(const QString &taskId)
    {
        QStringList list;
        for (const QVariant &item : load(taskId).value(QStringLiteral("permissions")).toList()) {
            list.append(item.toString());
        }
        return list;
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

    QVariantMap delegation(const QString &title = QStringLiteral("Find the launch date"))
    {
        return {
            {QStringLiteral("to"), QStringLiteral("worker")},
            {QStringLiteral("title"), title},
            {QStringLiteral("objective"), QStringLiteral("Read notes/plan.md and quote the launch date.")},
            {QStringLiteral("context"), QVariantList{}},
            {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("quoted")}},
        };
    }

    std::unique_ptr<TaskRunner> runner(const QString &scope = {}, const QStringList &providers = {})
    {
        auto log = m_log;
        TaskRunner::Policy policy;
        policy.pollMs = 10;
        policy.defaultMaxOutputTokens = 500;
        policy.harnessRunId = scope;
        policy.allowedProviders = providers;
        return std::make_unique<TaskRunner>(m_database, [log]() { return std::make_unique<ScriptedModel>(log); }, m_cachePath, policy);
    }

    QString submit(const QString &taskId, const QVariantList &artifacts)
    {
        return codeFrom([&] {
            AgentTasks::submitResult(
                m_database,
                taskId,
                {{QStringLiteral("summary"), QStringLiteral("done")},
                 {QStringLiteral("artifacts"), artifacts},
                 {QStringLiteral("acceptance"), QVariantList{QVariantMap{{QStringLiteral("criterion"), load(taskId).value(QStringLiteral("assignment")).toMap().value(QStringLiteral("acceptanceCriteria")).toList().value(0)}, {QStringLiteral("met"), true}, {QStringLiteral("evidence"), QStringLiteral("read")}}}}}
            );
        });
    }

    QString read(const QString &taskId, const QString &path = QStringLiteral("notes/plan.md"))
    {
        const QVariantMap output = TaskExecutor::execute(
            m_database, load(taskId), TaskExecutor::nextRound(m_database, taskId),
            {newId(), QStringLiteral("read_file"), JsonValues::toJsonString(QVariantMap{{QStringLiteral("fileId"), path}})}
        );
        return output.value(QStringLiteral("artifactId")).toString();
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
            "openai":{"provider":"openai","models":[
              {"provider":"openai","modelId":"gpt-priced","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null,
               "pricing":{"inputMicrosPerMillionTokens":2000000,"outputMicrosPerMillionTokens":8000000}}]},
            "local":{"provider":"local","models":[{"provider":"local","modelId":"llama3.2","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]}
        }})");
        cache.close();

        m_libraryRoot = m_directory.filePath(newId());
        QVERIFY(QDir().mkpath(m_libraryRoot + QStringLiteral("/notes")));
        QFile notes(m_libraryRoot + QStringLiteral("/notes/plan.md"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        notes.write("# Plan\n\nThe launch date is March 3.\n");
        notes.close();
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), m_libraryRoot}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, m_libraryId);
        m_log = std::make_shared<ModelLog>();
        m_log->script = [](const Request &) -> std::optional<TaskModel::Outcome> { return std::nullopt; };
    }

    void cleanup() { m_database.close(); }

    // --- Permissions --------------------------------------------------------

    void anExistingAgentRunsWithOnlyItsMembersPermissions()
    {
        // Attack: bind, as the coordinator, an Agent that holds more than the
        // harness grants. The root task has no parent to narrow it.
        const QString agentId = agent(
            QStringLiteral("local"), QStringLiteral("llama3.2"),
            {AgentPolicy::tasksDelegate, AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::workspaceArrange},
            {{QStringLiteral("maxDelegationDepth"), 1}, {QStringLiteral("maxDelegatedTasks"), 4}}
        ).value(QStringLiteral("id")).toString();
        QVariantMap spec = setMember(shippedSpec(), 0, QStringLiteral("personality"), {});
        spec = setMember(spec, 0, QStringLiteral("engine"), {});
        spec = setMember(spec, 0, QStringLiteral("agentId"), agentId);
        const QString rootId = launch(spec).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        QStringList granted = permissionsOf(rootId);
        granted.sort();
        QCOMPARE(granted, (QStringList{AgentPolicy::libraryRead, AgentPolicy::tasksDelegate}));
        AgentTasks::start(m_database, rootId);
        const QString childId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        QCOMPARE(permissionsOf(childId), QStringList{AgentPolicy::libraryRead});

        // An Agent whose version can't delegate as deep as the graph needs
        // is refused at launch, not discovered mid-run.
        const QString shallow = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::tasksDelegate, AgentPolicy::libraryRead},
                                      {{QStringLiteral("maxDelegationDepth"), 0}})
                                    .value(QStringLiteral("id")).toString();
        spec = setMember(spec, 0, QStringLiteral("agentId"), shallow);
        spec.insert(QStringLiteral("id"), QStringLiteral("shallow"));
        QCOMPARE(codeFrom([&] { launch(spec); }), QStringLiteral("HARNESS_BINDING"));
    }

    void authorizationFollowsTheVersionThatRuns()
    {
        // v1 is paid; the Agent is then edited to local without models.paid.
        const QString agentId = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"), {AgentPolicy::libraryRead, AgentPolicy::modelsPaid},
                                      {{QStringLiteral("taskBudgetMicros"), 1000}})
                                    .value(QStringLiteral("id")).toString();
        const QString paidVersion = AgentVersions::pin(m_database, agentId).value(QStringLiteral("id")).toString();
        AgentRepository::updateAgent(
            m_database, agentId,
            {{QStringLiteral("generation"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("llama3.2")}}},
             {QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}, {QStringLiteral("taskBudgetMicros"), QVariant::fromValue(nullptr)}}}},
            m_cachePath
        );

        // Attack: lock the paid version while only library.read is granted.
        QCOMPARE(codeFrom([&] {
                     plainTask(agentId, {{QStringLiteral("agentVersionId"), paidVersion}, {QStringLiteral("ceilingPermissions"), QVariantList{AgentPolicy::libraryRead}}});
                 }),
                 QStringLiteral("PERMISSION_REFUSED"));
        // The same through a harness member locked to version 1.
        QCOMPARE(codeFrom([&] { launch(withExistingWorker(agentId, 1)); }), QStringLiteral("HARNESS_BINDING"));
        // The current (local) version is fine.
        QVERIFY(!launch(withExistingWorker(agentId)).isEmpty());

        // The other way round: the current row grants more than the locked
        // version. The task gets what the version it runs allows.
        const QString narrow = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const QString narrowVersion = AgentVersions::pin(m_database, narrow).value(QStringLiteral("id")).toString();
        AgentRepository::updateAgent(m_database, narrow, {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::workspaceArrange}}}}}, m_cachePath);
        const QString locked = plainTask(narrow, {{QStringLiteral("agentVersionId"), narrowVersion}});
        QCOMPARE(permissionsOf(locked), QStringList{AgentPolicy::libraryRead});
    }

    void theRunnerChecksThePaidProviderBeforeSending()
    {
        const QString agentId = agent(QStringLiteral("openai"), QStringLiteral("gpt-priced"), {AgentPolicy::libraryRead, AgentPolicy::modelsPaid},
                                      {{QStringLiteral("taskBudgetMicros"), 100000}})
                                    .value(QStringLiteral("id")).toString();
        const QString allowed = plainTask(agentId);
        const QString tampered = plainTask(agentId, {{QStringLiteral("idempotencyKey"), QStringLiteral("t")}});
        // Attack: a row whose grant no longer covers its paid provider.
        m_database.prepare(QStringLiteral("UPDATE agent_tasks SET permissions_json = '[\"library.read\"]' WHERE id = ?")).bind(1, tampered).run();

        auto local = runner({}, {QStringLiteral("local")});
        local->tick();
        QTRY_COMPARE(status(allowed), TaskLifecycle::waitingInput);
        QTRY_COMPARE(status(tampered), TaskLifecycle::waitingInput);
        QCOMPARE(load(allowed).value(QStringLiteral("statusReason")).toString(), QStringLiteral("provider_not_authorized"));
        QCOMPARE(m_log->requests.size(), 0); // nothing was sent
        local.reset();

        // An unrestricted runner still refuses the tampered row, and sends the allowed one.
        AgentTasks::provideInput(m_database, allowed, QStringLiteral("go"));
        AgentTasks::provideInput(m_database, tampered, QStringLiteral("go"));
        auto any = runner();
        any->tick();
        QTRY_COMPARE(m_log->requests.size(), 1);
        QTRY_COMPARE(status(tampered), TaskLifecycle::waitingInput);
        QCOMPARE(status(allowed), TaskLifecycle::running);
    }

    void editsAfterLaunchNeverReachTheRun()
    {
        const QString agentId = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const QVariantMap launched = launch(withExistingWorker(agentId));
        const QString locked = HarnessRuns::runById(m_database, launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString())
                                   ->value(QStringLiteral("members")).toList().at(1).toMap().value(QStringLiteral("agentVersionId")).toString();
        // Attack: widen the Agent after the run started.
        AgentRepository::updateAgent(m_database, agentId, {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::workspaceArrange}}}}}, m_cachePath);
        const QString rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, rootId);
        const QString childId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        QCOMPARE(load(childId).value(QStringLiteral("agentVersionId")).toString(), locked);
        QCOMPARE(permissionsOf(childId), QStringList{AgentPolicy::libraryRead});

        // A retry keeps the same grant.
        AgentTasks::start(m_database, childId);
        AgentTasks::failAttempt(m_database, childId, QStringLiteral("x"), QStringLiteral("x"));
        AgentTasks::start(m_database, childId);
        QCOMPARE(permissionsOf(childId), QStringList{AgentPolicy::libraryRead});
        QCOMPARE(load(childId).value(QStringLiteral("agentVersionId")).toString(), locked);
    }

    // --- Limits and money ---------------------------------------------------

    void reviewsCountAgainstTheRunsTaskLimit()
    {
        // lead + worker + up to 2 reviews = 4 tasks.
        QVariantMap spec = shippedSpec();
        spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("maxTasks"), 3}});
        QString rootId = launch(spec).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, rootId);
        QCOMPARE(codeFrom([&] { HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")); }), QStringLiteral("DELEGATION_REFUSED"));

        spec.insert(QStringLiteral("id"), QStringLiteral("four"));
        spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("maxTasks"), 4}});
        rootId = launch(spec).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, rootId);
        const QString workerId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        QCOMPARE(codeFrom([&] { HarnessRuns::delegate(m_database, load(rootId), delegation(QStringLiteral("Another")), QStringLiteral("d")); }), QStringLiteral("DELEGATION_REFUSED"));
        // Repeating the admitted delegation still answers with its task.
        QCOMPARE(HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString(), workerId);

        // Both promised reviews fit: two rounds of review run.
        AgentTasks::awaitDelegates(m_database, rootId);
        for (int round = 1; round <= 2; ++round) {
            AgentTasks::start(m_database, workerId);
            QCOMPARE(submit(workerId, {}), QString());
            QCOMPARE(HarnessRuns::reconcile(m_database), 1);
            const QVariantList children = AgentTasks::childTasks(m_database, workerId);
            QCOMPARE(children.size(), round);
            const QString reviewId = children.last().toMap().value(QStringLiteral("id")).toString();
            AgentTasks::start(m_database, reviewId);
            QCOMPARE(codeFrom([&] {
                         AgentTasks::submitResult(m_database, reviewId,
                                                  {{QStringLiteral("summary"), QStringLiteral("no")},
                                                   {QStringLiteral("acceptance"), QVariantList{QVariantMap{{QStringLiteral("criterion"), load(reviewId).value(QStringLiteral("assignment")).toMap().value(QStringLiteral("acceptanceCriteria")).toList().first()}, {QStringLiteral("met"), false}, {QStringLiteral("evidence"), QStringLiteral("no")}}}}});
                     }),
                     QString());
            HarnessRuns::reconcile(m_database);
        }
        QCOMPARE(status(workerId), TaskLifecycle::failed);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE harness_run_id = ?")).bind(1, load(rootId).value(QStringLiteral("harnessRunId"))).scalar().toInt(), 4);
    }

    void moneyFlowsDownAndNeverGrows()
    {
        // A paid harness: the run holds 1000; each worker task asks for 600.
        QVariantMap spec = shippedSpec();
        spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), 1000}, {QStringLiteral("maxTasks"), 16}});
        const QVariantMap paidEngine{{QStringLiteral("provider"), QStringLiteral("openai")}, {QStringLiteral("model"), QStringLiteral("gpt-priced")}};
        spec = setMember(spec, 0, QStringLiteral("permissions"), QVariantList{AgentPolicy::tasksDelegate, AgentPolicy::libraryRead, AgentPolicy::modelsPaid});
        spec = setMember(spec, 0, QStringLiteral("engine"), paidEngine);
        spec = setMember(spec, 0, QStringLiteral("budgetMicros"), 1000);
        spec = setMember(spec, 1, QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::modelsPaid});
        spec = setMember(spec, 1, QStringLiteral("engine"), paidEngine);
        spec = setMember(spec, 1, QStringLiteral("budgetMicros"), 600);
        spec = setMember(spec, 2, QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::modelsPaid});
        spec = setMember(spec, 2, QStringLiteral("engine"), paidEngine);
        spec = setMember(spec, 2, QStringLiteral("budgetMicros"), 500);
        QString error;
        QVERIFY2(HarnessSpec::parse(spec, &error), qPrintable(error));

        const QString rootId = launch(spec).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(load(rootId).value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")).toLongLong(), 1000);
        AgentTasks::start(m_database, rootId);
        const QString workerId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        // Attack: a second 600 from a parent with 400 left.
        QCOMPARE(codeFrom([&] { HarnessRuns::delegate(m_database, load(rootId), delegation(QStringLiteral("More")), QStringLiteral("d")); }), QStringLiteral("BUDGET_REFUSED"));

        // The worker spends 450 of its 600; its review is paid from the 150 left.
        AgentTasks::awaitDelegates(m_database, rootId);
        AgentTasks::start(m_database, workerId);
        const QString reservation = AgentTasks::reserve(m_database, workerId, 450).value(QStringLiteral("reservationId")).toString();
        AgentTasks::settle(m_database, reservation, {{QStringLiteral("estimatedMicros"), 450}});
        QCOMPARE(submit(workerId, {}), QString());
        QCOMPARE(HarnessRuns::reconcile(m_database), 1);
        const QVariantMap review = AgentTasks::childTasks(m_database, workerId).first().toMap();
        QCOMPARE(review.value(QStringLiteral("budget")).toMap().value(QStringLiteral("limitMicros")).toLongLong(), 150);
    }

    void missingUsageIsEstimatedFromTheGrowingRequest()
    {
        const QString agentId = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const QString taskId = plainTask(agentId);
        m_log->script = [](const Request &request) -> std::optional<TaskModel::Outcome> {
            TaskModel::Outcome outcome = reads(request).isEmpty()
                ? toolCall(QStringLiteral("r"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), QStringLiteral("notes/plan.md")}})
                : text(result(QStringLiteral("ok"), QStringLiteral("x"), true));
            outcome.inputTokens = -1; // the server reported no usage
            outcome.outputTokens = -1;
            return outcome;
        };
        auto run = runner();
        run->start();
        QTRY_COMPARE(status(taskId), TaskLifecycle::completed);
        QList<QVariantMap> usage;
        for (const QVariant &event : AgentTasks::events(m_database, taskId)) {
            if (event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("task.usage")) {
                usage.append(event.toMap().value(QStringLiteral("payload")).toMap());
            }
        }
        QCOMPARE(usage.size(), 2);
        QCOMPARE(usage.at(0).value(QStringLiteral("tokenSource")).toString(), QStringLiteral("estimate"));
        // The second round's prompt carried the file: it is estimated larger.
        QVERIFY(usage.at(1).value(QStringLiteral("inputTokens")).toLongLong() > usage.at(0).value(QStringLiteral("inputTokens")).toLongLong());
    }

    // --- Evidence -------------------------------------------------------------

    void onlyGenuineScopedEvidenceIsSupported()
    {
        const QString agentId = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const QString sibling = plainTask(agentId, {{QStringLiteral("idempotencyKey"), QStringLiteral("sibling")}});
        AgentTasks::start(m_database, sibling);
        const QString siblingArtifact = read(sibling);
        const QString taskId = plainTask(agentId);
        AgentTasks::start(m_database, taskId);
        const QString artifactId = read(taskId);
        QVERIFY(artifactId.startsWith(TaskExecutor::artifactPrefix));
        const QString recordId = TaskExecutor::records(m_database, taskId).first().toMap().value(QStringLiteral("id")).toString();

        QCOMPARE(submit(taskId, {
            artifact(artifactId, QStringLiteral("Launch: March 3"), QStringLiteral("The launch date is March 3.")),           // genuine
            artifact(TaskExecutor::artifactPrefix + newId(), QStringLiteral("Launch: March 3")),                         // fabricated id
            artifact(QStringLiteral("notes/plan.md"), QStringLiteral("Launch: March 3"), {}, QStringLiteral("file")),      // a path, not evidence
            artifact(artifactId, QStringLiteral("Launch: May 9"), QStringLiteral("The launch date is May 9.")),           // misleading excerpt
            artifact(recordId, QStringLiteral("the read"), {}, QStringLiteral("tool_call")),                              // the action by record id
            artifact(siblingArtifact, QStringLiteral("someone else's read")),                                             // out of scope
        }), QString());

        const auto levelAt = [&](int index) {
            return TaskExecutor::provenance(m_database, taskId).value(QStringLiteral("result")).toMap().value(QStringLiteral("artifacts")).toList().at(index).toMap().value(QStringLiteral("evidence")).toMap();
        };
        QCOMPARE(levelAt(0).value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        QCOMPARE(levelAt(0).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("found"));
        QCOMPARE(levelAt(0).value(QStringLiteral("interpretation")).toString(), QStringLiteral("model_claim"));
        QCOMPARE(levelAt(1).value(QStringLiteral("level")).toString(), QStringLiteral("unsupported"));
        QCOMPARE(levelAt(2).value(QStringLiteral("level")).toString(), QStringLiteral("unsupported"));
        QCOMPARE(levelAt(3).value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        QCOMPARE(levelAt(3).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("not_found"));
        QCOMPARE(levelAt(4).value(QStringLiteral("action")).toMap().value(QStringLiteral("recordId")).toString(), recordId);
        QCOMPARE(levelAt(5).value(QStringLiteral("level")).toString(), QStringLiteral("unsupported"));
        QCOMPARE(TaskExecutor::provenance(m_database, taskId).value(QStringLiteral("unsupportedArtifacts")).toInt(), 3);

        // The file changes after it was read: the claim can't stand on it.
        QFile notes(m_libraryRoot + QStringLiteral("/notes/plan.md"));
        QVERIFY(notes.open(QIODevice::WriteOnly | QIODevice::Truncate));
        notes.write("# Plan\n\nThe launch date is March 4.\n");
        notes.close();
        QCOMPARE(levelAt(0).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("source")).toString(), QStringLiteral("modified"));
        QCOMPARE(levelAt(0).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("not_checked"));
        QVERIFY(QFile::remove(m_libraryRoot + QStringLiteral("/notes/plan.md")));
        QCOMPARE(levelAt(0).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("source")).toString(), QStringLiteral("unavailable"));
    }

    void reviewersSeeOnlyWhatTheirConnectionShares()
    {
        // A reviewer with no Library and a result-only connection.
        QVariantMap spec = shippedSpec();
        spec = setMember(spec, 2, QStringLiteral("permissions"), QVariantList{});
        spec = setMember(spec, 2, QStringLiteral("memory"), {});
        QVariantList connections = spec.value(QStringLiteral("connections")).toList();
        QVariantMap reviews = connections.at(1).toMap();
        reviews.insert(QStringLiteral("share"), QStringLiteral("result"));
        connections[1] = reviews;
        spec.insert(QStringLiteral("connections"), connections);

        const QString rootId = launch(spec).value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, rootId);
        const QString workerId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        AgentTasks::awaitDelegates(m_database, rootId);
        AgentTasks::start(m_database, workerId);
        const QString artifactId = read(workerId);
        QCOMPARE(submit(workerId, {artifact(artifactId, QStringLiteral("Launch: March 3"), QStringLiteral("The launch date is March 3."))}), QString());
        HarnessRuns::reconcile(m_database);

        const QVariantMap review = AgentTasks::childTasks(m_database, workerId).first().toMap();
        QVERIFY(TaskExecutor::toolsFor(m_database, review).isEmpty());
        QVERIFY(isNullish(review.value(QStringLiteral("libraryId"))));
        const QString context = JsonValues::toJsonString(review.value(QStringLiteral("assignment")).toMap().value(QStringLiteral("context")));
        QVERIFY(context.contains(QStringLiteral("Evidence level: executor_artifact")));
        QVERIFY(!context.contains(QStringLiteral("Executor record")));
        QVERIFY(!context.contains(QStringLiteral("text of notes/plan.md")));
        // Attack: the review task reads anyway.
        AgentTasks::start(m_database, review.value(QStringLiteral("id")).toString());
        const QVariantMap refused = TaskExecutor::execute(m_database, load(review.value(QStringLiteral("id")).toString()), 1,
                                                          {QStringLiteral("x"), QStringLiteral("read_file"), QStringLiteral("{\"fileId\":\"notes/plan.md\"}")});
        QCOMPARE(refused.value(QStringLiteral("error")).toMap().value(QStringLiteral("code")).toString(), QStringLiteral("permission_denied"));
    }

    void aReviewThatCantHappenRejectsTheResult()
    {
        const QVariantMap launched = launch(shippedSpec());
        const QString rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        AgentTasks::start(m_database, rootId);
        const QString workerId = HarnessRuns::delegate(m_database, load(rootId), delegation(), QStringLiteral("c")).value(QStringLiteral("taskId")).toString();
        AgentTasks::awaitDelegates(m_database, rootId);
        // The reviewer's Agent goes away mid-run.
        const QString reviewerAgent = HarnessRuns::runById(m_database, launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString())
                                          ->value(QStringLiteral("members")).toList().at(2).toMap().value(QStringLiteral("agentId")).toString();
        AgentRepository::archiveAgent(m_database, reviewerAgent);
        AgentTasks::start(m_database, workerId);
        QCOMPARE(submit(workerId, {}), QString());
        QCOMPARE(HarnessRuns::reconcile(m_database), 1);
        // Fail closed: rejected, never passed unreviewed, and the lead wakes.
        QCOMPARE(status(workerId), TaskLifecycle::failed);
        QVERIFY(load(workerId).value(QStringLiteral("statusReason")).toString() == QStringLiteral("rejected"));
        QCOMPARE(status(rootId), TaskLifecycle::queued);
        QVERIFY(HarnessRuns::delegateResults(m_database, load(rootId)).contains(QStringLiteral("failed (rejected)")));
    }

    // --- Profiles and scope ---------------------------------------------------

    void experimentsStayOutOfRealProfiles()
    {
        QTemporaryDir root;
        // A real profile: a database and no marker.
        const QString real = root.filePath(QStringLiteral("real"));
        QVERIFY(QDir().mkpath(real));
        QFile database(real + QStringLiteral("/archivist.db"));
        QVERIFY(database.open(QIODevice::WriteOnly));
        database.close();
        QString error;
        QVERIFY(!HarnessProfile::prepare(real, &error));
        QVERIFY(error.contains(QStringLiteral("real profile")));
        // Any other folder with content is refused too.
        const QString busy = root.filePath(QStringLiteral("busy"));
        QVERIFY(QDir().mkpath(busy));
        QFile note(busy + QStringLiteral("/notes.txt"));
        QVERIFY(note.open(QIODevice::WriteOnly));
        note.close();
        QVERIFY(!HarnessProfile::prepare(busy));
        // A new or empty folder is marked, and accepted again later.
        const QString fresh = root.filePath(QStringLiteral("fresh"));
        QCOMPARE(HarnessProfile::prepare(fresh).value_or(QString()), QDir::cleanPath(fresh));
        QVERIFY(HarnessProfile::isDisposable(fresh));
        QFile second(fresh + QStringLiteral("/archivist.db"));
        QVERIFY(second.open(QIODevice::WriteOnly));
        second.close();
        QVERIFY(HarnessProfile::prepare(fresh));

        // Ambient credentials are dropped.
        qputenv("OPENAI_API_KEY", "sk-should-not-leak");
        QVERIFY(HarnessProfile::scrubAmbientCredentials().contains(QStringLiteral("OPENAI_API_KEY")));
        QVERIFY(!qEnvironmentVariableIsSet("OPENAI_API_KEY"));
    }

    void aScopedRunnerTouchesOnlyItsRun()
    {
        // Unrelated work already in the profile: one queued, one running.
        const QString agentId = agent(QStringLiteral("local"), QStringLiteral("llama3.2"), {AgentPolicy::libraryRead}).value(QStringLiteral("id")).toString();
        const QString queued = plainTask(agentId, {{QStringLiteral("idempotencyKey"), QStringLiteral("queued")}});
        const QString running = plainTask(agentId, {{QStringLiteral("idempotencyKey"), QStringLiteral("running")}});
        AgentTasks::start(m_database, running);

        const QVariantMap launched = launch(shippedSpec());
        const QString runId = launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString();
        const QString rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
        auto scoped = runner(runId, {QStringLiteral("local")});
        QCOMPARE(scoped->recover(), 0);
        scoped->tick();
        QTRY_COMPARE(status(rootId), TaskLifecycle::running);
        QCOMPARE(status(queued), TaskLifecycle::queued);
        QCOMPARE(status(running), TaskLifecycle::running);
        QCOMPARE(m_log->requests.size(), 1);
        QCOMPARE(m_log->requests.first()->speaker, Speaker::Lead);
    }
};

QTEST_GUILESS_MAIN(CoreAgentSecurityTest)
#include "core_agent_security_test.moc"
