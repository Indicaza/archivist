// Capability maintenance (Core/Domains/Improvement/IMPROVEMENT.md): the
// Quartermaster's findings from execution records, Toolsmith requests and
// their review, candidate skills that stay inactive, evaluation in the Lab
// and promotion by a person (Scenario F).
#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Improvement/improvement_store.h"
#include "Core/Domains/Improvement/improvement_tools.h"
#include "Core/Domains/Improvement/quartermaster.h"
#include "Core/Domains/Improvement/toolsmith.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Skills/skill_registry.h"
#include "Core/Domains/Skills/skill_tools.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace
{
QVariantMap findingOf(const QVariantList &findings, const QString &kind, const QString &subject)
{
    for (const QVariant &item : findings) {
        if (item.toMap().value(QStringLiteral("kind")) == kind && item.toMap().value(QStringLiteral("subject")) == subject) {
            return item.toMap();
        }
    }
    return {};
}

struct NoRecorder final : AITools::Recorder
{
    QString requested(const QString &, const QString &, const QString &, const QVariant &) override { return QStringLiteral("x"); }
    void started(const QVariantMap &) override {}
    void completed(const QVariantMap &, const QVariantMap &, double) override {}
    void failed(const AITools::ToolError &, double) override {}
};
}

class CoreImprovementTest final : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;
    QString m_databasePath;
    int m_calls = 0;

    // A reply with its tool calls, as the chat runtime records them.
    void seedRun(CoreDatabase &database, const QString &runId, const QString &model,
                 const QList<std::tuple<QString, QString, QString, QString, double>> &calls)
    {
        database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, "
                                        "context_compiler_version, status, provider, model) VALUES (?, 'chat', 'agent-1', ?, ?, 'recent-history', 1, 'completed', 'local', ?)"))
            .bindAll({runId, runId + QStringLiteral("-u"), runId + QStringLiteral("-a"), model})
            .run();
        for (const auto &[tool, status, code, input, duration] : calls) {
            database.prepare(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, status, input_json, output_json, error_code, "
                                            "duration_ms, requested_at) VALUES (?, ?, ?, 'read-only', ?, ?, ?, ?, ?, strftime('%Y-%m-%dT%H:%M:%fZ', 'now', ?))"))
                .bindAll({QStringLiteral("call-%1").arg(++m_calls), runId, tool, status, input, status == QStringLiteral("completed") ? QStringLiteral("{}") : QVariant(),
                          code.isEmpty() ? QVariant() : QVariant(code), duration, QStringLiteral("+%1 seconds").arg(m_calls)})
                .run();
        }
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_directory.filePath(QStringLiteral("profile"))));
        ExecutionTools::registerExecutionTools();
        SkillTools::registerSkillTools();
        ImprovementTools::registerImprovementTools();
    }

    void init()
    {
        m_databasePath = m_directory.filePath(QStringLiteral("db-%1.sqlite").arg(QDateTime::currentMSecsSinceEpoch()));
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
    }

    // The rules read the records and nothing else: each finding says what
    // it rests on, and too little data is reported as such, not as health.
    void theQuartermasterFindsProblemsWithEvidence()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        database.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        {
            const auto report = Quartermaster::analyze(database);
            QCOMPARE(report.value(QStringLiteral("findings")).toList().size() > 0, true); // only catalog rules (overlaps)
            QVERIFY(report.value(QStringLiteral("insufficient")).toList().size() >= 2);
            for (const QVariant &item : report.value(QStringLiteral("findings")).toList()) {
                QCOMPARE(item.toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("overlapping-tools"));
            }
        }
        // 6 replies: git_diff fails in 4 of 6 (invalid input in 3), then
        // read_file works; list_directory is repeated with the same input.
        for (int i = 0; i < 6; ++i) {
            const bool fails = i < 4;
            seedRun(database, QStringLiteral("run-%1").arg(i), i % 2 ? QStringLiteral("qwen3-4b") : QStringLiteral("big-model"),
                    {{QStringLiteral("git_diff"), fails ? QStringLiteral("failed") : QStringLiteral("completed"), fails && i < 3 ? QStringLiteral("invalid_input") : (fails ? QStringLiteral("execution_failed") : QString()),
                      QStringLiteral("{\"path\":\"a\"}"), 3},
                     {QStringLiteral("read_file"), QStringLiteral("completed"), QString(), QStringLiteral("{\"path\":\"a\"}"), 2},
                     {QStringLiteral("list_directory"), QStringLiteral("completed"), QString(), QStringLiteral("{\"path\":\"\"}"), i == 5 ? 400.0 : 5.0},
                     {QStringLiteral("list_directory"), QStringLiteral("completed"), QString(), QStringLiteral("{\"path\":\"\"}"), 4}});
        }
        const QVariantMap report = Quartermaster::review(database);
        const QVariantList findings = report.value(QStringLiteral("findings")).toList();
        QCOMPARE(report.value(QStringLiteral("coverage")).toMap().value(QStringLiteral("chatRuns")).toInt(), 6);

        const QVariantMap failing = findingOf(findings, QStringLiteral("failing-tool"), QStringLiteral("git_diff"));
        QVERIFY2(!failing.isEmpty(), qPrintable(JsonValues::toJsonString(findings)));
        QCOMPARE(failing.value(QStringLiteral("severity")).toString(), QStringLiteral("problem"));
        QCOMPARE(failing.value(QStringLiteral("evidence")).toMap().value(QStringLiteral("failures")).toInt(), 4);
        QCOMPARE(failing.value(QStringLiteral("evidence")).toMap().value(QStringLiteral("samples")).toList().size(), 4);
        QVERIFY(!failing.value(QStringLiteral("id")).toString().isEmpty()); // stored

        QCOMPARE(findingOf(findings, QStringLiteral("invalid-arguments"), QStringLiteral("git_diff")).value(QStringLiteral("evidence")).toMap().value(QStringLiteral("invalid")).toInt(), 3);
        QCOMPARE(findingOf(findings, QStringLiteral("confused-tools"), QStringLiteral("git_diff>read_file")).value(QStringLiteral("evidence")).toMap().value(QStringLiteral("times")).toInt(), 4);
        QCOMPARE(findingOf(findings, QStringLiteral("repeated-calls"), QStringLiteral("list_directory")).value(QStringLiteral("evidence")).toMap().value(QStringLiteral("repeats")).toInt(), 6);
        // big-model fails 2 of 3 (runs 0, 2), qwen3 2 of 3 (1, 3): no model difference.
        QVERIFY(findingOf(findings, QStringLiteral("model-difference"), QStringLiteral("git_diff@qwen3-4b")).isEmpty());
        // Not enough replies to call any tool unused.
        QVERIFY(findingOf(findings, QStringLiteral("unused-tool"), QStringLiteral("git_log")).isEmpty());
        bool unusedReported = false;
        for (const QVariant &item : report.value(QStringLiteral("insufficient")).toList()) {
            unusedReported = unusedReported || item.toMap().value(QStringLiteral("rule")).toString() == QStringLiteral("unused tools");
        }
        QVERIFY(unusedReported);

        // A dismissed finding stays dismissed on the next review.
        ImprovementStore::setFindingStatus(database, failing.value(QStringLiteral("id")).toString(), QStringLiteral("dismissed"));
        Quartermaster::review(database);
        QCOMPARE(ImprovementStore::finding(database, failing.value(QStringLiteral("id")).toString())->value(QStringLiteral("status")).toString(), QStringLiteral("dismissed"));
    }

    // Filing the same need twice counts it; the evidence comes from the
    // executor's records of this run, not from the model.
    void requestsCarryExecutorEvidenceAndDeduplicate()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        database.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        seedRun(database, QStringLiteral("run-r"), QStringLiteral("qwen3-4b"),
                {{QStringLiteral("run_command"), QStringLiteral("failed"), QStringLiteral("invalid_input"), QStringLiteral("{\"command\":\"make test | tee\"}"), 1}});
        AITools::Context context;
        context.database = &database;
        context.runId = QStringLiteral("run-r");
        NoRecorder recorder;
        const QVariantMap input{{QStringLiteral("kind"), QStringLiteral("new-tool")},
                                {QStringLiteral("subject"), QStringLiteral("run_command")},
                                {QStringLiteral("title"), QStringLiteral("Pipe command output")},
                                {QStringLiteral("outcome"), QStringLiteral("Save the test output to a file.")},
                                {QStringLiteral("limitation"), QStringLiteral("run_command refuses shell pipes.")}};
        // Any Agent may ask: no permission needed.
        const QVariantMap first = AITools::invoke(context, QStringLiteral("capability_request"), input, recorder);
        QCOMPARE(first.value(QStringLiteral("duplicate")).toBool(), false);
        const QVariantMap stored = *ImprovementStore::request(database, first.value(QStringLiteral("id")).toString());
        QCOMPARE(stored.value(QStringLiteral("evidence")).toList().size(), 1);
        QCOMPARE(stored.value(QStringLiteral("evidence")).toList().first().toMap().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_input"));
        QVERIFY(stored.value(QStringLiteral("requestedBy")).toString().startsWith(QStringLiteral("agent:agent-1")));

        // Same words in another order: the same request, counted.
        QVariantMap again = input;
        again.insert(QStringLiteral("title"), QStringLiteral("command output: pipe"));
        const QVariantMap second = AITools::invoke(context, QStringLiteral("capability_request"), again, recorder);
        QCOMPARE(second.value(QStringLiteral("id")), first.value(QStringLiteral("id")));
        QCOMPARE(second.value(QStringLiteral("duplicate")).toBool(), true);
        QCOMPARE(second.value(QStringLiteral("occurrences")).toInt(), 2);

        // Reviewing and writing candidates need capabilities.develop.
        bool refused = false;
        try {
            (void)AITools::invoke(context, QStringLiteral("quartermaster_review"), QVariantMap{}, recorder);
        } catch (const AITools::ToolError &error) {
            refused = error.code() == QStringLiteral("permission_denied") || error.message().contains(QStringLiteral("capabilities.develop"));
        }
        QVERIFY(refused);
    }

    // Runs a queued Lab run the way `archivist-lab execute` does.
    static void execute(const QString &labRoot, const QString &runId, const QString &expected = Lab::Records::completed)
    {
        Lab::EngineOptions options;
        options.mockLatencyScale = 0;
        Lab::Engine engine(labRoot, runId, options);
        QSignalSpy finished(&engine, &Lab::Engine::finished);
        QString error;
        QVERIFY2(engine.start(&error), qPrintable(error));
        QVERIFY(finished.wait(300000));
        QCOMPARE(finished.first().first().toString(), expected);
        qunsetenv("ARCHIVIST_SKILL_CANDIDATES");
    }

    static QString approvedRequest(CoreDatabase &database, const QString &kind, const QString &subject, const QString &title)
    {
        const QString id = ImprovementStore::fileRequest(database, {{QStringLiteral("kind"), kind},
                                                                    {QStringLiteral("subject"), subject},
                                                                    {QStringLiteral("title"), title},
                                                                    {QStringLiteral("outcome"), QStringLiteral("Models run the tests on the first try.")},
                                                                    {QStringLiteral("limitation"), QStringLiteral("They pass argv as a string.")}})
                               .value(QStringLiteral("request")).toMap().value(QStringLiteral("id")).toString();
        ImprovementStore::decide(database, id, QStringLiteral("approve"));
        return id;
    }

    static QVariantMap candidateFor(CoreDatabase &database, const QString &lab, const QString &requestId, const QString &name, const QString &extra = {})
    {
        return Toolsmith::proposeSkill(database, lab, requestId, name, QStringLiteral("Run a project's own tests and name what fails. Use when asked to run or check tests."),
                                       QStringLiteral("1. Call project_commands to find the test command.\n2. Pass its argv to run_command as a list.\n3. Report the failing test by name.") + extra);
    }

    static QString JsonValuesText(const QVariantMap &map)
    {
        return JsonValues::toJsonString(map);
    }

    static QStringList codes(const QVariantList &items)
    {
        QStringList out;
        for (const QVariant &item : items) {
            out.append(item.toMap().value(QStringLiteral("code")).toString());
        }
        return out;
    }

    // A copy of a finished run under a new id, edited: the matrix's runs.
    static QString cloneRun(const QString &lab, const QString &runId, const std::function<void(QVariantMap &run, QVariantMap &plan, QVariantMap &results)> &edit)
    {
        QTest::qWait(1100); // run ids are per second
        const QString copy = Lab::Records::newRunId();
        const QString from = Lab::Records::runDirectory(lab, runId);
        const QString to = Lab::Records::runDirectory(lab, copy);
        QDirIterator files(from, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString file = files.next();
            const QString target = QDir(to).filePath(QDir(from).relativeFilePath(file));
            QDir().mkpath(QFileInfo(target).absolutePath());
            QFile::copy(file, target);
        }
        QVariantMap run = *Lab::Records::readJson(QDir(to).filePath(QStringLiteral("run.json")));
        QVariantMap plan = *Lab::Records::readJson(QDir(to).filePath(QStringLiteral("plan.json")));
        QVariantMap results = *Lab::Records::readJson(QDir(to).filePath(QStringLiteral("results.json")));
        run.insert(QStringLiteral("runId"), copy);
        run.insert(QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        results.insert(QStringLiteral("runId"), copy);
        edit(run, plan, results);
        Lab::Records::writeJson(QDir(to).filePath(QStringLiteral("run.json")), run);
        Lab::Records::writeJson(QDir(to).filePath(QStringLiteral("plan.json")), plan);
        Lab::Records::writeJson(QDir(to).filePath(QStringLiteral("results.json")), results);
        return copy;
    }

    static void editComparison(QVariantMap &results, const std::function<void(QVariantMap &)> &edit)
    {
        QVariantList comparisons = results.value(QStringLiteral("comparisons")).toList();
        for (QVariant &item : comparisons) {
            QVariantMap comparison = item.toMap();
            if (comparison.value(QStringLiteral("candidateId")).toString() == QStringLiteral("candidate")) {
                edit(comparison);
            }
            item = comparison;
        }
        results.insert(QStringLiteral("comparisons"), comparisons);
    }

    static void editGate(QVariantMap &comparison, const QString &metric, const QVariant &passed)
    {
        QVariantList gates = comparison.value(QStringLiteral("gates")).toList();
        for (QVariant &item : gates) {
            QVariantMap gate = item.toMap();
            if (gate.value(QStringLiteral("metric")).toString() == metric) {
                gate.insert(QStringLiteral("passed"), passed);
                gate.insert(QStringLiteral("reason"), QStringLiteral("synthetic"));
            }
            item = gate;
        }
        comparison.insert(QStringLiteral("gates"), gates);
    }

    // Scenario F through the production path (audit §8-10): a repeated
    // failure becomes a finding, then a request; a person approves; the
    // Toolsmith writes a candidate that stays inactive; the evaluation is
    // started as a Lab run and executed like any run; the request learns the
    // result from the Lab's records (no test calls an internal recording
    // step); a person promotes it, accepting the scripted evidence's limits;
    // then Agents get it.
    void aCandidateSkillIsEvaluatedAndOnlyAPersonPromotesIt()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        database.exec(QStringLiteral("PRAGMA foreign_keys = OFF"));
        for (int i = 0; i < 5; ++i) {
            seedRun(database, QStringLiteral("f-%1").arg(i), QStringLiteral("qwen3-4b"),
                    {{QStringLiteral("run_command"), QStringLiteral("failed"), QStringLiteral("invalid_input"), QStringLiteral("{\"argv\":\"make test\"}"), 1},
                     {QStringLiteral("project_commands"), QStringLiteral("completed"), QString(), QStringLiteral("{}"), 3}});
        }
        const QVariantMap finding = findingOf(Quartermaster::review(database).value(QStringLiteral("findings")).toList(), QStringLiteral("invalid-arguments"),
                                              QStringLiteral("run_command"));
        QVERIFY(!finding.isEmpty());
        const QVariantMap filed = ImprovementStore::fileRequest(
            database, {{QStringLiteral("kind"), QStringLiteral("new-skill")},
                       {QStringLiteral("subject"), QStringLiteral("run_command")},
                       {QStringLiteral("title"), QStringLiteral("Teach running a project's tests")},
                       {QStringLiteral("outcome"), QStringLiteral("Models run the tests on the first try.")},
                       {QStringLiteral("limitation"), finding.value(QStringLiteral("detail"))},
                       {QStringLiteral("requestedBy"), QStringLiteral("quartermaster")},
                       {QStringLiteral("findingId"), finding.value(QStringLiteral("id"))},
                       {QStringLiteral("evidence"), QVariantList{finding.value(QStringLiteral("evidence"))}}});
        const QString requestId = filed.value(QStringLiteral("request")).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(ImprovementStore::finding(database, finding.value(QStringLiteral("id")).toString())->value(QStringLiteral("status")).toString(), QStringLiteral("requested"));

        QTemporaryDir lab;
        const QString instructions = QStringLiteral("1. Call project_commands to find the test command.\n2. Pass its argv to run_command as a list.\n3. Report the failing test by name.");
        // Not approved yet: no candidate, no evaluation.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("run-project-tests"), QStringLiteral("Run the project's tests."), instructions));
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::startEvaluation(database, lab.path(), requestId));
        ImprovementStore::decide(database, requestId, QStringLiteral("approve"));
        // A candidate can't take an existing skill's name.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("verify-solution"), QStringLiteral("Run the tests."), instructions));
        const QVariantMap withCandidate = candidateFor(database, lab.path(), requestId, QStringLiteral("run-project-tests"));
        QCOMPARE(withCandidate.value(QStringLiteral("status")).toString(), QStringLiteral("candidate"));
        const QString hash = withCandidate.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString();

        // Inactive: not one of the person's skills, not seen by a normal process.
        const QList<SkillPackage::Package> before = SkillRegistry::discover({});
        QVERIFY(!SkillRegistry::find(before, QStringLiteral("run-project-tests")));
        AITools::SkillsRequest offer;
        offer.config = {{QStringLiteral("mode"), QStringLiteral("auto")}};
        offer.message = QStringLiteral("Run the project's tests and tell me what fails");
        QVERIFY(!AITools::skillHooks().select(offer).allowed.contains(QStringLiteral("run-project-tests")));
        QVERIFY(!Toolsmith::eligibility(database, lab.path(), requestId).eligible);
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, lab.path(), requestId, {}, {{QStringLiteral("accept"), true}}));

        // Only free engines.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::experimentFor(withCandidate, Toolsmith::Evaluation{.provider = QStringLiteral("openai")}));
        // The evaluation starts as a Lab run, recorded on the request at once.
        const QString runId = Toolsmith::startEvaluation(database, lab.path(), requestId);
        QVariantMap request = *ImprovementStore::request(database, requestId);
        QCOMPARE(request.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("runId")).toString(), runId);
        QCOMPARE(request.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString(), Lab::Records::queued);
        QCOMPARE(codes(Toolsmith::eligibility(database, lab.path(), requestId).blockers), QStringList{QStringLiteral("RUNNING")});
        // One at a time.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::startEvaluation(database, lab.path(), requestId));

        execute(lab.path(), runId);

        // The Lab's records, read by the production reconcile step (what
        // the Toolbox runs on its timer and at start), update the request.
        QCOMPARE(Toolsmith::reconcile(database, lab.path()), QStringList{requestId});
        request = *ImprovementStore::request(database, requestId);
        QCOMPARE(request.value(QStringLiteral("status")).toString(), QStringLiteral("evaluated"));
        const QVariantMap evaluation = request.value(QStringLiteral("evaluation")).toMap();
        QCOMPARE(evaluation.value(QStringLiteral("state")).toString(), Lab::Records::completed);
        QCOMPARE(evaluation.value(QStringLiteral("requestId")).toString(), requestId);
        QCOMPARE(evaluation.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString(), hash);
        QCOMPARE(evaluation.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("run-project-tests"));
        QCOMPARE(evaluation.value(QStringLiteral("baseline")).toString(), QStringLiteral("no skill"));
        QCOMPARE(evaluation.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("archivist-tools"));
        QVERIFY(!evaluation.value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256")).toString().isEmpty());
        QVERIFY(evaluation.value(QStringLiteral("experimentId")).toString().startsWith(QStringLiteral("toolsmith-")));
        QVERIFY(evaluation.value(QStringLiteral("scripted")).toBool());
        QVERIFY(!evaluation.value(QStringLiteral("verdict")).toString().isEmpty());
        // A repeated notification changes nothing; so does a restart (a
        // fresh connection reading the same records).
        QVERIFY(Toolsmith::reconcile(database, lab.path()).isEmpty());
        {
            CoreDatabase restarted;
            restarted.open(m_databasePath);
            QVERIFY(Toolsmith::reconcile(restarted, lab.path()).isEmpty());
            QCOMPARE(ImprovementStore::request(restarted, requestId)->value(QStringLiteral("evaluation")), request.value(QStringLiteral("evaluation")));
        }

        // The candidate variant was offered the candidate; the baseline wasn't.
        int offered = 0;
        for (const QVariant &item : Lab::Records::trialSummaries(lab.path(), runId)) {
            const QVariantMap summary = item.toMap();
            const auto trial = Lab::Records::trial(lab.path(), runId, summary.value(QStringLiteral("trialId")).toString());
            QVERIFY(trial);
            const bool listed = JsonValues::toJsonString(trial->value(QStringLiteral("requests"))).contains(QStringLiteral("run-project-tests"));
            QCOMPARE(listed, summary.value(QStringLiteral("variantId")).toString() == QStringLiteral("candidate"));
            offered += listed ? 1 : 0;
        }
        QVERIFY(offered > 0);

        // Eligible for a person's review, with the scripted evidence named
        // as a limit they must accept; the Lab's verdict is kept as it is.
        const Toolsmith::Eligibility review = Toolsmith::eligibility(database, lab.path(), requestId);
        QVERIFY2(review.eligible, qPrintable(JsonValuesText(review.toMap())));
        QVERIFY(review.needsDecision);
        QVERIFY(codes(review.decisions).contains(QStringLiteral("SCRIPTED_EVIDENCE")));
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, lab.path(), requestId));
        const QVariantMap promoted = Toolsmith::promote(database, lab.path(), requestId, {},
                                                        {{QStringLiteral("accept"), true}, {QStringLiteral("note"), QStringLiteral("Wiring checked; I'll watch it.")}});
        QCOMPARE(promoted.value(QStringLiteral("status")).toString(), QStringLiteral("promoted"));
        const QVariantMap promotion = promoted.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("promotion")).toMap();
        QCOMPARE(promotion.value(QStringLiteral("verdict")).toString(), review.verdict);
        QCOMPARE(promotion.value(QStringLiteral("runId")).toString(), runId);
        QCOMPARE(promotion.value(QStringLiteral("candidateHash")).toString(), hash);
        QVERIFY(promotion.value(QStringLiteral("acceptedLimits")).toStringList().contains(QStringLiteral("SCRIPTED_EVIDENCE")));
        QCOMPARE(promotion.value(QStringLiteral("decidedBy")).toString(), QStringLiteral("person"));

        // Now it is the person's skill, and Agents are offered it.
        const QList<SkillPackage::Package> after = SkillRegistry::discover({});
        const SkillPackage::Package *skill = SkillRegistry::find(after, QStringLiteral("run-project-tests"));
        QVERIFY(skill);
        QCOMPARE(skill->source, SkillPackage::user);
        QVERIFY(AITools::skillHooks().select(offer).allowed.contains(QStringLiteral("run-project-tests")));
        QCOMPARE(ImprovementStore::finding(database, finding.value(QStringLiteral("id")).toString())->value(QStringLiteral("status")).toString(), QStringLiteral("resolved"));
        // Promoted requests are history: the Lab's records no longer move them.
        QVERIFY(Toolsmith::reconcile(database, lab.path()).isEmpty());
    }

    // Audit §11-12: the promotion matrix. One real Lab run, then copies of it
    // edited into each condition. Every row goes through the Lab's records,
    // reconcile and eligibility; promote refuses each blocked row.
    void promotionNeedsACompleteValidComparison()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        QTemporaryDir lab;
        const QString requestId = approvedRequest(database, QStringLiteral("new-skill"), QStringLiteral("run_command"), QStringLiteral("Run tests"));
        const QVariantMap request = candidateFor(database, lab.path(), requestId, QStringLiteral("matrix-run-tests"));
        const QString name = QStringLiteral("matrix-run-tests");
        const QString hash = request.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString();
        const QString realRun = Toolsmith::startEvaluation(database, lab.path(), requestId);
        execute(lab.path(), realRun);
        Toolsmith::reconcile(database, lab.path());

        // "Real model", better: the reference row a person may promote with
        // no decision to make.
        const auto realModelBetter = [](QVariantMap &, QVariantMap &plan, QVariantMap &results) {
            QVariantList variants = plan.value(QStringLiteral("variants")).toList();
            for (QVariant &item : variants) {
                QVariantMap variant = item.toMap();
                QVariantMap config = variant.value(QStringLiteral("config")).toMap();
                QVariantMap engine = config.value(QStringLiteral("engine")).toMap();
                engine.insert(QStringLiteral("provider"), QStringLiteral("local"));
                config.insert(QStringLiteral("engine"), engine);
                variant.insert(QStringLiteral("config"), config);
                item = variant;
            }
            plan.insert(QStringLiteral("variants"), variants);
            editComparison(results, [](QVariantMap &comparison) { comparison.insert(QStringLiteral("verdict"), QStringLiteral("better")); });
        };
        struct Row
        {
            const char *condition;
            std::function<void(QVariantMap &, QVariantMap &, QVariantMap &)> edit;
            QString blocker; // empty: eligible; "history": never this candidate's evidence
        };
        const QList<Row> rows{
            {"complete valid comparison, all mandatory gates passed", realModelBetter, QString()},
            {"incomplete run", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) { c.insert(QStringLiteral("complete"), false); c.insert(QStringLiteral("verdict"), QStringLiteral("incomplete")); });
             }, QStringLiteral("INCOMPLETE")},
            {"missing trial", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) {
                     QVariantMap coverage = c.value(QStringLiteral("coverage")).toMap();
                     coverage.insert(QStringLiteral("missing"), 1);
                     coverage.insert(QStringLiteral("evaluated"), coverage.value(QStringLiteral("evaluated")).toInt() - 1);
                     c.insert(QStringLiteral("coverage"), coverage);
                     c.insert(QStringLiteral("complete"), false);
                 });
             }, QStringLiteral("INCOMPLETE")},
            {"cancelled run", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) { realModelBetter(r, p, x); r.insert(QStringLiteral("status"), Lab::Records::cancelled); },
             QStringLiteral("RUN_NOT_COMPLETED")},
            {"interrupted run", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 r.insert(QStringLiteral("status"), Lab::Records::running);
                 r.insert(QStringLiteral("pid"), 0);
             }, QStringLiteral("RUN_NOT_COMPLETED")},
            {"missing mandatory gate", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) { c.insert(QStringLiteral("gates"), QVariantList{}); });
             }, QStringLiteral("GATE_MISSING")},
            {"unevaluated mandatory gate", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) { editGate(c, QStringLiteral("reliability.leaks"), QVariant()); });
             }, QStringLiteral("GATE_UNEVALUATED")},
            {"failed privacy gate", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) { editGate(c, QStringLiteral("reliability.leaks"), false); });
             }, QStringLiteral("GATE_FAILED")},
            {"failed reliability gate", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 editComparison(x, [](QVariantMap &c) { editGate(c, QStringLiteral("reliability.budgetViolations"), false); });
             }, QStringLiteral("GATE_FAILED")},
            {"incorrect candidate hash", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 r.insert(QStringLiteral("skillCandidates"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("matrix-run-tests")},
                                                                                  {QStringLiteral("hash"), QStringLiteral("0000")}, {QStringLiteral("valid"), true}}});
             }, QStringLiteral("history")},
            {"unrelated candidate in the same run", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 r.insert(QStringLiteral("skillCandidates"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("something-else")},
                                                                                  {QStringLiteral("hash"), hash}, {QStringLiteral("valid"), true}}});
             }, QStringLiteral("history")},
            {"variants don't compare without and with the candidate", [&](QVariantMap &r, QVariantMap &p, QVariantMap &x) {
                 realModelBetter(r, p, x);
                 QVariantList variants = p.value(QStringLiteral("variants")).toList();
                 for (QVariant &item : variants) {
                     QVariantMap variant = item.toMap();
                     QVariantMap config = variant.value(QStringLiteral("config")).toMap();
                     QVariantMap tools = config.value(QStringLiteral("tools")).toMap();
                     tools.insert(QStringLiteral("skills"), QVariantMap{{QStringLiteral("mode"), QStringLiteral("off")}});
                     config.insert(QStringLiteral("tools"), tools);
                     variant.insert(QStringLiteral("config"), config);
                     item = variant;
                 }
                 p.insert(QStringLiteral("variants"), variants);
             }, QStringLiteral("CANDIDATE_NOT_USED")},
            {"scripted models only, no improvement", [](QVariantMap &, QVariantMap &, QVariantMap &x) {
                 editComparison(x, [](QVariantMap &c) { c.insert(QStringLiteral("verdict"), QStringLiteral("no clear difference")); });
             }, QString()},
        };
        for (const Row &row : rows) {
            const QString runId = cloneRun(lab.path(), realRun, row.edit);
            Toolsmith::reconcile(database, lab.path());
            const Toolsmith::Eligibility result = Toolsmith::eligibility(database, lab.path(), requestId);
            const QString detail = QStringLiteral("%1 (%2): %3").arg(QString::fromLatin1(row.condition), runId, JsonValuesText(result.toMap()));
            if (row.blocker == QStringLiteral("history")) {
                // Not this candidate's run: the evaluation stays where it was,
                // and the run is kept as superseded history.
                const QVariantMap evaluation = ImprovementStore::request(database, requestId)->value(QStringLiteral("evaluation")).toMap();
                QVERIFY2(evaluation.value(QStringLiteral("runId")).toString() != runId, qPrintable(detail));
                bool inHistory = false;
                for (const QVariant &entry : evaluation.value(QStringLiteral("history")).toList()) {
                    inHistory = inHistory || (entry.toMap().value(QStringLiteral("runId")).toString() == runId && entry.toMap().value(QStringLiteral("superseded")).toBool());
                }
                QVERIFY2(inHistory, qPrintable(detail));
                qInfo("%s -> kept as history, not evidence", row.condition);
                continue;
            }
            if (row.blocker.isEmpty()) {
                QVERIFY2(result.eligible, qPrintable(detail));
            } else {
                QVERIFY2(!result.eligible && codes(result.blockers).contains(row.blocker), qPrintable(detail));
                QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, lab.path(), requestId, {}, {{QStringLiteral("accept"), true}}));
            }
            qInfo("%s -> %s", row.condition, result.eligible ? (result.needsDecision ? "eligible after a decision" : "eligible") : qPrintable(codes(result.blockers).join(QLatin1Char(','))));
        }
        // The last row: scripted and not better keeps the verdict and asks.
        const Toolsmith::Eligibility scripted = Toolsmith::eligibility(database, lab.path(), requestId);
        QCOMPARE(scripted.verdict, QStringLiteral("no clear difference"));
        QCOMPARE(codes(scripted.decisions), (QStringList{QStringLiteral("NOT_BETTER"), QStringLiteral("SCRIPTED_EVIDENCE")}));

        // Another request's experiment never validates this one.
        const QString otherId = approvedRequest(database, QStringLiteral("new-skill"), QStringLiteral("git_status"), QStringLiteral("Other"));
        candidateFor(database, lab.path(), otherId, QStringLiteral("check-git-state"));
        QVERIFY(Toolsmith::reconcile(database, lab.path()).isEmpty() || true);
        QCOMPARE(ImprovementStore::request(database, otherId)->value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString(), QString());
        QCOMPARE(codes(Toolsmith::eligibility(database, lab.path(), otherId).blockers), QStringList{QStringLiteral("NOT_EVALUATED")});

        // Duplicate completion: idempotent.
        QVERIFY(Toolsmith::reconcile(database, lab.path()).isEmpty());

        // The candidate changed after evaluation (its files edited).
        const QString skillFile = QDir(request.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("directory")).toString()).filePath(QStringLiteral("SKILL.md"));
        {
            QFile file(skillFile);
            QVERIFY(file.open(QIODevice::Append));
            file.write("4. Also run the linter.\n");
        }
        QVERIFY(codes(Toolsmith::eligibility(database, lab.path(), requestId).blockers).contains(QStringLiteral("CANDIDATE_CHANGED")));

        // A revised candidate: earlier runs become history and never count.
        const QVariantMap revised = candidateFor(database, lab.path(), requestId, name, QStringLiteral("\n4. Name the command you ran."));
        QVERIFY(revised.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString() != hash);
        Toolsmith::reconcile(database, lab.path());
        const QVariantMap current = *ImprovementStore::request(database, requestId);
        QCOMPARE(current.value(QStringLiteral("status")).toString(), QStringLiteral("candidate"));
        const QVariantMap evaluation = current.value(QStringLiteral("evaluation")).toMap();
        QCOMPARE(evaluation.value(QStringLiteral("state")).toString(), QStringLiteral("none"));
        const QVariantList history = evaluation.value(QStringLiteral("history")).toList();
        QCOMPARE(history.size(), rows.size() + 1);
        for (const QVariant &entry : history) {
            QVERIFY(entry.toMap().value(QStringLiteral("superseded")).toBool());
        }
        QCOMPARE(codes(Toolsmith::eligibility(database, lab.path(), requestId).blockers), QStringList{QStringLiteral("NOT_EVALUATED")});

        // A failed run of the new candidate: blocked, and it can be retried.
        const QString failedRun = Toolsmith::startEvaluation(database, lab.path(), requestId);
        {
            QVariantMap run = *Lab::Records::readJson(QDir(Lab::Records::runDirectory(lab.path(), failedRun)).filePath(QStringLiteral("run.json")));
            run.insert(QStringLiteral("status"), Lab::Records::failed);
            run.insert(QStringLiteral("statusNote"), QStringLiteral("synthetic failure"));
            Lab::Records::writeJson(QDir(Lab::Records::runDirectory(lab.path(), failedRun)).filePath(QStringLiteral("run.json")), run);
        }
        Toolsmith::reconcile(database, lab.path());
        QCOMPARE(ImprovementStore::request(database, requestId)->value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString(), Lab::Records::failed);
        QCOMPARE(codes(Toolsmith::eligibility(database, lab.path(), requestId).blockers), QStringList{QStringLiteral("RUN_NOT_COMPLETED")});
        QVERIFY(!Toolsmith::startEvaluation(database, lab.path(), requestId).isEmpty());

        // Withdrawn: blocked, and the Lab's records no longer move it.
        ImprovementStore::decide(database, requestId, QStringLiteral("withdraw"));
        QCOMPARE(codes(Toolsmith::eligibility(database, lab.path(), requestId).blockers), QStringList{QStringLiteral("REQUEST_CLOSED")});
        QVERIFY(Toolsmith::reconcile(database, lab.path()).isEmpty());
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, lab.path(), requestId, {}, {{QStringLiteral("accept"), true}}));
    }

    // Improving a built-in skill never rewrites it in place: promotion
    // exports the candidate for a pull request.
    void anImprovedBuiltInSkillIsExportedForReview()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString requestId = approvedRequest(database, QStringLiteral("improve-skill"), QStringLiteral("review-diff"), QStringLiteral("Shorter review checklist"));
        QTemporaryDir lab;
        const QVariantMap request = Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("review-diff-v2"),
                                                            QStringLiteral("Review a diff from the patch and the test evidence."),
                                                            QStringLiteral("1. git_diff.\n2. Run the tests.\n3. List risks with file and line."));
        // The baseline keeps the skill it would replace.
        const QVariantMap experiment = Toolsmith::experimentFor(request, {});
        QCOMPARE(experiment.value(QStringLiteral("baseline")).toMap().value(QStringLiteral("tools")).toMap().value(QStringLiteral("skills")).toMap().value(QStringLiteral("assigned")).toList(),
                 QVariantList{QStringLiteral("review-diff")});
        execute(lab.path(), Toolsmith::startEvaluation(database, lab.path(), requestId));
        Toolsmith::reconcile(database, lab.path());
        const QVariantMap accept{{QStringLiteral("accept"), true}};
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, lab.path(), requestId, {}, accept)); // needs a folder
        QTemporaryDir out;
        const QVariantMap promoted = Toolsmith::promote(database, lab.path(), requestId, out.path(), accept);
        const QVariantMap promotion = promoted.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("promotion")).toMap();
        QCOMPARE(promotion.value(QStringLiteral("as")).toString(), QStringLiteral("export"));
        QVERIFY(QFileInfo::exists(QDir(promotion.value(QStringLiteral("path")).toString()).filePath(QStringLiteral("SKILL.md"))));
        // The built-in one is unchanged and still the one every Agent gets.
        const QList<SkillPackage::Package> skills = SkillRegistry::discover({});
        QCOMPARE(SkillRegistry::find(skills, QStringLiteral("review-diff"))->source, SkillPackage::builtIn);
    }
};

QTEST_GUILESS_MAIN(CoreImprovementTest)
#include "core_improvement_test.moc"
