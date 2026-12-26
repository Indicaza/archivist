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

#include <QDir>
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

    // Scenario F: a repeated failure becomes a finding, then a request; a
    // person approves; the Toolsmith writes a candidate that stays inactive;
    // the Lab evaluates it against the skill it would replace; a person
    // promotes it, and only then is it the person's skill.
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
        // Not approved yet: no candidate.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("run-project-tests"), QStringLiteral("Run the project's tests."), instructions));
        ImprovementStore::decide(database, requestId, QStringLiteral("approve"));
        // A candidate can't take an existing skill's name.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("verify-solution"), QStringLiteral("Run the tests."), instructions));
        const QVariantMap withCandidate = Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("run-project-tests"),
                                                                   QStringLiteral("Run a project's own tests and name what fails. Use when asked to run or check tests."), instructions);
        QCOMPARE(withCandidate.value(QStringLiteral("status")).toString(), QStringLiteral("candidate"));
        const QString hash = withCandidate.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash")).toString();

        // Inactive: not one of the person's skills, not seen by a normal process.
        const QList<SkillPackage::Package> before = SkillRegistry::discover({});
        QVERIFY(!SkillRegistry::find(before, QStringLiteral("run-project-tests")));
        AITools::SkillsRequest offer;
        offer.config = {{QStringLiteral("mode"), QStringLiteral("auto")}};
        offer.message = QStringLiteral("Run the project's tests and tell me what fails");
        QVERIFY(!AITools::skillHooks().select(offer).allowed.contains(QStringLiteral("run-project-tests")));

        // The evaluation: an experiment the Lab accepts, run with a free engine.
        const QVariantMap experiment = Toolsmith::experimentFor(withCandidate, {});
        const QString yaml = Lab::writeYaml(experiment);
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::experimentFor(withCandidate, Toolsmith::Evaluation{.provider = QStringLiteral("openai")}));
        QString error;
        const QString runId = Lab::createRun(lab.path(), yaml, QStringLiteral("toolsmith"), Lab::Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        {
            Lab::EngineOptions options;
            options.mockLatencyScale = 0;
            Lab::Engine engine(lab.path(), runId, options);
            QSignalSpy finished(&engine, &Lab::Engine::finished);
            QVERIFY2(engine.start(&error), qPrintable(error));
            QVERIFY(finished.wait(300000));
            QCOMPARE(finished.first().first().toString(), Lab::Records::completed);
        }
        qunsetenv("ARCHIVIST_SKILL_CANDIDATES");
        const auto run = Lab::Records::readRun(lab.path(), runId);
        const auto results = Lab::Records::results(lab.path(), runId);
        QVERIFY(run && results);
        // The run kept what it evaluated, by hash.
        QCOMPARE(run->value(QStringLiteral("skillCandidates")).toList().first().toMap().value(QStringLiteral("hash")).toString(), hash);
        // The candidate variant was offered the candidate; the baseline wasn't.
        const QVariantList trials = Lab::Records::trialSummaries(lab.path(), runId);
        QVERIFY(!trials.isEmpty());
        int offered = 0;
        for (const QVariant &item : trials) {
            const QVariantMap summary = item.toMap();
            const auto trial = Lab::Records::trial(lab.path(), runId, summary.value(QStringLiteral("trialId")).toString());
            QVERIFY(trial);
            const QString sent = JsonValues::toJsonString(trial->value(QStringLiteral("requests")));
            const bool listed = sent.contains(QStringLiteral("run-project-tests"));
            QCOMPARE(listed, summary.value(QStringLiteral("variantId")).toString() == QStringLiteral("candidate"));
            offered += listed ? 1 : 0;
        }
        QVERIFY(offered > 0);

        // A changed candidate needs evaluating again.
        QVariantMap staleRun = *run;
        staleRun.insert(QStringLiteral("skillCandidates"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("run-project-tests")}, {QStringLiteral("hash"), QStringLiteral("0")}}});
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::recordEvaluation(database, requestId, *results, staleRun));
        // Promotion needs an evaluation first.
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, requestId));
        const QVariantMap evaluated = Toolsmith::recordEvaluation(database, requestId, *results, *run);
        QCOMPARE(evaluated.value(QStringLiteral("status")).toString(), QStringLiteral("evaluated"));
        QVERIFY(!evaluated.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("verdict")).toString().isEmpty());
        QVERIFY(evaluated.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("mandatoryGatesPassed")).toBool());

        // A person promotes it: now it is their skill, and the finding is resolved.
        const QVariantMap promoted = Toolsmith::promote(database, requestId);
        QCOMPARE(promoted.value(QStringLiteral("status")).toString(), QStringLiteral("promoted"));
        const QList<SkillPackage::Package> after = SkillRegistry::discover({});
        const SkillPackage::Package *skill = SkillRegistry::find(after, QStringLiteral("run-project-tests"));
        QVERIFY(skill);
        QCOMPARE(skill->source, SkillPackage::user);
        QCOMPARE(ImprovementStore::finding(database, finding.value(QStringLiteral("id")).toString())->value(QStringLiteral("status")).toString(), QStringLiteral("resolved"));
    }

    // Improving a built-in skill never rewrites it in place: promotion
    // exports the candidate for a pull request.
    void anImprovedBuiltInSkillIsExportedForReview()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString requestId = ImprovementStore::fileRequest(database, {{QStringLiteral("kind"), QStringLiteral("improve-skill")},
                                                                          {QStringLiteral("subject"), QStringLiteral("review-diff")},
                                                                          {QStringLiteral("title"), QStringLiteral("Shorter review checklist")},
                                                                          {QStringLiteral("outcome"), QStringLiteral("Reviews that fit a small model.")},
                                                                          {QStringLiteral("limitation"), QStringLiteral("The checklist is long.")}})
                                      .value(QStringLiteral("request")).toMap().value(QStringLiteral("id")).toString();
        ImprovementStore::decide(database, requestId, QStringLiteral("approve"));
        QTemporaryDir lab;
        const QVariantMap request = Toolsmith::proposeSkill(database, lab.path(), requestId, QStringLiteral("review-diff-v2"),
                                                            QStringLiteral("Review a diff from the patch and the test evidence."),
                                                            QStringLiteral("1. git_diff.\n2. Run the tests.\n3. List risks with file and line."));
        // The baseline keeps the skill it would replace.
        const QVariantMap experiment = Toolsmith::experimentFor(request, {});
        QCOMPARE(experiment.value(QStringLiteral("baseline")).toMap().value(QStringLiteral("tools")).toMap().value(QStringLiteral("skills")).toMap().value(QStringLiteral("assigned")).toList(),
                 QVariantList{QStringLiteral("review-diff")});
        ImprovementStore::recordEvaluation(database, requestId, {{QStringLiteral("candidateHash"), request.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("hash"))},
                                                                {QStringLiteral("verdict"), QStringLiteral("better")}, {QStringLiteral("mandatoryGatesPassed"), true}});
        QVERIFY_THROWS_EXCEPTION(CoreError, Toolsmith::promote(database, requestId)); // needs a folder
        QTemporaryDir out;
        const QVariantMap promoted = Toolsmith::promote(database, requestId, out.path());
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
