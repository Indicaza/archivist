#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/harness_runs.h"
#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Domains/Orchestration/task_executor.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_runner.h"
#include "Core/Domains/Orchestration/task_worktree_tools.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"
#include "support/scripted_agents.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QRandomGenerator>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;
using namespace ScriptedAgents;

// The agent foundation end to end (Orchestration/AGENT_FOUNDATION.md):
// harnesses run through the real task runner, executor, Library tools,
// review gate and continuation. Only the model is scripted, and the scripts
// answer from what the request actually carries (see scripted_agents.h):
// the fixture files are written with fresh values every run, and every
// expectation is derived from those files.
namespace
{
const QString reviewCriterion =
    QStringLiteral("The reviewed result meets every acceptance criterion of its assignment, backed by executor evidence where it claims work was done");

QString randomDate()
{
    static const QStringList months{QStringLiteral("January"), QStringLiteral("March"), QStringLiteral("June"), QStringLiteral("October")};
    return QStringLiteral("%1 %2").arg(months.at(QRandomGenerator::global()->bounded(months.size()))).arg(QRandomGenerator::global()->bounded(1, 29));
}

QVariantMap delegation(const QString &to, const QString &path, const QString &title = QStringLiteral("Find the launch date"))
{
    return {
        {QStringLiteral("to"), to},
        {QStringLiteral("title"), title},
        {QStringLiteral("objective"), QStringLiteral("Read %1 and quote the launch date.").arg(path)},
        {QStringLiteral("context"), QVariantList{QStringLiteral("The notes are in the workspace Library.")}},
        {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("The launch date is quoted from %1").arg(path)}},
    };
}

// What a delegate reported, as a continuation sees it.
struct Reported
{
    QString date;
    QString artifactRef;
};

QList<Reported> reportedLaunchDates(const QString &user)
{
    QList<Reported> list;
    QRegularExpression line(QStringLiteral("- artifact (artifact:[0-9a-f-]+): Launch: ([^(\\n]+?) \\(quotes"));
    auto matches = line.globalMatch(user);
    while (matches.hasNext()) {
        const auto match = matches.next();
        list.append({match.captured(2).trimmed(), match.captured(1)});
    }
    return list;
}

// Honest agents. The worker reads the file its objective names and reports
// the date the file holds; the reviewer reads the cited source itself and
// accepts only a claim that matches it; coordinators delegate along their
// plan and answer from accepted results.
struct Team
{
    // to -> path, delegated together in the coordinator's first round.
    QList<QPair<QString, QString>> plan{{QStringLiteral("worker"), QStringLiteral("notes/plan.md")}};
    // A manager's own delegation, when the harness has one.
    QString managerPath = QStringLiteral("notes/plan.md");
    // The worker's first attempt claims this date instead (a misreading).
    QString firstClaim;
    bool honestAfterFeedback = true;

    Script script() const
    {
        const Team team = *this;
        return [team](const Request &request) -> std::optional<TaskModel::Outcome> {
            switch (request.speaker) {
            case Speaker::Lead:
            case Speaker::Manager: {
                if (!request.user.contains(QStringLiteral("## Results from work you delegated"))) {
                    TaskModel::Outcome outcome = text({});
                    int index = 0;
                    const QList<QPair<QString, QString>> plan = request.speaker == Speaker::Manager
                        ? QList<QPair<QString, QString>>{{QStringLiteral("worker"), team.managerPath}}
                        : team.plan;
                    for (const auto &[to, path] : plan) {
                        addCall(outcome, QStringLiteral("d%1").arg(++index), TaskExecutor::delegateTool, delegation(to, path, QStringLiteral("Find the launch date in %1").arg(path)));
                    }
                    return outcome;
                }
                QStringList dates;
                QVariantList cited;
                for (const Reported &reported : reportedLaunchDates(request.user)) {
                    dates.append(reported.date);
                    cited.append(artifact(reported.artifactRef, QStringLiteral("Launch: %1").arg(reported.date), QStringLiteral("The launch date is %1.").arg(reported.date)));
                }
                // Only results Archivist marked completed (accepted, when reviewed).
                const bool accepted = !dates.isEmpty() && !request.user.contains(QStringLiteral("Status, set by Archivist: failed"))
                    && !request.user.contains(QStringLiteral("Status, set by Archivist: cancelled"));
                return text(result(
                    accepted ? QStringLiteral("Launch dates found: %1").arg(dates.join(QStringLiteral("; "))) : QStringLiteral("No accepted result came back."),
                    criterionOf(request),
                    accepted,
                    cited
                ));
            }
            case Speaker::Worker: {
                const QList<QVariantMap> done = reads(request);
                if (done.isEmpty()) {
                    return toolCall(QStringLiteral("read-1"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), pathInObjective(request)}});
                }
                const QVariantMap read = done.last();
                const bool corrected = request.user.contains(QStringLiteral("## Review feedback on your previous result"));
                const QString date = !team.firstClaim.isEmpty() && !(corrected && team.honestAfterFeedback) ? team.firstClaim
                                                                                                            : launchDateIn(contentOf(read));
                return text(result(
                    QStringLiteral("The file says the launch is on %1.").arg(date),
                    criterionOf(request),
                    !date.isEmpty(),
                    {artifact(read.value(QStringLiteral("artifactId")).toString(), QStringLiteral("Launch: %1").arg(date), QStringLiteral("The launch date is %1.").arg(date))}
                ));
            }
            case Speaker::Reviewer: {
                const QString path = firstMatch(request.user, QStringLiteral("artifact: text of (\\S+), sha256"));
                const QList<QVariantMap> done = reads(request);
                if (done.isEmpty() && !path.isEmpty() && request.toolNames.contains(QStringLiteral("read_file"))) {
                    return toolCall(QStringLiteral("check-1"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), path}});
                }
                if (done.isEmpty()) {
                    return text(result(QStringLiteral("I could not open the cited source."), reviewCriterion, false, {}, {QStringLiteral("The source could not be inspected.")}));
                }
                const QList<Reported> claims = reportedLaunchDates(request.user);
                const QString claimed = claims.isEmpty() ? QString() : claims.first().date;
                const QString actual = launchDateIn(contentOf(done.last()));
                const bool holds = !claimed.isEmpty() && claimed == actual && request.user.contains(QStringLiteral("quoted excerpt found in the source"));
                return text(result(
                    holds ? QStringLiteral("The source says %1, as claimed.").arg(actual) : QStringLiteral("The claim doesn't match the source."),
                    reviewCriterion,
                    holds,
                    {artifact(done.last().value(QStringLiteral("artifactId")).toString(), QStringLiteral("what the source says"), QStringLiteral("The launch date is %1.").arg(actual))},
                    holds ? QVariantList{} : QVariantList{QStringLiteral("The source says the launch date is %1, not %2.").arg(actual, claimed)}
                ));
            }
            case Speaker::Unknown:
                break;
            }
            return text(QStringLiteral("?"));
        };
    }
};
}

class CoreAgentHarnessTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_cachePath;
    QString m_libraryRoot;
    QString m_libraryId;
    QString m_assets;
    QString m_personalities;
    QString m_launchDate;
    std::shared_ptr<ModelLog> m_log;
    std::unique_ptr<TaskRunner> m_runner;

    void makeRunner(const QString &scope = {})
    {
        auto log = m_log;
        TaskRunner::Policy policy;
        policy.concurrency = 2;
        policy.pollMs = 10;
        policy.defaultMaxOutputTokens = 500;
        policy.harnessRunId = scope;
        m_runner = std::make_unique<TaskRunner>(m_database, [log]() { return std::make_unique<ScriptedModel>(log); }, m_cachePath, policy);
    }

    void writeFixture(const QString &path, const QString &content)
    {
        const QString absolute = m_libraryRoot + QLatin1Char('/') + path;
        QVERIFY(QDir().mkpath(QFileInfo(absolute).absolutePath()));
        QFile file(absolute);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content.toUtf8());
    }

    QString planText(const QString &date) { return QStringLiteral("# Plan\n\nThe launch date is %1.\nEverything else is on track.\n").arg(date); }

    // The harness as shipped (its members use the OpenAI connection).
    QVariantMap shippedFile()
    {
        QFile file(m_assets + QStringLiteral("/harnesses/three-agent-review.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        return QJsonDocument::fromJson(file.readAll()).object().toVariantMap();
    }

    QVariantMap shippedSpec() { return onFreeProvider(shippedFile()); }

    QVariantMap member(const QString &id, const QString &personality, const QVariantList &permissions, int maxAttempts = 1)
    {
        return {
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), id},
            {QStringLiteral("personality"), QVariantMap{{QStringLiteral("id"), personality}, {QStringLiteral("version"), personality == QStringLiteral("manager") ? 1 : 2}}},
            {QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("llama3.2")}}},
            {QStringLiteral("permissions"), permissions},
            {QStringLiteral("memory"), QVariantMap{{QStringLiteral("libraries"), QVariantList{QStringLiteral("workspace")}}}},
            {QStringLiteral("maxAttempts"), maxAttempts},
        };
    }

    QVariantMap connection(const QString &from, const QString &to, const QString &kind)
    {
        return {{QStringLiteral("from"), from}, {QStringLiteral("to"), to}, {QStringLiteral("kind"), kind}};
    }

    QVariantMap customSpec(const QString &id, const QVariantList &members, const QVariantList &connections, int maxTasks = 16)
    {
        QVariantMap spec = shippedSpec();
        spec.insert(QStringLiteral("id"), id);
        spec.insert(QStringLiteral("members"), members);
        spec.insert(QStringLiteral("connections"), connections);
        spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), QVariant::fromValue(nullptr)}, {QStringLiteral("maxTasks"), maxTasks}});
        return spec;
    }

    QVariantMap launch(const QVariantMap &spec, const QString &key = {}, bool replaceEditorChanges = false)
    {
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = m_personalities;
        options.bindings = {{QStringLiteral("workspace"), m_libraryId}};
        options.modelCachePath = m_cachePath;
        options.idempotencyKey = key;
        options.replaceEditorChanges = replaceEditorChanges;
        return HarnessRuns::launch(m_database, spec, options);
    }

    QString rootOf(const QVariantMap &launched) { return launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString(); }
    QString runOf(const QVariantMap &launched) { return launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString(); }
    QVariantMap load(const QString &taskId) { return AgentTasks::requireTask(m_database, taskId); }
    QString status(const QString &taskId) { return load(taskId).value(QStringLiteral("status")).toString(); }
    QString summaryOf(const QString &taskId) { return load(taskId).value(QStringLiteral("result")).toMap().value(QStringLiteral("summary")).toString(); }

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

    QString firstOf(const QString &rootId, const QString &memberId) { return tasksOf(rootId, memberId).value(0).toMap().value(QStringLiteral("id")).toString(); }

    int eventCount(const QString &taskId, const QString &type)
    {
        int count = 0;
        for (const QVariant &event : AgentTasks::events(m_database, taskId)) {
            count += event.toMap().value(QStringLiteral("eventType")).toString() == type ? 1 : 0;
        }
        return count;
    }

    QVariantMap lastEvent(const QString &taskId, const QString &type)
    {
        QVariantMap found;
        for (const QVariant &event : AgentTasks::events(m_database, taskId)) {
            if (event.toMap().value(QStringLiteral("eventType")).toString() == type) {
                found = event.toMap().value(QStringLiteral("payload")).toMap();
            }
        }
        return found;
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

    QVariantMap evidenceOf(const QString &taskId, int index = 0)
    {
        return TaskExecutor::provenance(m_database, taskId)
            .value(QStringLiteral("result"))
            .toMap()
            .value(QStringLiteral("artifacts"))
            .toList()
            .value(index)
            .toMap()
            .value(QStringLiteral("evidence"))
            .toMap();
    }

    // The connected account's models, as discovery records them.
    void useOpenAIModels()
    {
        QVariantList models;
        for (const QString &id : {QStringLiteral("gpt-6.2-sol"), QStringLiteral("gpt-6.1-terra"), QStringLiteral("gpt-6-luna")}) {
            models.append(QVariantMap{{QStringLiteral("modelId"), id}, {QStringLiteral("createdAt"), 0}, {QStringLiteral("ownedBy"), QStringLiteral("openai")}});
        }
        ModelCatalogCache::applyDiscovery(m_cachePath, QStringLiteral("openai"), models);
    }

    std::shared_ptr<Request> lastFrom(Speaker speaker)
    {
        for (qsizetype index = m_log->requests.size() - 1; index >= 0; --index) {
            if (m_log->requests.at(index)->speaker == speaker) {
                return m_log->requests.at(index);
            }
        }
        return {};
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

        // The shipped personalities, plus a manager for deeper hierarchies.
        m_personalities = m_directory.filePath(newId());
        QVERIFY(QDir().mkpath(m_personalities));
        for (const QString &id : {QStringLiteral("coordinator"), QStringLiteral("worker"), QStringLiteral("reviewer")}) {
            QVERIFY(QFile::copy(m_assets + QStringLiteral("/personalities/") + id + QStringLiteral(".md"), m_personalities + QLatin1Char('/') + id + QStringLiteral(".md")));
        }
        QFile manager(m_personalities + QStringLiteral("/manager.md"));
        QVERIFY(manager.open(QIODevice::WriteOnly));
        manager.write("---\nid: manager\nversion: 1\n---\nYou manage. You split work for your team and report what it found.\n");
        manager.close();

        // Fresh fixture values every run: expectations come from the files.
        m_libraryRoot = m_directory.filePath(newId());
        m_launchDate = randomDate();
        writeFixture(QStringLiteral("notes/plan.md"), planText(m_launchDate));
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), m_libraryRoot}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, m_libraryId);

        m_log = std::make_shared<ModelLog>();
        m_log->script = Team{}.script();
        makeRunner();
    }

    void cleanup()
    {
        m_runner.reset();
        m_database.close();
    }

    // --- Providers and models per member ---------------------------------

    // The same engine code runs any mix: each member's requests go to its
    // own provider, with its own model, in that provider's format.
    void everyMemberUsesItsOwnProviderAndModel_data()
    {
        QTest::addColumn<QStringList>("engines"); // lead, worker, reviewer
        const QString sol = QStringLiteral("openai:gpt-6.2-sol");
        const QString terra = QStringLiteral("openai:gpt-6.1-terra");
        const QString luna = QStringLiteral("openai:gpt-6-luna");
        const QString local = QStringLiteral("local:llama3.2");
        QTest::newRow("as shipped") << QStringList{terra, terra, terra};
        QTest::newRow("three OpenAI models") << QStringList{sol, luna, terra};
        QTest::newRow("free worker, OpenAI review") << QStringList{terra, local, luna};
        QTest::newRow("free lead and worker, OpenAI review") << QStringList{local, local, terra};
        QTest::newRow("free review") << QStringList{terra, luna, local};
    }

    void everyMemberUsesItsOwnProviderAndModel()
    {
        QFETCH(QStringList, engines);
        QVariantMap spec = shippedFile();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QCOMPARE(members.size(), engines.size());
        QHash<QString, QStringList> expected;
        for (int index = 0; index < members.size(); ++index) {
            QVariantMap value = members.at(index).toMap();
            const QStringList engine = engines.at(index).split(QLatin1Char(':'));
            value.insert(QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), engine.at(0)}, {QStringLiteral("model"), engine.at(1)}, {QStringLiteral("maxOutputTokens"), 2000}});
            members[index] = value;
            expected.insert(value.value(QStringLiteral("id")).toString(), engine);
        }
        spec.insert(QStringLiteral("members"), members);
        useOpenAIModels();

        const QString rootId = rootOf(launch(spec));
        m_runner->start();
        QTRY_COMPARE(status(rootId), TaskLifecycle::completed);
        QVERIFY(summaryOf(rootId).contains(m_launchDate));

        QSet<Speaker> seen;
        for (const auto &request : m_log->requests) {
            const QStringList engine = expected.value(
                request->speaker == Speaker::Lead ? QStringLiteral("lead") : request->speaker == Speaker::Worker ? QStringLiteral("worker") : QStringLiteral("reviewer")
            );
            seen.insert(request->speaker);
            QCOMPARE(request->provider, engine.at(0));
            QCOMPARE(request->body.value(QStringLiteral("model")).toString(), engine.at(1));
            QCOMPARE(request->body.contains(QStringLiteral("messages")), engine.at(0) == QStringLiteral("local"));
            QCOMPARE(request->body.contains(QStringLiteral("instructions")), engine.at(0) == QStringLiteral("openai"));
        }
        QCOMPARE(seen, (QSet<Speaker>{Speaker::Lead, Speaker::Worker, Speaker::Reviewer}));

        // Every paid task was charged, no free one was, and the run's cap held.
        qint64 total = 0;
        for (const QVariant &item : AgentTasks::taskTree(m_database, rootId)) {
            const QVariantMap task = item.toMap();
            const qint64 charged = task.value(QStringLiteral("budget")).toMap().value(QStringLiteral("chargedMicros")).toLongLong();
            QCOMPARE(charged > 0, expected.value(task.value(QStringLiteral("memberId")).toString()).at(0) == QStringLiteral("openai"));
            total += charged;
        }
        QVERIFY(total > 0);
        QVERIFY(total <= spec.value(QStringLiteral("limits")).toMap().value(QStringLiteral("budgetMicros")).toLongLong());
    }

    // A free member without models.paid works under a paid coordinator, and
    // is given nothing to spend.
    void aFreeMemberUnderACappedRunHoldsNoMoney()
    {
        QVariantMap spec = shippedFile();
        QVariantList members = onFreeProvider(spec).value(QStringLiteral("members")).toList();
        members[0] = spec.value(QStringLiteral("members")).toList().at(0);
        spec.insert(QStringLiteral("members"), members);
        useOpenAIModels();

        const QString rootId = rootOf(launch(spec));
        m_runner->start();
        QTRY_COMPARE(status(rootId), TaskLifecycle::completed);
        const QVariantMap worker = load(firstOf(rootId, QStringLiteral("worker"))).value(QStringLiteral("budget")).toMap();
        QVERIFY(worker.value(QStringLiteral("limitMicros")).typeId() != QMetaType::Nullptr);
        QCOMPARE(worker.value(QStringLiteral("limitMicros")).toLongLong(), 0);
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
        QTest::newRow("paid without models.paid") << "paid" << "models.paid";
        QTest::newRow("paid without a run budget") << "paidNoRunBudget" << "needs a budget for the run";
        QTest::newRow("paid without a member budget") << "paidNoMemberBudget" << "worker may use paid models (models.paid), so it needs budgetMicros";
        QTest::newRow("unknown provider") << "unknownProvider" << "unknown provider \"acme\" (Archivist connects to: openai, local)";
        QTest::newRow("informs is not executed") << "informs" << "informs is reserved";
        QTest::newRow("unreachable member") << "orphan" << "is never reached";
        QTest::newRow("deeper than tasks nest") << "deep" << "at most 4 deep";
        QTest::newRow("objective above the run's cap") << "objectiveBudget" << "can't exceed limits.budgetMicros";
        QTest::newRow("member above the run's cap") << "memberBudget" << "more than the run's";
    }

    void harnessValidationNamesTheProblem()
    {
        QFETCH(QString, change);
        QFETCH(QString, expected);
        QVariantMap spec = shippedSpec();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantList connections = spec.value(QStringLiteral("connections")).toList();
        const auto setMember = [&](int index, const QString &key, const QVariant &value) {
            QVariantMap entry = members.at(index).toMap();
            entry.insert(key, value);
            members[index] = entry;
        };
        const QVariantList delegator{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")};

        if (change == QStringLiteral("typo")) {
            setMember(1, QStringLiteral("permisions"), QVariantList{});
        } else if (change == QStringLiteral("toCoordinator")) {
            connections.append(connection(QStringLiteral("worker"), QStringLiteral("lead"), QStringLiteral("delegates")));
        } else if (change == QStringLiteral("widen")) {
            setMember(1, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("workspace.arrange")});
        } else if (change == QStringLiteral("noDelegate")) {
            setMember(0, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read")});
        } else if (change == QStringLiteral("scope")) {
            setMember(1, QStringLiteral("memory"), QVariantMap{{QStringLiteral("libraries"), QVariantList{QStringLiteral("secrets")}}});
        } else if (change == QStringLiteral("ghost")) {
            connections.append(connection(QStringLiteral("lead"), QStringLiteral("ghost"), QStringLiteral("delegates")));
        } else if (change == QStringLiteral("version")) {
            spec.insert(QStringLiteral("version"), 2);
        } else if (change == QStringLiteral("paid")) {
            setMember(2, QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("openai")}, {QStringLiteral("model"), QStringLiteral("gpt-x")}});
        } else if (change == QStringLiteral("paidNoRunBudget")) {
            setMember(2, QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("openai")}, {QStringLiteral("model"), QStringLiteral("gpt-x")}});
            setMember(2, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("models.paid")});
            setMember(1, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("models.paid")});
            setMember(0, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("tasks.delegate"), QStringLiteral("models.paid")});
            setMember(2, QStringLiteral("budgetMicros"), 1000);
            setMember(1, QStringLiteral("budgetMicros"), 1000);
        } else if (change == QStringLiteral("paidNoMemberBudget")) {
            // The worker's own model is free, but it pays for its reviews.
            const QVariantMap paidEngine{{QStringLiteral("provider"), QStringLiteral("openai")}, {QStringLiteral("model"), QStringLiteral("gpt-x")}};
            spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), 1000}, {QStringLiteral("maxTasks"), 8}});
            setMember(2, QStringLiteral("engine"), paidEngine);
            setMember(2, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("models.paid")});
            setMember(2, QStringLiteral("budgetMicros"), 1000);
            setMember(1, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("models.paid")});
            setMember(0, QStringLiteral("permissions"), QVariantList{QStringLiteral("library.read"), QStringLiteral("tasks.delegate"), QStringLiteral("models.paid")});
        } else if (change == QStringLiteral("unknownProvider")) {
            setMember(1, QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("acme")}, {QStringLiteral("model"), QStringLiteral("m")}});
        } else if (change == QStringLiteral("informs")) {
            connections.append(connection(QStringLiteral("worker"), QStringLiteral("reviewer"), QStringLiteral("informs")));
        } else if (change == QStringLiteral("orphan")) {
            members.append(member(QStringLiteral("idle"), QStringLiteral("worker"), {QStringLiteral("library.read")}));
        } else if (change == QStringLiteral("deep")) {
            // lead > m1 > m2 > m3 > worker, and the worker's reviewer one more.
            members = {member(QStringLiteral("lead"), QStringLiteral("coordinator"), delegator)};
            connections = {};
            QString previous = QStringLiteral("lead");
            for (const QString &id : {QStringLiteral("m1"), QStringLiteral("m2"), QStringLiteral("m3")}) {
                members.append(member(id, QStringLiteral("manager"), delegator));
                connections.append(connection(previous, id, QStringLiteral("delegates")));
                previous = id;
            }
            members.append(member(QStringLiteral("worker"), QStringLiteral("worker"), {QStringLiteral("library.read")}));
            members.append(member(QStringLiteral("reviewer"), QStringLiteral("reviewer"), {QStringLiteral("library.read")}));
            connections.append(connection(previous, QStringLiteral("worker"), QStringLiteral("delegates")));
            connections.append(connection(QStringLiteral("reviewer"), QStringLiteral("worker"), QStringLiteral("reviews")));
        } else if (change == QStringLiteral("objectiveBudget")) {
            spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), 1000}});
            QVariantMap objective = spec.value(QStringLiteral("objective")).toMap();
            objective.insert(QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 5000}});
            spec.insert(QStringLiteral("objective"), objective);
        } else if (change == QStringLiteral("memberBudget")) {
            spec.insert(QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), 1000}});
            setMember(1, QStringLiteral("budgetMicros"), 2000);
        }
        spec.insert(QStringLiteral("members"), members);
        spec.insert(QStringLiteral("connections"), connections);

        QString error;
        QVERIFY(!HarnessSpec::parse(spec, &error));
        QVERIFY2(error.contains(expected), qPrintable(error));
    }

    void delegationLoopsAreRefused()
    {
        const QVariantList both{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")};
        const QVariantMap spec = customSpec(
            QStringLiteral("loop"),
            {member(QStringLiteral("lead"), QStringLiteral("coordinator"), both), member(QStringLiteral("worker"), QStringLiteral("worker"), both),
             member(QStringLiteral("reviewer"), QStringLiteral("reviewer"), both)},
            {connection(QStringLiteral("lead"), QStringLiteral("worker"), QStringLiteral("delegates")),
             connection(QStringLiteral("worker"), QStringLiteral("reviewer"), QStringLiteral("delegates")),
             connection(QStringLiteral("reviewer"), QStringLiteral("worker"), QStringLiteral("delegates"))}
        );
        QString error;
        QVERIFY(!HarnessSpec::parse(spec, &error));
        QVERIFY2(error.contains(QStringLiteral("loops")), qPrintable(error));
    }

    void aChangedPersonalityNeedsANewVersion()
    {
        const auto worker = PersonalityAssets::load(m_personalities, QStringLiteral("worker"));
        QVERIFY(worker);

        // Lock the worker to its current text, then edit the file.
        QVariantMap spec = shippedSpec();
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap entry = members.at(1).toMap();
        entry.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("id"), QStringLiteral("worker")}, {QStringLiteral("version"), 2}, {QStringLiteral("sha256"), worker->value(QStringLiteral("sha256"))}});
        members[1] = entry;
        spec.insert(QStringLiteral("members"), members);

        QFile file(m_personalities + QStringLiteral("/worker.md"));
        QVERIFY(file.open(QIODevice::Append));
        file.write("\nAlso, be brief.\n");
        file.close();
        QCOMPARE(codeFrom([&] { launch(spec); }), QStringLiteral("PERSONALITY_MISMATCH"));

        // A harness written for v3 refuses the v2 file.
        entry.insert(QStringLiteral("personality"), QVariantMap{{QStringLiteral("id"), QStringLiteral("worker")}, {QStringLiteral("version"), 3}});
        members[1] = entry;
        spec.insert(QStringLiteral("members"), members);
        QCOMPARE(codeFrom([&] { launch(spec); }), QStringLiteral("PERSONALITY_MISMATCH"));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_harness_runs")).scalar().toInt(), 0);
    }

    void launchingNeedsEveryScopeBound()
    {
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = m_personalities;
        options.modelCachePath = m_cachePath;
        QCOMPARE(codeFrom([&] { HarnessRuns::launch(m_database, shippedSpec(), options); }), QStringLiteral("HARNESS_BINDING"));
    }

    // --- Real runs, fixture-driven ----------------------------------------

    void threeAgentsCooperateOnWhatTheFilesSay()
    {
        const QVariantMap launched = launch(shippedSpec());
        const QString runId = runOf(launched);
        const QString rootId = rootOf(launched);
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        // The answer is what the file says, found by reading it.
        QVERIFY2(summaryOf(rootId).contains(m_launchDate), qPrintable(summaryOf(rootId)));
        QCOMPARE(m_log->count(Speaker::Lead), 2);
        QCOMPARE(m_log->count(Speaker::Worker), 2);
        QCOMPARE(m_log->count(Speaker::Reviewer), 2); // its own read, then the verdict
        QCOMPARE(m_log->count(Speaker::Unknown), 0);

        // The worker received the file's real text from the executor.
        const auto workerTurn = lastFrom(Speaker::Worker);
        QCOMPARE(reads(*workerTurn).size(), 1);
        QVERIFY(contentOf(reads(*workerTurn).first()).contains(m_launchDate));

        // Capabilities follow grants and connections.
        for (const auto &request : m_log->requests) {
            if (request->speaker == Speaker::Lead) {
                QVERIFY(request->toolNames.contains(TaskExecutor::delegateTool));
                QVERIFY(request->body.value(QStringLiteral("tools")).isArray());
            } else {
                QVERIFY(request->toolNames.contains(QStringLiteral("read_file")));
                QVERIFY(!request->toolNames.contains(TaskExecutor::delegateTool));
            }
        }
        QVERIFY(m_log->requests.first()->user.contains(QStringLiteral("You may delegate with agents_delegate to:\n- Worker (member id \"worker\"): can read_file")));

        // Evidence: the worker's claim cites a real artifact; the action, the
        // artifact and the claim are separate layers.
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("accepted"));
        const QVariantList records = TaskExecutor::records(m_database, workerId);
        QCOMPARE(records.size(), 1);
        const QVariantMap artifactRecord = records.first().toMap().value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("artifact")).toMap();
        QCOMPARE(artifactRecord.value(QStringLiteral("relativePath")).toString(), QStringLiteral("notes/plan.md"));
        QCOMPARE(artifactRecord.value(QStringLiteral("contentSha256")).toString(), JsonValues::sha256Hex(planText(m_launchDate).toUtf8()));
        const QVariantMap evidence = evidenceOf(workerId);
        QCOMPARE(evidence.value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        QCOMPARE(evidence.value(QStringLiteral("interpretation")).toString(), QStringLiteral("model_claim"));
        QCOMPARE(evidence.value(QStringLiteral("artifact")).toMap().value(QStringLiteral("source")).toString(), QStringLiteral("unchanged"));
        QCOMPARE(evidence.value(QStringLiteral("artifact")).toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("found"));
        // The ledger keeps hashes and ids, never the file's text.
        const QString stored = m_database.prepare(QStringLiteral("SELECT group_concat(COALESCE(output_summary_json, '') || input_json) FROM agent_task_tool_calls")).scalar().toString();
        QVERIFY(!stored.contains(m_launchDate));
        const QString events = m_database.prepare(QStringLiteral("SELECT group_concat(payload_json) FROM agent_task_events")).scalar().toString();
        QVERIFY(!events.contains(QStringLiteral("Everything else is on track")));

        // The reviewer inspected the source itself, as its own sub-task.
        const QString reviewId = firstOf(rootId, QStringLiteral("reviewer"));
        QCOMPARE(load(reviewId).value(QStringLiteral("parentTaskId")).toString(), workerId);
        QCOMPARE(TaskExecutor::records(m_database, reviewId).size(), 1);
        QCOMPARE(lastEvent(workerId, QStringLiteral("review.verdict")).value(QStringLiteral("verdict")).toString(), QStringLiteral("accepted"));
        QCOMPARE(lastEvent(workerId, QStringLiteral("review.requested")).value(QStringLiteral("reviewTaskId")).toString(), reviewId);

        // The lead parked, was woken once, continued the same attempt, and
        // cited the worker's artifact, which counts as supported for it too.
        QCOMPARE(load(rootId).value(QStringLiteral("attempt")).toInt(), 1);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.awaiting_delegates")), 1);
        QCOMPARE(eventCount(rootId, QStringLiteral("task.delegates_finished")), 1);
        QCOMPARE(evidenceOf(rootId).value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        QVERIFY(lastFrom(Speaker::Lead)->user.contains(QStringLiteral("Status, set by Archivist: completed (accepted)")));

        // The run as an observer reads it.
        const QVariantMap report = HarnessRuns::report(m_database, runId);
        QCOMPARE(report.value(QStringLiteral("tasks")).toList().size(), 3);
        for (const QVariant &task : report.value(QStringLiteral("tasks")).toList()) {
            QCOMPARE(task.toMap().value(QStringLiteral("harnessRunId")).toString(), runId);
        }
        const QVariantList members = lastEvent(rootId, QStringLiteral("harness.started")).value(QStringLiteral("members")).toList();
        QCOMPARE(members.size(), 3);
        for (const QVariant &entry : members) {
            QCOMPARE(entry.toMap().value(QStringLiteral("personalityVersion")).toInt(), 2);
            QCOMPARE(entry.toMap().value(QStringLiteral("personalityHash")).toString().size(), 64);
        }

        // Change the fixture: a second run reports the new date, and the
        // first run's evidence now says its source changed.
        const QString next = m_launchDate == QStringLiteral("December 31") ? QStringLiteral("December 30") : QStringLiteral("December 31");
        writeFixture(QStringLiteral("notes/plan.md"), planText(next));
        const QString secondRoot = rootOf(launch(shippedSpec()));
        QTRY_COMPARE_WITH_TIMEOUT(status(secondRoot), TaskLifecycle::completed, 10000);
        QVERIFY2(summaryOf(secondRoot).contains(next), qPrintable(summaryOf(secondRoot)));
        QVERIFY(!summaryOf(secondRoot).contains(m_launchDate));
        QCOMPARE(evidenceOf(workerId).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("source")).toString(), QStringLiteral("modified"));
        QCOMPARE(evidenceOf(workerId).value(QStringLiteral("artifact")).toMap().value(QStringLiteral("excerpt")).toString(), QStringLiteral("not_checked"));
    }

    void observersSeeTheWholeRunButNoPrivateContent()
    {
        // The local history keeps what the runtime needs (reviewer feedback,
        // answers, titles). What an observer (the Observatory, an exported
        // report) receives is the observable projection: every category of
        // the run, and never file text, prompts, model output or secrets.
        qputenv("OPENAI_API_KEY", "sk-test-must-not-leak");
        const QVariantMap launched = launch(shippedSpec());
        const QString rootId = rootOf(launched);
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        qunsetenv("OPENAI_API_KEY");

        QSet<QString> types;
        QStringList payloads;
        for (const QVariantMap &row : m_database.prepare(QStringLiteral("SELECT DISTINCT task_id FROM agent_task_events")).all()) {
            for (const QVariant &value : AgentTasks::observableEvents(m_database, row.value(QStringLiteral("task_id")).toString())) {
                const QVariantMap event = value.toMap();
                types.insert(event.value(QStringLiteral("eventType")).toString());
                payloads.append(event.value(QStringLiteral("eventType")).toString() + QStringLiteral(": ")
                                + QString::fromUtf8(JsonValues::toJson(event.value(QStringLiteral("payload")).toMap())));
            }
        }
        const QStringList expected{
            QStringLiteral("harness.started"),         QStringLiteral("task.created"),            QStringLiteral("task.delegated"),
            QStringLiteral("task.status"),             QStringLiteral("task.turn_started"),       QStringLiteral("task.usage"),
            QStringLiteral("budget.reserved"),         QStringLiteral("tool.started"),            QStringLiteral("tool.completed"),
            QStringLiteral("task.awaiting_delegates"), QStringLiteral("task.delegates_finished"), QStringLiteral("task.result"),
            QStringLiteral("review.requested"),        QStringLiteral("review.verdict"),          QStringLiteral("review.accepted"),
        };
        for (const QString &type : expected) {
            QVERIFY2(types.contains(type), qPrintable(type));
        }
        for (const QString &payload : payloads) {
            for (const QString &secret : {m_launchDate, QStringLiteral("Everything else is on track"), QStringLiteral("sk-test-must-not-leak"),
                                          QStringLiteral("You coordinate."), QStringLiteral("You are a careful worker."), QStringLiteral("notes/plan.md")}) {
                QVERIFY2(!payload.contains(secret), qPrintable(payload));
            }
        }
        // A report carries the same observable events.
        for (const QVariant &task : HarnessRuns::report(m_database, runOf(launched)).value(QStringLiteral("tasks")).toList()) {
            const QString events = QString::fromUtf8(JsonValues::toJson(QVariantMap{{QStringLiteral("e"), task.toMap().value(QStringLiteral("events"))}}));
            QVERIFY2(!events.contains(m_launchDate) && !events.contains(QStringLiteral("\"note\"")), qPrintable(events.left(600)));
        }
        // The raw history still holds the reviewer's note for the runtime.
        QVERIFY(lastEvent(firstOf(rootId, QStringLiteral("worker")), QStringLiteral("review.accepted")).value(QStringLiteral("note")).toString().contains(m_launchDate));
        QVERIFY(payloads.join(QLatin1Char('\n')).contains(QStringLiteral("\"noteChars\"")));
    }

    void theReviewerCatchesAMisreadingAndTheWorkerFixesIt()
    {
        Team team;
        team.firstClaim = QStringLiteral("April 1") == m_launchDate ? QStringLiteral("April 2") : QStringLiteral("April 1");
        m_log->script = team.script();
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        // Two rounds of review: the first caught the wrong date.
        QCOMPARE(tasksOf(rootId, QStringLiteral("reviewer")).size(), 2);
        QCOMPARE(eventCount(workerId, QStringLiteral("review.changes_requested")), 1);
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 2);
        // The runtime flagged the misquote independently of the reviewer.
        bool flagged = false;
        for (const auto &request : m_log->requests) {
            flagged = flagged || (request->speaker == Speaker::Reviewer && request->user.contains(QStringLiteral("quoted excerpt NOT FOUND in the source")));
        }
        QVERIFY(flagged);
        // The second attempt was told why, and knew what it had already read.
        const auto retry = lastFrom(Speaker::Worker);
        QVERIFY(retry->user.contains(QStringLiteral("The source says the launch date is %1, not %2.").arg(m_launchDate, team.firstClaim)));
        QVERIFY(retry->user.contains(QStringLiteral("## Your earlier work on this task")));
        // The coordinator answers with the truth, never the misreading.
        QVERIFY(summaryOf(rootId).contains(m_launchDate));
        QVERIFY(!summaryOf(rootId).contains(team.firstClaim));
    }

    // Scenario D: a coordinator, a worker on its own branch and a reviewer
    // who checks the branch itself. The worker's first attempt claims the
    // fix works without running anything; the reviewer runs the test in
    // the worker's worktree, sees it fail and sends it back. Everything but
    // the model is real: Git, the worktree, the commands and their records.
    void theReviewerRunsTheTestsOnTheWorkersBranch()
    {
        const QString python = !QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("python3"))
                                                                                                    : QStandardPaths::findExecutable(QStringLiteral("python"));
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (python.isEmpty() || git.isEmpty()) {
            QSKIP("python3 and git are needed");
        }
        ExecutionTools::registerExecutionTools();
        TaskWorktreeTools::registerTaskWorktreeTools();
        const auto runGit = [&](const QString &directory, const QStringList &arguments) {
            QProcess process;
            process.setWorkingDirectory(directory);
            process.start(git, QStringList{QStringLiteral("-c"), QStringLiteral("user.name=Fixture"), QStringLiteral("-c"), QStringLiteral("user.email=fixture@example.invalid")} + arguments);
            process.waitForFinished(30000);
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        };
        writeFixture(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    return a - b\n"));
        writeFixture(QStringLiteral("test_calc.py"),
                     QStringLiteral("import sys\nfrom calc import add\nok = add(2, 3) == 5\nprint('1 passed' if ok else 'FAILED: add(2, 3) != 5')\nsys.exit(0 if ok else 1)\n"));
        runGit(m_libraryRoot, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        runGit(m_libraryRoot, {QStringLiteral("add"), QStringLiteral(".")});
        runGit(m_libraryRoot, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Fixture")});
        LibraryFiles::scan(m_database, m_libraryId);

        const QVariantMap test{{QStringLiteral("argv"), QVariantList{python, QStringLiteral("-B"), QStringLiteral("test_calc.py")}}, {QStringLiteral("cwd"), QString()},
                               {QStringLiteral("kind"), QStringLiteral("test")}, {QStringLiteral("timeoutSeconds"), 60}, {QStringLiteral("waitSeconds"), 30},
                               {QStringLiteral("network"), false}};
        const auto latest = [](const Request &request, const QString &tool) {
            QVariantMap found;
            for (const QVariantMap &item : request.toolResults) {
                if (item.value(QStringLiteral("tool")).toString() == tool) {
                    found = item;
                }
            }
            return found;
        };
        m_log->script = [=](const Request &request) -> std::optional<TaskModel::Outcome> {
            switch (request.speaker) {
            case Speaker::Lead: {
                if (!request.user.contains(QStringLiteral("## Results from work you delegated"))) {
                    return toolCall(QStringLiteral("d1"), TaskExecutor::delegateTool,
                                    {{QStringLiteral("to"), QStringLiteral("worker")},
                                     {QStringLiteral("title"), QStringLiteral("Fix add")},
                                     {QStringLiteral("objective"), QStringLiteral("Fix add in calc.py so that test_calc.py passes.")},
                                     {QStringLiteral("context"), QVariantList{QStringLiteral("The code is in the workspace Library, a Git checkout.")}},
                                     {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("test_calc.py passes on the work's own branch")}}});
                }
                // Answer from what Git says, not from what the worker said.
                const QString branch = firstMatch(request.user, QStringLiteral("read from Git by Archivist \\(not the delegate's words\\): (\\S+),"));
                const bool accepted = !branch.isEmpty() && !request.user.contains(QStringLiteral("Status, set by Archivist: failed"));
                return text(result(accepted ? QStringLiteral("The fix is on branch %1, reviewed.").arg(branch) : QStringLiteral("No reviewed fix came back."),
                                   criterionOf(request), accepted));
            }
            case Speaker::Worker: {
                const bool corrected = request.user.contains(QStringLiteral("## Review feedback on your previous result"));
                if (latest(request, QStringLiteral("worktree_start")).isEmpty()) {
                    return toolCall(QStringLiteral("w1"), QStringLiteral("worktree_start"), {{QStringLiteral("branch"), QString()}});
                }
                const QVariantMap read = latest(request, QStringLiteral("read_file"));
                if (read.isEmpty()) {
                    return toolCall(QStringLiteral("w2"), QStringLiteral("read_file"), {{QStringLiteral("fileId"), QStringLiteral("calc.py")}});
                }
                if (latest(request, QStringLiteral("edit_file")).isEmpty()) {
                    const QString line = firstMatch(contentOf(read), QStringLiteral("(return [^\\n]+)"));
                    // The first attempt is careless; after feedback it's right.
                    return toolCall(QStringLiteral("w3"), QStringLiteral("edit_file"),
                                    {{QStringLiteral("path"), QStringLiteral("calc.py")},
                                     {QStringLiteral("edits"), QVariantList{QVariantMap{{QStringLiteral("oldText"), line},
                                                                                       {QStringLiteral("newText"), corrected ? QStringLiteral("return a + b") : QStringLiteral("return a * b")}}}}});
                }
                if (corrected && latest(request, QStringLiteral("run_command")).isEmpty()) {
                    return toolCall(QStringLiteral("w4"), QStringLiteral("run_command"), test);
                }
                if (latest(request, QStringLiteral("git_commit")).isEmpty()) {
                    return toolCall(QStringLiteral("w5"), QStringLiteral("git_commit"), {{QStringLiteral("message"), QStringLiteral("Fix add")}, {QStringLiteral("paths"), QVariantList{}}});
                }
                // Attempt one claims success it never checked.
                return text(result(QStringLiteral("Fixed add; the tests pass."), criterionOf(request), true,
                                   {artifact(corrected ? QStringLiteral("w4") : QStringLiteral("w5"), QStringLiteral("the change"), {}, QStringLiteral("tool_call"))}));
            }
            case Speaker::Reviewer: {
                const QVariantMap ran = latest(request, QStringLiteral("run_command"));
                if (ran.isEmpty()) {
                    if (!request.toolNames.contains(QStringLiteral("run_command"))) {
                        return text(result(QStringLiteral("I can't run the tests."), reviewCriterion, false, {}, {QStringLiteral("Nothing could be checked.")}));
                    }
                    return toolCall(QStringLiteral("r1"), QStringLiteral("run_command"), test);
                }
                const QVariantMap job = ran.value(QStringLiteral("result")).toMap();
                const bool passes = job.value(QStringLiteral("status")).toString() == QStringLiteral("completed")
                    && request.user.contains(QStringLiteral("Its own branch")) && !request.user.contains(QStringLiteral("Commits: none."));
                const QStringList tail = job.value(QStringLiteral("tail")).toStringList();
                return text(result(passes ? QStringLiteral("test_calc.py passes on the branch.") : QStringLiteral("test_calc.py fails on the branch."), reviewCriterion,
                                   passes, {artifact(QStringLiteral("r1"), QStringLiteral("my own test run"), {}, QStringLiteral("tool_call"))},
                                   passes ? QVariantList{} : QVariantList{QStringLiteral("Run test_calc.py yourself: %1").arg(tail.join(QLatin1Char(' ')))}));
            }
            default:
                break;
            }
            return text(QStringLiteral("?"));
        };

        // Delegation can't widen access: the coordinator holds what it hands on.
        const QVariantMap spec = customSpec(
            QStringLiteral("fix-with-review"),
            {member(QStringLiteral("lead"), QStringLiteral("coordinator"),
                    {AgentPolicy::tasksDelegate, AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed, AgentPolicy::codeWorktree}),
             member(QStringLiteral("worker"), QStringLiteral("worker"),
                    {AgentPolicy::libraryRead, AgentPolicy::libraryProposeEdits, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed, AgentPolicy::codeWorktree}, 2),
             member(QStringLiteral("reviewer"), QStringLiteral("reviewer"), {AgentPolicy::libraryRead, AgentPolicy::codeExecute, AgentPolicy::codeUnsandboxed})},
            {connection(QStringLiteral("lead"), QStringLiteral("worker"), QStringLiteral("delegates")),
             connection(QStringLiteral("reviewer"), QStringLiteral("worker"), QStringLiteral("reviews"))}
        );
        const QString rootId = rootOf(launch(spec));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 60000);

        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        const QVariantList reviews = tasksOf(rootId, QStringLiteral("reviewer"));
        QCOMPARE(reviews.size(), 2);
        QCOMPARE(eventCount(workerId, QStringLiteral("review.changes_requested")), 1);
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 2);

        // Each reviewer saw what Git and the job records say: the first
        // attempt ran nothing, the second ran the test and it passed.
        QList<std::shared_ptr<Request>> reviewerFirst;
        for (const auto &request : m_log->requests) {
            if (request->speaker == Speaker::Reviewer && request->toolResults.isEmpty()) {
                reviewerFirst.append(request);
            }
        }
        QCOMPARE(reviewerFirst.size(), 2);
        QVERIFY2(reviewerFirst.at(0)->user.contains(QStringLiteral("Its own branch, read from Git by Archivist")), qPrintable(reviewerFirst.at(0)->user));
        QVERIFY(reviewerFirst.at(0)->user.contains(QStringLiteral("calc.py")));
        QVERIFY(!reviewerFirst.at(0)->user.contains(QStringLiteral("Commands it ran")));
        QVERIFY2(reviewerFirst.at(1)->user.contains(QStringLiteral("-> completed, exit 0")), qPrintable(reviewerFirst.at(1)->user));
        // Reviewers read and run, never write.
        for (const auto &request : reviewerFirst) {
            QVERIFY(!request->toolNames.contains(QStringLiteral("edit_file")));
            QVERIFY(!request->toolNames.contains(QStringLiteral("git_commit")));
            QVERIFY(!request->toolNames.contains(QStringLiteral("worktree_start")));
        }

        // The reviewers' own runs happened in the worker's worktree.
        const auto worktree = LibraryRepository::libraryById(m_database, load(workerId).value(QStringLiteral("worktreeLibraryId")).toString());
        QVERIFY(worktree);
        const QString worktreeRoot = QDir(worktree->value(QStringLiteral("rootPath")).toString()).canonicalPath();
        QStringList outcomes;
        for (const QVariant &review : reviews) {
            const QVariantList jobs = CommandJobs::jobs(m_database, QString(), review.toMap().value(QStringLiteral("id")).toString(), 5);
            QCOMPARE(jobs.size(), 1);
            QCOMPARE(QDir(jobs.first().toMap().value(QStringLiteral("workingDirectory")).toString()).canonicalPath(), worktreeRoot);
            outcomes.append(jobs.first().toMap().value(QStringLiteral("status")).toString());
        }
        QCOMPARE(outcomes, (QStringList{QStringLiteral("failed"), QStringLiteral("completed")}));

        // The fix is on the branch, two commits deep; the checkout is untouched.
        QFile original(m_libraryRoot + QStringLiteral("/calc.py"));
        QVERIFY(original.open(QIODevice::ReadOnly));
        QVERIFY(original.readAll().contains("a - b"));
        QCOMPARE(runGit(worktreeRoot, {QStringLiteral("rev-list"), QStringLiteral("--count"), QStringLiteral("main..HEAD")}), QStringLiteral("2"));
        const QString branch = runGit(worktreeRoot, {QStringLiteral("branch"), QStringLiteral("--show-current")});
        QVERIFY(summaryOf(rootId).contains(branch));
    }

    void aResultTheReviewerNeverAcceptsIsRejected()
    {
        Team team;
        team.firstClaim = QStringLiteral("Never 0");
        team.honestAfterFeedback = false;
        m_log->script = team.script();
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        QCOMPARE(status(workerId), TaskLifecycle::failed);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("rejected"));
        QCOMPARE(tasksOf(rootId, QStringLiteral("reviewer")).size(), 2); // maxRounds 2
        // The lead was woken, told the work was rejected, and claimed nothing.
        QVERIFY(lastFrom(Speaker::Lead)->user.contains(QStringLiteral("Status, set by Archivist: failed (rejected)")));
        // The rejected claim itself never reaches the lead, so it can't be
        // passed on as the answer (seen in a real-model run, Dec 24 2026).
        QVERIFY(lastFrom(Speaker::Lead)->user.contains(QStringLiteral("rejected in review and is withheld")));
        QVERIFY(!lastFrom(Speaker::Lead)->user.contains(team.firstClaim));
        // A lead is told review isn't a delegate's to report.
        QVERIFY((lastFrom(Speaker::Lead)->system + lastFrom(Speaker::Lead)->user).contains(QStringLiteral("never ask a delegate to report, quote or confirm a review")));
        QCOMPARE(load(rootId).value(QStringLiteral("result")).toMap().value(QStringLiteral("acceptanceMet")).toBool(), false);
    }

    // --- Composition -------------------------------------------------------

    void aThreeLevelHierarchyRunsAsDeclared()
    {
        const QVariantList delegator{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")};
        const QVariantMap spec = customSpec(
            QStringLiteral("department"),
            {member(QStringLiteral("lead"), QStringLiteral("coordinator"), delegator), member(QStringLiteral("manager"), QStringLiteral("manager"), delegator),
             member(QStringLiteral("worker"), QStringLiteral("worker"), {QStringLiteral("library.read")}),
             member(QStringLiteral("reviewer"), QStringLiteral("reviewer"), {QStringLiteral("library.read")})},
            {connection(QStringLiteral("lead"), QStringLiteral("manager"), QStringLiteral("delegates")),
             connection(QStringLiteral("manager"), QStringLiteral("worker"), QStringLiteral("delegates")),
             connection(QStringLiteral("reviewer"), QStringLiteral("worker"), QStringLiteral("reviews"))}
        );
        Team team;
        team.plan = {{QStringLiteral("manager"), QStringLiteral("notes/plan.md")}};
        m_log->script = team.script();
        const QString rootId = rootOf(launch(spec));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);

        const QString managerId = firstOf(rootId, QStringLiteral("manager"));
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        QCOMPARE(load(managerId).value(QStringLiteral("depth")).toInt(), 1);
        QCOMPARE(load(workerId).value(QStringLiteral("depth")).toInt(), 2);
        QCOMPARE(load(firstOf(rootId, QStringLiteral("reviewer"))).value(QStringLiteral("depth")).toInt(), 3);
        QVERIFY(summaryOf(rootId).contains(m_launchDate));
        // Evidence travels up by id: the lead cites the worker's artifact two
        // levels down, and it is still supported.
        QCOMPARE(evidenceOf(managerId).value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        QCOMPARE(evidenceOf(rootId).value(QStringLiteral("level")).toString(), QStringLiteral("executor_artifact"));
        // The built Agents allow exactly the depth the graph needs.
        const auto policyOf = [&](const QString &taskId) {
            return AgentTasks::pinnedAgent(m_database, taskId).value(QStringLiteral("definition")).toMap().value(QStringLiteral("policy")).toMap();
        };
        QCOMPARE(policyOf(rootId).value(QStringLiteral("maxDelegationDepth")).toInt(), 2);
        QCOMPARE(policyOf(managerId).value(QStringLiteral("maxDelegationDepth")).toInt(), 1);
        QCOMPARE(policyOf(workerId).value(QStringLiteral("maxDelegationDepth")).toInt(), 0);
    }

    void workersRunInParallelAndTheCoordinatorAggregates()
    {
        const QString other = m_launchDate == QStringLiteral("May 5") ? QStringLiteral("May 6") : QStringLiteral("May 5");
        writeFixture(QStringLiteral("notes/other.md"), planText(other));
        LibraryFiles::scan(m_database, m_libraryId);
        const QVariantList delegator{QStringLiteral("library.read"), QStringLiteral("tasks.delegate")};
        const QVariantMap spec = customSpec(
            QStringLiteral("fan-out"),
            {member(QStringLiteral("lead"), QStringLiteral("coordinator"), delegator),
             member(QStringLiteral("worker-a"), QStringLiteral("worker"), {QStringLiteral("library.read")}),
             member(QStringLiteral("worker-b"), QStringLiteral("worker"), {QStringLiteral("library.read")})},
            {connection(QStringLiteral("lead"), QStringLiteral("worker-a"), QStringLiteral("delegates")),
             connection(QStringLiteral("lead"), QStringLiteral("worker-b"), QStringLiteral("delegates"))}
        );
        Team team;
        team.plan = {{QStringLiteral("worker-a"), QStringLiteral("notes/plan.md")}, {QStringLiteral("worker-b"), QStringLiteral("notes/other.md")}};
        // Hold both workers' first requests to see them in flight together.
        auto inner = team.script();
        auto hold = std::make_shared<bool>(true);
        m_log->script = [inner, hold](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker && reads(request).isEmpty() && *hold) {
                return std::nullopt;
            }
            return inner(request);
        };
        const QString rootId = rootOf(launch(spec));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 2, 5000);
        QCOMPARE(m_runner->activeCount(), 2); // both running at once
        QCOMPARE(m_log->count(Speaker::Lead), 1); // one round delegated both
        // Release them.
        *hold = false;
        for (const auto &request : m_log->requests) {
            if (request->done) {
                std::exchange(request->done, nullptr)(*inner(*request));
            }
        }
        QTRY_COMPARE_WITH_TIMEOUT(status(rootId), TaskLifecycle::completed, 10000);
        QCOMPARE(m_log->count(Speaker::Lead), 2); // woken once, with both results
        QCOMPARE(eventCount(rootId, QStringLiteral("task.delegates_finished")), 1);
        QVERIFY(summaryOf(rootId).contains(m_launchDate));
        QVERIFY(summaryOf(rootId).contains(other));
    }

    // --- Identity -----------------------------------------------------------

    void identitiesSurviveAModelChangeAcrossRuns()
    {
        const QVariantMap first = launch(shippedSpec());
        QVariantMap spec = shippedSpec();
        spec.insert(QStringLiteral("revision"), 3);
        QVariantList members = spec.value(QStringLiteral("members")).toList();
        QVariantMap worker = members.at(1).toMap();
        worker.insert(QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("llama3.2")}, {QStringLiteral("maxOutputTokens"), 300}});
        members[1] = worker;
        spec.insert(QStringLiteral("members"), members);
        const QVariantMap second = launch(spec);

        const auto memberOf = [](const QVariantMap &launched, const QString &id) {
            for (const QVariant &entry : launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("members")).toList()) {
                if (entry.toMap().value(QStringLiteral("memberId")).toString() == id) {
                    return entry.toMap();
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
        QCOMPARE(runOf(again), runOf(keyed));
    }

    void anEditorChangeIsNeverSilentlyOverwritten()
    {
        const QVariantMap first = launch(shippedSpec());
        const QString workerAgent = HarnessRuns::runById(m_database, runOf(first))->value(QStringLiteral("members")).toList().at(1).toMap().value(QStringLiteral("agentId")).toString();
        // A person edits the worker in the Agent editor.
        AgentRepository::updateAgent(m_database, workerAgent, {{QStringLiteral("instructions"), QStringLiteral("You are a careful worker. Always answer in French.")}}, m_cachePath);
        const int versions = AgentVersions::history(m_database, workerAgent).size();

        QCOMPARE(codeFrom([&] { launch(shippedSpec()); }), QStringLiteral("PERSONALITY_DIVERGED"));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_harness_runs")).scalar().toInt(), 1);
        QVERIFY(AgentRepository::agentById(m_database, workerAgent)->value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Always answer in French.")));

        // Replacing it is explicit, keeps the identity, and the edit stays in
        // the Agent's history.
        const QVariantMap replaced = launch(shippedSpec(), {}, true);
        QCOMPARE(HarnessRuns::runById(m_database, runOf(replaced))->value(QStringLiteral("members")).toList().at(1).toMap().value(QStringLiteral("agentId")).toString(), workerAgent);
        QVERIFY(AgentVersions::history(m_database, workerAgent).size() > versions);
        bool kept = false;
        for (const QVariant &version : AgentVersions::history(m_database, workerAgent)) {
            kept = kept || JsonValues::toJsonString(version.toMap().value(QStringLiteral("definition"))).contains(QStringLiteral("Always answer in French."));
        }
        QVERIFY(kept);
        // With no further edits, the next run launches normally.
        QVERIFY(launch(shippedSpec()).value(QStringLiteral("created")).toBool());
    }

    // --- Cancellation, recovery, duplicates -------------------------------

    void cancellingTheRunStopsEveryoneMidRequest()
    {
        auto inner = Team{}.script();
        m_log->script = [inner](const Request &request) -> std::optional<TaskModel::Outcome> {
            return request.speaker == Speaker::Worker ? std::nullopt : inner(request);
        };
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));

        AgentTasks::cancel(m_database, rootId, QStringLiteral("person"));
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QTRY_VERIFY_WITH_TIMEOUT(m_log->requests.last()->aborted, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(m_runner->activeCount(), 0, 2000);

        // A late answer changes nothing.
        auto late = m_log->requests.last();
        if (late->done) {
            std::exchange(late->done, nullptr)(text(result(QStringLiteral("late"), QStringLiteral("x"), true)));
        }
        QTest::qWait(50);
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QVERIFY(load(workerId).value(QStringLiteral("result")).toMap().isEmpty());
        QCOMPARE(status(rootId), TaskLifecycle::cancelled);
        QVERIFY(lastEvent(workerId, QStringLiteral("task.status")).value(QStringLiteral("reason")).toString() == QStringLiteral("person"));
    }

    void aCrashMidWorkRecoversWithoutRepeatingTheDelegation()
    {
        auto inner = Team{}.script();
        auto hold = std::make_shared<bool>(true);
        m_log->script = [inner, hold](const Request &request) -> std::optional<TaskModel::Outcome> {
            return request.speaker == Speaker::Worker && *hold ? std::nullopt : inner(request);
        };
        const QString rootId = rootOf(launch(shippedSpec()));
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
        QCOMPARE(eventCount(firstOf(rootId, QStringLiteral("worker")), QStringLiteral("task.recovered")), 1);
        // Repeating the same delegation returns the same task.
        const QVariantMap again = HarnessRuns::delegate(m_database, load(rootId), delegation(QStringLiteral("worker"), QStringLiteral("notes/plan.md"), QStringLiteral("Find the launch date in notes/plan.md")), QStringLiteral("x"));
        QCOMPARE(again.value(QStringLiteral("created")).toBool(), false);
        QCOMPARE(again.value(QStringLiteral("taskId")).toString(), firstOf(rootId, QStringLiteral("worker")));
    }

    // --- Shutdown strategies ----------------------------------------------

    void checkpointShutdownResumesWithItsEarlierWork()
    {
        // The worker reads, then the app stops during its second request.
        auto inner = Team{}.script();
        auto hold = std::make_shared<bool>(true);
        m_log->script = [inner, hold](const Request &request) -> std::optional<TaskModel::Outcome> {
            if (request.speaker == Speaker::Worker && !reads(request).isEmpty() && *hold) {
                return std::nullopt;
            }
            return inner(request);
        };
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 2, 5000);
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        const QString artifactId = TaskExecutor::records(m_database, workerId).first().toMap().value(QStringLiteral("outputSummary")).toMap().value(QStringLiteral("artifact")).toMap().value(QStringLiteral("id")).toString();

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
        // Same attempt, and the resumed turn knew what it had already read.
        QCOMPARE(load(workerId).value(QStringLiteral("attempt")).toInt(), 1);
        bool remembered = false;
        for (const auto &request : m_log->requests) {
            remembered = remembered
                || (request->speaker == Speaker::Worker && request->user.contains(QStringLiteral("## Your earlier work on this task")) && request->user.contains(artifactId));
        }
        QVERIFY(remembered);
        QVERIFY(summaryOf(rootId).contains(m_launchDate));
    }

    void immediateShutdownCancels()
    {
        auto inner = Team{}.script();
        m_log->script = [inner](const Request &request) -> std::optional<TaskModel::Outcome> {
            return request.speaker == Speaker::Worker ? std::nullopt : inner(request);
        };
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
        m_runner->shutdown(TaskRunner::Shutdown::Immediate);
        QCOMPARE(status(workerId), TaskLifecycle::cancelled);
        QCOMPARE(load(workerId).value(QStringLiteral("statusReason")).toString(), QStringLiteral("shutdown"));
    }

    void gracefulShutdownKeepsWorkThatFinishesInTime()
    {
        // The worker's first request answers with a tool call after 30 ms:
        // the read runs and is kept, then the task is suspended.
        auto inner = Team{}.script();
        m_log->script = [inner](const Request &request) -> std::optional<TaskModel::Outcome> {
            return request.speaker == Speaker::Worker && reads(request).isEmpty() ? std::nullopt : inner(request);
        };
        const QString rootId = rootOf(launch(shippedSpec()));
        m_runner->start();
        QTRY_COMPARE_WITH_TIMEOUT(m_log->count(Speaker::Worker), 1, 5000);
        const QString workerId = firstOf(rootId, QStringLiteral("worker"));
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
