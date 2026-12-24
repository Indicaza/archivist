#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Orchestration/agent_playground.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_contracts.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

// Agent policies, versions and portability, task contracts, and the task
// lifecycle with its delegation, permission, budget, retry and recovery
// guards (Orchestration/ORCHESTRATION.md).
class CoreOrchestrationTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;

    template<typename Work>
    QVariantMap errorFrom(Work &&work)
    {
        try {
            work();
        } catch (const CoreError &error) {
            QVariantMap details = error.details();
            details.insert(QStringLiteral("message"), error.message());
            return details;
        }
        return {};
    }

    QString codeFrom(const QVariantMap &error) { return error.value(QStringLiteral("code")).toString(); }

    QVariantMap agent(const QString &name, const QVariantMap &policy = {}, const QString &provider = QStringLiteral("local"))
    {
        QVariantMap input{
            {QStringLiteral("name"), name},
            {QStringLiteral("generation"),
             QVariantMap{
                 {QStringLiteral("provider"), provider},
                 {QStringLiteral("model"), provider == QStringLiteral("local") ? QStringLiteral("local-test") : QStringLiteral("gpt-test")},
             }},
        };
        // Local Agents here don't hold models.paid unless a test says so:
        // a task that may use paid models needs a spending cap.
        QVariantMap effective = policy;
        if (provider == QStringLiteral("local") && !effective.contains(QStringLiteral("permissions"))) {
            effective.insert(
                QStringLiteral("permissions"),
                QVariantList{AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::workspaceArrange}
            );
        }
        input.insert(QStringLiteral("policy"), effective);
        return AgentRepository::createAgent(m_database, input, m_cachePath);
    }

    QVariantMap lead(int maxDelegatedTasks = 3)
    {
        return agent(
            QStringLiteral("Tech lead"),
            {{QStringLiteral("permissions"),
              QVariantList{AgentPolicy::libraryRead, AgentPolicy::tasksDelegate, AgentPolicy::modelsPaid}},
             {QStringLiteral("maxDelegationDepth"), 1},
             {QStringLiteral("maxDelegatedTasks"), maxDelegatedTasks}}
        );
    }

    static QVariantMap assignment(const QString &title, const QVariantMap &extra = {})
    {
        QVariantMap value{
            {QStringLiteral("title"), title},
            {QStringLiteral("objective"), QStringLiteral("Do %1.").arg(title)},
            {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("It works")}},
        };
        for (auto entry = extra.constBegin(); entry != extra.constEnd(); ++entry) {
            value.insert(entry.key(), entry.value());
        }
        return value;
    }

    QVariantMap create(const QVariantMap &agentValue, const QVariantMap &assignmentValue, const QString &parentId = {})
    {
        QVariantMap input{
            {QStringLiteral("agentId"), agentValue.value(QStringLiteral("id"))},
            {QStringLiteral("assignment"), assignmentValue},
        };
        if (!parentId.isEmpty()) {
            input.insert(QStringLiteral("parentTaskId"), parentId);
        }
        return AgentTasks::createTask(m_database, input).value(QStringLiteral("task")).toMap();
    }

    static QVariantMap passingResult()
    {
        return {
            {QStringLiteral("summary"), QStringLiteral("Done.")},
            {QStringLiteral("acceptance"),
             QVariantList{QVariantMap{
                 {QStringLiteral("criterion"), QStringLiteral("It works")},
                 {QStringLiteral("met"), true},
                 {QStringLiteral("evidence"), QStringLiteral("Tests pass.")},
             }}},
        };
    }

    static qint64 budget(const QVariantMap &task, const QString &key)
    {
        return task.value(QStringLiteral("budget")).toMap().value(key).toLongLong();
    }

    static QString status(const QVariantMap &task) { return task.value(QStringLiteral("status")).toString(); }
    static QString id(const QVariantMap &value) { return value.value(QStringLiteral("id")).toString(); }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();

        m_cachePath = m_directory.filePath(newId() + QStringLiteral(".json"));
        QFile cache(m_cachePath);
        QVERIFY(cache.open(QIODevice::WriteOnly));
        cache.write(R"({"version":1,"providers":{
            "openai":{"provider":"openai","models":[{"provider":"openai","modelId":"gpt-test","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]},
            "local":{"provider":"local","models":[{"provider":"local","modelId":"local-test","supportedControls":["maxOutputTokens"],"maximumOutputTokens":null}]}
        }})");
    }

    void cleanup()
    {
        m_database.close();
    }

    // --- Agent policy ---------------------------------------------------

    void agentsGetTheDefaultPolicyAndKeepPartialEdits()
    {
        const QVariantMap created = AgentRepository::createAgent(
            m_database,
            {{QStringLiteral("name"), QStringLiteral("Writer")},
             {QStringLiteral("generation"),
              QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("local-test")}}}},
            m_cachePath
        );
        QCOMPARE(created.value(QStringLiteral("policy")).toMap(), AgentPolicy::defaults());

        const QVariantMap updated = AgentRepository::updateAgent(
            m_database,
            id(created),
            {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("maxDelegationDepth"), 2}}}},
            m_cachePath
        );
        const QVariantMap policy = updated.value(QStringLiteral("policy")).toMap();
        QCOMPARE(policy.value(QStringLiteral("maxDelegationDepth")).toInt(), 2);
        QCOMPARE(policy.value(QStringLiteral("permissions")), AgentPolicy::defaults().value(QStringLiteral("permissions")));

        // Taking a permission away drops it from approvalRequired too.
        const QVariantMap approvals = AgentRepository::updateAgent(
            m_database,
            id(created),
            {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("approvalRequired"), QVariantList{AgentPolicy::modelsPaid}}}}},
            m_cachePath
        );
        QCOMPARE(approvals.value(QStringLiteral("policy")).toMap().value(QStringLiteral("approvalRequired")).toList().size(), 1);
        const QVariantMap narrowed = AgentRepository::updateAgent(
            m_database,
            id(created),
            {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}}}},
            m_cachePath
        );
        QVERIFY(narrowed.value(QStringLiteral("policy")).toMap().value(QStringLiteral("approvalRequired")).toList().isEmpty());
    }

    void refusesUnknownPermissionsAndApprovalsOutsideThem()
    {
        const QVariantMap created = agent(QStringLiteral("Writer"));

        const QVariantMap unknown = errorFrom([&] {
            AgentRepository::updateAgent(
                m_database,
                id(created),
                {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("permissions"), QVariantList{QStringLiteral("shell.run")}}}}},
                m_cachePath
            );
        });
        QVERIFY(unknown.value(QStringLiteral("message")).toString().contains(QStringLiteral("shell.run")));

        const QVariantMap outside = errorFrom([&] {
            AgentRepository::updateAgent(
                m_database,
                id(created),
                {{QStringLiteral("policy"),
                  QVariantMap{
                      {QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}},
                      {QStringLiteral("approvalRequired"), QVariantList{AgentPolicy::modelsPaid}},
                  }}},
                m_cachePath
            );
        });
        QVERIFY(outside.value(QStringLiteral("message")).toString().contains(QStringLiteral("needs approval")));

        const QVariantMap depth = errorFrom([&] {
            AgentRepository::updateAgent(
                m_database,
                id(created),
                {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("maxDelegationDepth"), 9}}}},
                m_cachePath
            );
        });
        QVERIFY(depth.value(QStringLiteral("message")).toString().contains(QStringLiteral("maxDelegationDepth")));
    }

    // --- Versions and portability ---------------------------------------

    void editsRecordVersionsAndNeverReachAssignedWork()
    {
        const QVariantMap created = agent(QStringLiteral("Reviewer"));
        QCOMPARE(AgentVersions::history(m_database, id(created)).size(), 1);

        // An edit that changes nothing records nothing.
        AgentRepository::updateAgent(m_database, id(created), {{QStringLiteral("name"), QStringLiteral("Reviewer")}}, m_cachePath);
        QCOMPARE(AgentVersions::history(m_database, id(created)).size(), 1);

        const QVariantMap task = create(created, assignment(QStringLiteral("Review")));
        AgentRepository::updateAgent(
            m_database,
            id(created),
            {{QStringLiteral("name"), QStringLiteral("Strict reviewer")}},
            m_cachePath
        );

        QCOMPARE(AgentVersions::history(m_database, id(created)).size(), 2);
        const QVariantMap pinned = AgentTasks::pinnedAgent(m_database, id(task));
        QCOMPARE(pinned.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(
            pinned.value(QStringLiteral("definition")).toMap().value(QStringLiteral("name")).toString(),
            QStringLiteral("Reviewer")
        );
    }

    void agentsWithoutVersionsArePinnedOnFirstUse()
    {
        // Agents made before schema 26 (the built-in one) have no versions.
        const QString builtIn = QStringLiteral("00000000-0000-4000-8000-000000000001");
        QVERIFY(AgentVersions::history(m_database, builtIn).isEmpty());
        const QVariantMap version = AgentVersions::pin(m_database, builtIn);
        QCOMPARE(version.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(AgentVersions::pin(m_database, builtIn).value(QStringLiteral("id")), version.value(QStringLiteral("id")));
    }

    void exportCarriesOnlyTheDefinitionAndImportMakesANewAgent()
    {
        const QVariantMap created = lead();
        const QVariantMap exported = AgentPortable::exportAgent(m_database, id(created));

        QCOMPARE(exported.value(QStringLiteral("format")).toString(), AgentPortable::format);
        const QVariantMap definition = exported.value(QStringLiteral("definition")).toMap();
        for (const QString &key : {QStringLiteral("id"), QStringLiteral("createdAt"), QStringLiteral("isBuiltIn"), QStringLiteral("archivedAt")}) {
            QVERIFY2(!definition.contains(key), qPrintable(key));
        }
        QVERIFY(definition.contains(QStringLiteral("policy")));

        // Extra keys in a file (a stray credential) never reach the Agent.
        QVariantMap tampered = exported;
        QVariantMap body = definition;
        body.insert(QStringLiteral("apiKey"), QStringLiteral("sk-secret"));
        tampered.insert(QStringLiteral("definition"), body);

        const QVariantMap imported = AgentPortable::importAgent(m_database, tampered, m_cachePath);
        QVERIFY(id(imported) != id(created));
        QVERIFY(!imported.contains(QStringLiteral("apiKey")));
        QCOMPARE(
            AgentPortable::definitionHash(AgentPortable::definition(imported)),
            AgentPortable::definitionHash(definition)
        );

        QVariantMap newer = exported;
        newer.insert(QStringLiteral("formatVersion"), AgentPortable::formatVersion + 1);
        QVERIFY(errorFrom([&] { AgentPortable::importAgent(m_database, newer, m_cachePath); })
                    .value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("newer Archivist")));

        QVariantMap other = exported;
        other.insert(QStringLiteral("format"), QStringLiteral("something.else"));
        QVERIFY(!errorFrom([&] { AgentPortable::importAgent(m_database, other, m_cachePath); }).isEmpty());
    }

    // What the Agent editor lists: each version says which fields changed.
    void versionTimelineNamesWhatChanged()
    {
        const QVariantMap created = lead();
        AgentRepository::updateAgent(m_database, id(created), {{QStringLiteral("description"), QStringLiteral("Leads.")}}, m_cachePath);
        AgentRepository::updateAgent(
            m_database,
            id(created),
            {{QStringLiteral("policy"), QVariantMap{{QStringLiteral("maxAttempts"), 3}}}, {QStringLiteral("doctrine"), QStringLiteral("Ship small.")}},
            m_cachePath
        );

        const QVariantList timeline = AgentVersions::timeline(m_database, id(created));
        QCOMPARE(timeline.size(), 3);
        QCOMPARE(timeline.at(0).toMap().value(QStringLiteral("version")).toInt(), 3);
        QCOMPARE(timeline.at(0).toMap().value(QStringLiteral("changed")).toStringList(), (QStringList{QStringLiteral("doctrine"), QStringLiteral("policy")}));
        QCOMPARE(timeline.at(1).toMap().value(QStringLiteral("changed")).toStringList(), QStringList{QStringLiteral("description")});
        QVERIFY(timeline.at(2).toMap().value(QStringLiteral("first")).toBool());
        QVERIFY(timeline.at(2).toMap().value(QStringLiteral("changed")).toStringList().isEmpty());
        QVERIFY(!timeline.at(0).toMap().contains(QStringLiteral("definition")));
    }

    void exportFileRoundTripsAndBadFilesAreRefused()
    {
        const QVariantMap created = lead();
        const QString path = m_directory.filePath(newId() + QStringLiteral(".archivist-agent.json"));
        AgentPortable::writeFile(AgentPortable::exportAgent(m_database, id(created)), path);

        const QVariantMap imported = AgentPortable::importAgent(m_database, AgentPortable::readFile(path), m_cachePath);
        QCOMPARE(
            AgentPortable::definitionHash(AgentPortable::definition(imported)),
            AgentPortable::definitionHash(AgentPortable::definition(created))
        );

        const QString broken = m_directory.filePath(newId() + QStringLiteral(".json"));
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[1, 2]");
        file.close();
        QVERIFY(errorFrom([&] { (void)AgentPortable::readFile(broken); }).value(QStringLiteral("message")).toString().contains(QStringLiteral("isn't an exported Agent")));

        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QByteArray(AgentPortable::maximumFileBytes + 1, ' '));
        file.close();
        QVERIFY(errorFrom([&] { (void)AgentPortable::readFile(broken); }).value(QStringLiteral("message")).toString().contains(QStringLiteral("too large")));
        QVERIFY(!errorFrom([&] { (void)AgentPortable::readFile(m_directory.filePath(QStringLiteral("missing.json"))); }).isEmpty());
    }

    void permissionCatalogHasATitleForEveryPermission()
    {
        const QVariantList catalog = AgentPolicy::permissionCatalog();
        QCOMPARE(catalog.size(), AgentPolicy::permissionIds().size());
        for (const QVariant &entry : catalog) {
            QVERIFY(!entry.toMap().value(QStringLiteral("title")).toString().isEmpty());
            QVERIFY(!entry.toMap().value(QStringLiteral("summary")).toString().isEmpty());
        }

        // The agent editor starts a new Agent from onByDefault, so it must
        // name the same permissions an Agent that never set a policy has.
        QVariantList usual;
        for (const QVariant &entry : catalog) {
            if (entry.toMap().value(QStringLiteral("onByDefault")).toBool()) {
                usual.append(entry.toMap().value(QStringLiteral("id")));
            }
        }
        QCOMPARE(usual, AgentPolicy::defaults().value(QStringLiteral("permissions")).toList());
        QVERIFY(usual.contains(QVariant(AgentPolicy::studioEdit)));
    }

    // --- Contracts and lifecycle ----------------------------------------

    void assignmentsAndResultsAreValidatedWithAReason()
    {
        QString error;
        QVERIFY(!TaskContracts::assignment(QVariantMap{{QStringLiteral("title"), QStringLiteral("x")}}, &error));
        QVERIFY2(error.startsWith(QStringLiteral("objective")), qPrintable(error));

        QVariantMap noCriteria = assignment(QStringLiteral("x"));
        noCriteria.insert(QStringLiteral("acceptanceCriteria"), QVariantList{});
        QVERIFY(!TaskContracts::assignment(noCriteria, &error));
        QVERIFY(error.startsWith(QStringLiteral("acceptanceCriteria")));

        QVariantMap newer = assignment(QStringLiteral("x"));
        newer.insert(QStringLiteral("version"), 2);
        QVERIFY(!TaskContracts::assignment(newer, &error));
        QVERIFY(error.contains(QStringLiteral("not supported")));

        QVariantMap badReference = assignment(QStringLiteral("x"));
        badReference.insert(QStringLiteral("references"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("url")}}});
        QVERIFY(!TaskContracts::assignment(badReference, &error));
        QVERIFY2(error.startsWith(QStringLiteral("references[0].kind")), qPrintable(error));

        const auto normalized = TaskContracts::assignment(assignment(QStringLiteral(" Trimmed ")), &error);
        QVERIFY(normalized);
        QCOMPARE(normalized->value(QStringLiteral("title")).toString(), QStringLiteral("Trimmed"));
        QCOMPARE(normalized->value(QStringLiteral("contract")).toString(), TaskContracts::assignmentContract);
        QCOMPARE(normalized->value(QStringLiteral("permissions")).typeId(), QMetaType::Nullptr);

        const auto result = TaskContracts::result(passingResult(), &error);
        QVERIFY(result);
        QVERIFY(result->value(QStringLiteral("acceptanceMet")).toBool());

        QVariantMap other = passingResult();
        other.insert(
            QStringLiteral("acceptance"),
            QVariantList{QVariantMap{{QStringLiteral("criterion"), QStringLiteral("Something else")}, {QStringLiteral("met"), false}}}
        );
        const auto unmet = TaskContracts::result(other, &error);
        QVERIFY(unmet);
        QVERIFY(!unmet->value(QStringLiteral("acceptanceMet")).toBool());
        QVERIFY(TaskContracts::unansweredCriteria(*normalized, *unmet).contains(QStringLiteral("It works")));
    }

    void terminalStatesAreFinal()
    {
        for (const QString &terminal : {TaskLifecycle::completed, TaskLifecycle::failed, TaskLifecycle::cancelled}) {
            QVERIFY(TaskLifecycle::nextStatuses(terminal).isEmpty());
        }
        QVERIFY(TaskLifecycle::canMove(TaskLifecycle::running, TaskLifecycle::reviewing));
        QVERIFY(!TaskLifecycle::canMove(TaskLifecycle::queued, TaskLifecycle::completed));
        QVERIFY(TaskLifecycle::canMove(TaskLifecycle::queued, TaskLifecycle::waitingInput));
        QCOMPARE(TaskLifecycle::statuses().size(), 9);
    }

    // --- Creating tasks ---------------------------------------------------

    void paidModelsNeedPermissionAndACap()
    {
        const QVariantMap paid = agent(
            QStringLiteral("Cloud"),
            {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead}}},
            QStringLiteral("openai")
        );
        QCOMPARE(
            codeFrom(errorFrom([&] { create(paid, assignment(QStringLiteral("x"))); })),
            QStringLiteral("PERMISSION_REFUSED")
        );

        const QVariantMap allowed = agent(QStringLiteral("Cloud 2"), {}, QStringLiteral("openai"));
        QCOMPARE(
            codeFrom(errorFrom([&] { create(allowed, assignment(QStringLiteral("x"))); })),
            QStringLiteral("BUDGET_REFUSED")
        );

        const QVariantMap capped = create(
            allowed,
            assignment(QStringLiteral("x"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 500000}}}})
        );
        QCOMPARE(budget(capped, QStringLiteral("limitMicros")), 500000);
        QCOMPARE(budget(capped, QStringLiteral("availableMicros")), 500000);
    }

    void playgroundTrialsAreReadOnlyCappedAndTriedOnce()
    {
        const QVariantMap writer = agent(QStringLiteral("Writer"));
        const QString objective = QStringLiteral("Summarise the release notes.");

        QCOMPARE(
            codeFrom(errorFrom([&] { AgentPlayground::start(m_database, id(writer), QStringLiteral("   "), {}, 100000); })),
            QStringLiteral("INVALID_ASSIGNMENT")
        );
        QCOMPARE(
            codeFrom(errorFrom([&] { AgentPlayground::start(m_database, id(writer), objective, {}, 0); })),
            QStringLiteral("BUDGET_REFUSED")
        );
        QCOMPARE(
            codeFrom(errorFrom([&] {
                AgentPlayground::start(m_database, id(writer), objective, {}, AgentPlayground::maximumLimitMicros + 1);
            })),
            QStringLiteral("BUDGET_REFUSED")
        );

        const QVariantMap task = AgentPlayground::start(m_database, id(writer), objective, QStringLiteral("Three bullet points."), 100000);
        QCOMPARE(status(task), TaskLifecycle::queued);
        QCOMPARE(budget(task, QStringLiteral("limitMicros")), 100000);
        QCOMPARE(task.value(QStringLiteral("maxAttempts")).toInt(), 1);
        // The Agent holds propose-edits and arrange; a trial keeps only reading.
        QCOMPARE(task.value(QStringLiteral("permissions")).toStringList(), QStringList{AgentPolicy::libraryRead});
        // No Library in scope and no delegation: a trial is offered no tools.
        QVERIFY(TaskExecutor::toolsFor(m_database, AgentTasks::requireTask(m_database, id(task))).isEmpty());

        const QVariantMap view = AgentPlayground::trial(m_database, id(task));
        QCOMPARE(view.value(QStringLiteral("agentId")).toString(), id(writer));
        QCOMPARE(view.value(QStringLiteral("title")).toString(), QStringLiteral("Try: ") + objective);
        QCOMPARE(view.value(QStringLiteral("status")).toString(), TaskLifecycle::queued);
        QVERIFY(view.contains(QStringLiteral("lastError")));
        QVERIFY(view.value(QStringLiteral("result")).toMap().isEmpty());
    }

    void anIdempotencyKeyReturnsTheExistingTask()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap input{
            {QStringLiteral("agentId"), id(worker)},
            {QStringLiteral("assignment"), assignment(QStringLiteral("Once"))},
            {QStringLiteral("idempotencyKey"), QStringLiteral("chat-1:message-7")},
        };

        const QVariantMap first = AgentTasks::createTask(m_database, input);
        const QVariantMap second = AgentTasks::createTask(m_database, input);
        QVERIFY(first.value(QStringLiteral("created")).toBool());
        QVERIFY(!second.value(QStringLiteral("created")).toBool());
        QCOMPARE(id(second.value(QStringLiteral("task")).toMap()), id(first.value(QStringLiteral("task")).toMap()));
        QCOMPARE(AgentTasks::unfinishedTasks(m_database).size(), 1);
    }

    void archivedAgentsTakeNoWorkAndBusyAgentsCantBeArchived()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap task = create(worker, assignment(QStringLiteral("x")));

        QVERIFY(errorFrom([&] { AgentRepository::archiveAgent(m_database, id(worker)); })
                    .value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("unfinished tasks")));
        QVERIFY(!errorFrom([&] { AgentRepository::deleteAgent(m_database, id(worker)); }).isEmpty());

        AgentTasks::cancel(m_database, id(task));
        AgentRepository::archiveAgent(m_database, id(worker));
        QCOMPARE(
            codeFrom(errorFrom([&] { create(worker, assignment(QStringLiteral("y"))); })),
            QStringLiteral("AGENT_UNAVAILABLE")
        );
    }

    // --- Delegation -------------------------------------------------------

    void delegationNeedsARunningParentWithPermission()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap plain = create(worker, assignment(QStringLiteral("Plain")));
        AgentTasks::start(m_database, id(plain));
        QCOMPARE(
            codeFrom(errorFrom([&] { create(worker, assignment(QStringLiteral("Sub")), id(plain)); })),
            QStringLiteral("DELEGATION_REFUSED")
        );

        const QVariantMap boss = lead();
        const QVariantMap root = create(
            boss,
            assignment(QStringLiteral("Root"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        QCOMPARE(
            codeFrom(errorFrom([&] { create(worker, assignment(QStringLiteral("Sub")), id(root)); })),
            QStringLiteral("DELEGATION_REFUSED") // still queued
        );
    }

    void delegationCantGrantPermissionsOrMoneyTheParentLacks()
    {
        const QVariantMap boss = lead();
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap root = create(
            boss,
            assignment(QStringLiteral("Root"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(root));

        // The worker may propose edits, but the lead's task can't.
        const QVariantMap escalation = errorFrom([&] {
            create(
                worker,
                assignment(
                    QStringLiteral("Sub"),
                    {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryProposeEdits}},
                     {QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100}}}}
                ),
                id(root)
            );
        });
        QCOMPARE(codeFrom(escalation), QStringLiteral("PERMISSION_REFUSED"));

        // Inherited permissions are the intersection.
        const QVariantMap child = create(
            worker,
            assignment(QStringLiteral("Sub"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 600}}}}),
            id(root)
        );
        QCOMPARE(
            child.value(QStringLiteral("permissions")).toList(),
            QVariantList{AgentPolicy::libraryRead}
        );

        const QVariantMap parent = AgentTasks::requireTask(m_database, id(root));
        QCOMPARE(budget(parent, QStringLiteral("allocatedMicros")), 600);
        QCOMPARE(budget(parent, QStringLiteral("availableMicros")), 400);

        QCOMPARE(
            codeFrom(errorFrom([&] {
                create(
                    worker,
                    assignment(QStringLiteral("Too much"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 401}}}}),
                    id(root)
                );
            })),
            QStringLiteral("BUDGET_REFUSED")
        );
        QCOMPARE(
            codeFrom(errorFrom([&] { create(worker, assignment(QStringLiteral("Uncapped")), id(root)); })),
            QStringLiteral("BUDGET_REFUSED")
        );

        // Finishing returns what the child didn't spend.
        AgentTasks::start(m_database, id(child));
        AgentTasks::recordUsage(m_database, id(child), {{QStringLiteral("estimatedMicros"), 150}});
        AgentTasks::submitResult(m_database, id(child), passingResult());

        const QVariantMap settled = AgentTasks::requireTask(m_database, id(root));
        QCOMPARE(budget(settled, QStringLiteral("allocatedMicros")), 150);
        QCOMPARE(budget(settled, QStringLiteral("availableMicros")), 850);
    }

    void delegationDepthAndFanOutAreBounded()
    {
        // The lead may delegate one level; a sub-task's own Agent can't
        // reach further below the lead than that.
        const QVariantMap boss = lead();
        const QVariantMap deep = agent(
            QStringLiteral("Delegator"),
            {{QStringLiteral("permissions"), QVariantList{AgentPolicy::libraryRead, AgentPolicy::tasksDelegate, AgentPolicy::modelsPaid}},
             {QStringLiteral("maxDelegationDepth"), 4},
             {QStringLiteral("maxDelegatedTasks"), 16}}
        );
        const auto capped = [](qint64 micros) {
            return QVariantMap{{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), micros}}}};
        };

        const QVariantMap root = create(boss, assignment(QStringLiteral("Root"), capped(1000)));
        AgentTasks::start(m_database, id(root));
        const QVariantMap child = create(deep, assignment(QStringLiteral("Child"), capped(100)), id(root));
        AgentTasks::start(m_database, id(child));

        const QVariantMap tooDeep = errorFrom([&] {
            create(deep, assignment(QStringLiteral("Grandchild"), capped(10)), id(child));
        });
        QCOMPARE(codeFrom(tooDeep), QStringLiteral("DELEGATION_REFUSED"));
        QVERIFY(tooDeep.value(QStringLiteral("message")).toString().contains(QStringLiteral("1 level")));

        // maxDelegatedTasks 3: the fourth is refused.
        create(deep, assignment(QStringLiteral("Two"), capped(10)), id(root));
        create(deep, assignment(QStringLiteral("Three"), capped(10)), id(root));
        QCOMPARE(
            codeFrom(errorFrom([&] { create(deep, assignment(QStringLiteral("Four"), capped(10)), id(root)); })),
            QStringLiteral("DELEGATION_REFUSED")
        );
    }

    // --- Running --------------------------------------------------------

    void aTaskStartsOnceAndRetriesAreBounded()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"), {{QStringLiteral("maxAttempts"), 2}});
        const QVariantMap task = create(worker, assignment(QStringLiteral("Flaky")));
        QCOMPARE(task.value(QStringLiteral("maxAttempts")).toInt(), 2);

        AgentTasks::start(m_database, id(task));
        QCOMPARE(
            codeFrom(errorFrom([&] { AgentTasks::start(m_database, id(task)); })),
            QStringLiteral("INVALID_TRANSITION")
        );

        QCOMPARE(status(AgentTasks::failAttempt(m_database, id(task), QStringLiteral("timeout"), QStringLiteral("x"))), TaskLifecycle::queued);
        AgentTasks::start(m_database, id(task));
        const QVariantMap failed = AgentTasks::failAttempt(m_database, id(task), QStringLiteral("timeout"), QStringLiteral("x"));
        QCOMPARE(status(failed), TaskLifecycle::failed);
        QCOMPARE(failed.value(QStringLiteral("attempt")).toInt(), 2);
        QVERIFY(failed.value(QStringLiteral("finishedAt")).typeId() != QMetaType::Nullptr);
    }

    void resultsMustAnswerEveryCriterionAndWaitForSubTasks()
    {
        const QVariantMap boss = lead();
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap root = create(
            boss,
            assignment(QStringLiteral("Root"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(root));
        create(
            worker,
            assignment(QStringLiteral("Sub"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100}}}}),
            id(root)
        );

        QVariantMap unanswered = passingResult();
        unanswered.insert(QStringLiteral("acceptance"), QVariantList{});
        QCOMPARE(
            codeFrom(errorFrom([&] { AgentTasks::submitResult(m_database, id(root), unanswered); })),
            QStringLiteral("INVALID_RESULT")
        );
        QCOMPARE(
            codeFrom(errorFrom([&] { AgentTasks::submitResult(m_database, id(root), passingResult()); })),
            QStringLiteral("CHILDREN_UNFINISHED")
        );
    }

    void reviewCanSendWorkBackWithFeedback()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap task = create(worker, assignment(QStringLiteral("Reviewed"), {{QStringLiteral("reviewRequired"), true}}));
        AgentTasks::start(m_database, id(task));

        QCOMPARE(status(AgentTasks::submitResult(m_database, id(task), passingResult())), TaskLifecycle::reviewing);
        const QVariantMap sentBack = AgentTasks::requestChanges(m_database, id(task), QStringLiteral("Add a test."));
        QCOMPARE(status(sentBack), TaskLifecycle::queued);
        QCOMPARE(sentBack.value(QStringLiteral("result")).typeId(), QMetaType::Nullptr);
        QCOMPARE(
            sentBack.value(QStringLiteral("checkpoint")).toMap().value(QStringLiteral("reviewFeedback")).toList(),
            QVariantList{QStringLiteral("Add a test.")}
        );

        AgentTasks::start(m_database, id(task));
        AgentTasks::submitResult(m_database, id(task), passingResult());
        QCOMPARE(status(AgentTasks::acceptResult(m_database, id(task))), TaskLifecycle::completed);
    }

    void dependenciesReleaseOrFailTheTasksWaitingOnThem()
    {
        const QVariantMap boss = lead(8);
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const auto capped = [](const QVariantMap &extra = {}) {
            QVariantMap value{{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100}}}};
            for (auto entry = extra.constBegin(); entry != extra.constEnd(); ++entry) {
                value.insert(entry.key(), entry.value());
            }
            return value;
        };
        const QVariantMap root = create(
            boss,
            assignment(QStringLiteral("Root"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(root));

        const QVariantMap build = create(worker, assignment(QStringLiteral("Build"), capped()), id(root));
        const QVariantMap test = create(
            worker,
            assignment(QStringLiteral("Test"), capped({{QStringLiteral("dependsOn"), QVariantList{id(build)}}})),
            id(root)
        );
        QCOMPARE(status(test), TaskLifecycle::waitingDependencies);
        QCOMPARE(test.value(QStringLiteral("dependsOn")).toList(), QVariantList{id(build)});

        AgentTasks::start(m_database, id(build));
        AgentTasks::submitResult(m_database, id(build), passingResult());
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(test))), TaskLifecycle::queued);

        const QVariantMap docs = create(worker, assignment(QStringLiteral("Docs"), capped()), id(root));
        const QVariantMap publish = create(
            worker,
            assignment(QStringLiteral("Publish"), capped({{QStringLiteral("dependsOn"), QVariantList{id(docs)}}})),
            id(root)
        );
        AgentTasks::cancel(m_database, id(docs));
        const QVariantMap broken = AgentTasks::requireTask(m_database, id(publish));
        QCOMPARE(status(broken), TaskLifecycle::failed);
        QVERIFY(broken.value(QStringLiteral("statusReason")).toString().startsWith(QStringLiteral("dependency_failed")));

        // Nothing may wait on a cancelled task, or on another tree's task.
        QCOMPARE(
            codeFrom(errorFrom([&] {
                create(worker, assignment(QStringLiteral("Late"), capped({{QStringLiteral("dependsOn"), QVariantList{id(docs)}}})), id(root));
            })),
            QStringLiteral("DEPENDENCY_REFUSED")
        );
        const QVariantMap stranger = create(worker, assignment(QStringLiteral("Elsewhere")));
        QCOMPARE(
            codeFrom(errorFrom([&] {
                create(worker, assignment(QStringLiteral("Cross"), capped({{QStringLiteral("dependsOn"), QVariantList{id(stranger)}}})), id(root));
            })),
            QStringLiteral("DEPENDENCY_REFUSED")
        );
    }

    void pauseResumeAndCancelReachTheWholeSubtree()
    {
        const QVariantMap boss = lead();
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap root = create(
            boss,
            assignment(QStringLiteral("Root"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(root));
        const QVariantMap child = create(
            worker,
            assignment(QStringLiteral("Sub"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 300}}}}),
            id(root)
        );
        AgentTasks::start(m_database, id(child));
        AgentTasks::requestInput(m_database, id(child), QStringLiteral("Which branch?"));

        AgentTasks::pause(m_database, id(root), QStringLiteral("person paused"));
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(root))), TaskLifecycle::paused);
        const QVariantMap pausedChild = AgentTasks::requireTask(m_database, id(child));
        QCOMPARE(status(pausedChild), TaskLifecycle::paused);
        QCOMPARE(pausedChild.value(QStringLiteral("pausedFrom")).toString(), TaskLifecycle::waitingInput);

        AgentTasks::resume(m_database, id(root));
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(root))), TaskLifecycle::queued);
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(child))), TaskLifecycle::waitingInput);

        AgentTasks::cancel(m_database, id(root), QStringLiteral("redirected"));
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(child))), TaskLifecycle::cancelled);
        const QVariantMap cancelled = AgentTasks::requireTask(m_database, id(root));
        QCOMPARE(status(cancelled), TaskLifecycle::cancelled);
        QCOMPARE(budget(cancelled, QStringLiteral("allocatedMicros")), 0);
        QVERIFY(AgentTasks::unfinishedTasks(m_database).isEmpty());

        QCOMPARE(
            codeFrom(errorFrom([&] { AgentTasks::cancel(m_database, id(root)); })),
            QStringLiteral("INVALID_TRANSITION")
        );
    }

    // --- Money ----------------------------------------------------------

    void reservationsHoldMoneyAndOverspendingStopsTheTask()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"), {}, QStringLiteral("openai"));
        const QVariantMap task = create(
            worker,
            assignment(QStringLiteral("Spend"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(task));

        const QVariantMap held = AgentTasks::reserve(m_database, id(task), 700);
        QCOMPARE(budget(held.value(QStringLiteral("task")).toMap(), QStringLiteral("availableMicros")), 300);
        QCOMPARE(
            codeFrom(errorFrom([&] { AgentTasks::reserve(m_database, id(task), 301); })),
            QStringLiteral("BUDGET_EXHAUSTED")
        );

        // The provider confirmed less than the estimate: the confirmed
        // figure is what counts, and both are kept.
        const QVariantMap settled = AgentTasks::settle(
            m_database,
            held.value(QStringLiteral("reservationId")).toString(),
            {{QStringLiteral("estimatedMicros"), 650},
             {QStringLiteral("confirmedMicros"), 600},
             {QStringLiteral("inputTokens"), 1200},
             {QStringLiteral("outputTokens"), 300}}
        );
        QCOMPARE(budget(settled, QStringLiteral("chargedMicros")), 600);
        QCOMPARE(budget(settled, QStringLiteral("estimatedMicros")), 650);
        QCOMPARE(budget(settled, QStringLiteral("confirmedMicros")), 600);
        QCOMPARE(budget(settled, QStringLiteral("reservedMicros")), 0);
        QCOMPARE(settled.value(QStringLiteral("usage")).toMap().value(QStringLiteral("inputTokens")).toLongLong(), 1200);

        // A request that cost more than was left stops the task for a person.
        const QVariantMap second = AgentTasks::reserve(m_database, id(task), 400);
        const QVariantMap over = AgentTasks::settle(
            m_database,
            second.value(QStringLiteral("reservationId")).toString(),
            {{QStringLiteral("estimatedMicros"), 450}}
        );
        QCOMPARE(status(over), TaskLifecycle::waitingInput);
        QCOMPARE(over.value(QStringLiteral("statusReason")).toString(), QStringLiteral("budget_exhausted"));
        QCOMPARE(budget(over, QStringLiteral("availableMicros")), -50);

        // Answering without raising the cap doesn't let it spend more: it
        // goes straight back to waiting for a person.
        AgentTasks::provideInput(m_database, id(task), QStringLiteral("Carry on"));
        const QVariantMap held2 = AgentTasks::start(m_database, id(task));
        QCOMPARE(status(held2), TaskLifecycle::waitingInput);
        QCOMPARE(held2.value(QStringLiteral("statusReason")).toString(), QStringLiteral("budget_exhausted"));
        QCOMPARE(held2.value(QStringLiteral("attempt")).toInt(), 1);
    }

    void recoveryChargesMoneyInFlightAndRequeues()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"), {{QStringLiteral("maxAttempts"), 2}}, QStringLiteral("openai"));
        const QVariantMap task = create(
            worker,
            assignment(QStringLiteral("Crash"), {{QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}}}})
        );
        AgentTasks::start(m_database, id(task));
        AgentTasks::reserve(m_database, id(task), 200);

        QCOMPARE(AgentTasks::recoverInterrupted(m_database), 1);
        const QVariantMap recovered = AgentTasks::requireTask(m_database, id(task));
        QCOMPARE(status(recovered), TaskLifecycle::queued);
        QCOMPARE(recovered.value(QStringLiteral("statusReason")).toString(), QStringLiteral("interrupted"));
        QCOMPARE(budget(recovered, QStringLiteral("chargedMicros")), 200);
        QCOMPARE(budget(recovered, QStringLiteral("confirmedMicros")), 0);
        QCOMPARE(budget(recovered, QStringLiteral("reservedMicros")), 0);

        // Out of attempts, it fails instead of looping.
        AgentTasks::start(m_database, id(task));
        QCOMPARE(AgentTasks::recoverInterrupted(m_database), 1);
        QCOMPARE(status(AgentTasks::requireTask(m_database, id(task))), TaskLifecycle::failed);
        QCOMPARE(AgentTasks::recoverInterrupted(m_database), 0);
    }

    void everyChangeIsAnEvent()
    {
        const QVariantMap worker = agent(QStringLiteral("Worker"));
        const QVariantMap task = create(worker, assignment(QStringLiteral("Logged")));
        AgentTasks::start(m_database, id(task));
        AgentTasks::saveCheckpoint(m_database, id(task), {{QStringLiteral("step"), 2}});
        AgentTasks::submitResult(m_database, id(task), passingResult());

        QStringList types;
        int previous = 0;
        for (const QVariant &event : AgentTasks::events(m_database, id(task))) {
            const QVariantMap map = event.toMap();
            QCOMPARE(map.value(QStringLiteral("sequence")).toInt(), previous + 1);
            previous = map.value(QStringLiteral("sequence")).toInt();
            types.append(map.value(QStringLiteral("eventType")).toString());
        }
        QCOMPARE(
            types,
            (QStringList{
                QStringLiteral("task.created"),
                QStringLiteral("task.status"),
                QStringLiteral("task.checkpoint"),
                QStringLiteral("task.result"),
                QStringLiteral("task.status"),
            })
        );
        QCOMPARE(AgentTasks::events(m_database, id(task), 3).size(), 2);
    }
};

QTEST_GUILESS_MAIN(CoreOrchestrationTest)

#include "core_orchestration_test.moc"
