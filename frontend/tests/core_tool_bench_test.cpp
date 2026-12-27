// Tool performance and presentation benchmark (docs/sprints/agent-dexterity.md,
// "Baseline"). Measures, through the production code paths:
//
//   executor   every Library tool through AITools::execute on a synthetic
//              Library (cold first call, then warm p50/p95)
//   turns      what a chat reply offers the model for typical messages:
//              tools, tool-definition bytes, instruction bytes, request
//              bytes, rounds allowed, and Archivist's own time per round
//              against an instant scripted provider (no inference)
//
// The numbers go to stdout as one JSON object (TOOL_BENCH {...}) and, with
// ARCHIVIST_TOOL_BENCH_OUT set, to that file. Budgets are generous: they
// catch regressions of an order of magnitude, not noise.
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_run_repository.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_draft_tool.h"
#include "Core/Domains/Orchestration/task_tools.h"
#include "Core/Support/secret_store.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "support/fake_openai.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace CoreValues;

namespace
{
QJsonObject event(const QString &type, QJsonObject fields = {})
{
    fields.insert(QStringLiteral("type"), type);
    return fields;
}

QByteArray toolCall(const QString &responseId, const QString &name, const QString &arguments)
{
    return FakeOpenAI::sse({
        event(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
        event(QStringLiteral("response.output_item.done"), {{QStringLiteral("item"), QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function_call")},
            {QStringLiteral("call_id"), QStringLiteral("call_") + responseId},
            {QStringLiteral("name"), name},
            {QStringLiteral("arguments"), arguments},
        }}}),
        event(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
    });
}

QByteArray text(const QString &responseId, const QString &value)
{
    return FakeOpenAI::sse({
        event(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
        event(QStringLiteral("response.output_text.delta"), {{QStringLiteral("delta"), value}}),
        event(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
    });
}

double percentile(QList<double> values, double p)
{
    if (values.isEmpty()) {
        return -1;
    }
    std::sort(values.begin(), values.end());
    const double rank = p * (values.size() - 1);
    const qsizetype low = static_cast<qsizetype>(rank);
    const qsizetype high = std::min(low + 1, values.size() - 1);
    return std::round((values.at(low) + (values.at(high) - values.at(low)) * (rank - low)) * 1000.0) / 1000.0;
}

QJsonObject stats(const QList<double> &samples, double cold)
{
    return {
        {QStringLiteral("coldMs"), cold},
        {QStringLiteral("p50Ms"), percentile(samples, 0.5)},
        {QStringLiteral("p95Ms"), percentile(samples, 0.95)},
        {QStringLiteral("samples"), samples.size()},
    };
}
}

class CoreToolBenchTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    QString m_libraryId;
    QString m_root;
    QJsonObject m_report;

    void writeFile(const QString &relativePath, const QByteArray &content)
    {
        const QString path = QDir(m_root).filePath(relativePath);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    // A small codebase: 40 folders of 10 source files each (or
    // ARCHIVIST_TOOL_BENCH_FILES / 10 folders), one config file holding the
    // answer to the benchmark's question.
    int folders() const
    {
        const int files = qEnvironmentVariableIntValue("ARCHIVIST_TOOL_BENCH_FILES");
        return files >= 10 ? files / 10 : 40;
    }

    void buildLibrary()
    {
        for (int folder = 0; folder < folders(); ++folder) {
            for (int index = 0; index < 10; ++index) {
                QByteArray body;
                for (int line = 0; line < 120; ++line) {
                    body += QStringLiteral("int module%1_function%2_line%3(int value) { return value * %3 + %2; }\n")
                                .arg(folder).arg(index).arg(line).toUtf8();
                }
                writeFile(QStringLiteral("src/module%1/file%2.cpp").arg(folder).arg(index), body);
            }
        }
        writeFile(QStringLiteral("config/network.yaml"), "network:\n  retryLimit: 3\n  timeoutSeconds: 30\n");
        writeFile(QStringLiteral("README.md"), "# Bench\n\nThe network retry limit lives in config/network.yaml.\n");
    }

    AITools::Context context(CoreDatabase &database, const QString &runId)
    {
        AITools::Context value;
        value.database = &database;
        value.runId = runId;
        value.libraryId = m_libraryId;
        value.cancelled = [] { return false; };
        value.grantedPermissions = AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList();
        return value;
    }

    struct TurnMeasure
    {
        QJsonObject json;
        QList<QJsonObject> requests;
    };

    TurnMeasure turn(const QString &chatId, const QString &message, const QList<QByteArray> &responses)
    {
        FakeOpenAI openai;
        openai.responses = responses;
        qputenv("OPENAI_API_KEY", "bench-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        [&]() { QVERIFY(runtime.start(m_databasePath)); }();
        QStringList events;
        connect(&runtime, &AIRuntime::runEvent, this, [&events](const QVariantMap &value) {
            events.append(value.value(QStringLiteral("eventType")).toString());
        });
        QElapsedTimer timer;
        timer.start();
        bool started = false;
        runtime.startChatRun(chatId, message, this, [&](const CoreResult &result) { started = result.ok; });
        [&]() {
            QTRY_VERIFY_WITH_TIMEOUT(events.contains(QStringLiteral("run.completed")) || events.contains(QStringLiteral("run.failed")), 20000);
        }();
        const qint64 totalMs = timer.elapsed();
        qunsetenv("OPENAI_BASE_URL");
        qunsetenv("OPENAI_API_KEY");

        TurnMeasure measure;
        measure.requests = openai.requests;
        const QJsonObject first = openai.requests.value(0);
        const QJsonArray tools = first.value(QStringLiteral("tools")).toArray();
        QJsonArray names;
        for (const QJsonValue &tool : tools) {
            names.append(tool.toObject().value(QStringLiteral("name")));
        }
        QJsonArray roundGaps;
        for (qsizetype index = 1; index < openai.requestAtMs.size(); ++index) {
            roundGaps.append(openai.requestAtMs.at(index) - openai.requestAtMs.at(index - 1));
        }
        const qint64 toolBytes = QJsonDocument(tools).toJson(QJsonDocument::Compact).size();
        const qint64 instructionBytes = first.value(QStringLiteral("instructions")).toString().toUtf8().size();
        const qint64 requestBytes = QJsonDocument(first).toJson(QJsonDocument::Compact).size();
        measure.json = {
            {QStringLiteral("message"), message},
            {QStringLiteral("completed"), events.contains(QStringLiteral("run.completed"))},
            {QStringLiteral("tools"), names},
            {QStringLiteral("toolCount"), tools.size()},
            {QStringLiteral("toolDefinitionBytes"), toolBytes},
            {QStringLiteral("toolDefinitionTokensEstimate"), toolBytes / 4},
            {QStringLiteral("instructionBytes"), instructionBytes},
            {QStringLiteral("firstRequestBytes"), requestBytes},
            {QStringLiteral("requests"), openai.requests.size()},
            {QStringLiteral("firstRequestAtMs"), openai.requestAtMs.value(0, -1)},
            {QStringLiteral("roundGapsMs"), roundGaps},
            {QStringLiteral("totalMs"), totalMs},
            {QStringLiteral("parallelToolCalls"), first.value(QStringLiteral("parallel_tool_calls"))},
        };
        return measure;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-tool-bench-test"));
        QCOMPARE(SecretStore::locationName(), QStringLiteral("test profile settings"));
        TaskTools::registerTaskTools();
        AgentDraftTool::registerAgentDraftTool();
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(QStringLiteral("library"));
        QDir().mkpath(m_root);
        buildLibrary();
        m_databasePath = m_directory.filePath(QStringLiteral("bench.db"));
        QFile::remove(ModelCatalogCache::cachePathForDatabase(m_databasePath));
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
        m_libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), m_root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        QElapsedTimer scan;
        scan.start();
        LibraryFiles::scan(database, m_libraryId);
        m_report.insert(QStringLiteral("library"), QJsonObject{
            {QStringLiteral("files"), folders() * 10 + 2},
            {QStringLiteral("scanMs"), scan.elapsed()},
        });
    }

    void cleanupTestCase()
    {
        const QByteArray json = QJsonDocument(m_report).toJson(QJsonDocument::Compact);
        std::printf("TOOL_BENCH %s\n", json.constData());
        const QString out = qEnvironmentVariable("ARCHIVIST_TOOL_BENCH_OUT");
        if (!out.isEmpty()) {
            QFile file(out);
            if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                file.write(QJsonDocument(m_report).toJson(QJsonDocument::Indented));
            }
        }
    }

    // Each Library tool through the executor (parse, permission, run,
    // record, events). Cold is the first call on a freshly opened database.
    void executorLatency()
    {
        const QList<QPair<QString, QVariantMap>> calls{
            {QStringLiteral("list_directory"), {{QStringLiteral("path"), QStringLiteral("src")}, {QStringLiteral("limit"), 100}}},
            {QStringLiteral("search_filenames"), {{QStringLiteral("query"), QStringLiteral("network")}, {QStringLiteral("limit"), 25}}},
            {QStringLiteral("search_library"), {{QStringLiteral("query"), QStringLiteral("retry limit")}, {QStringLiteral("limit"), 8}}},
            {QStringLiteral("read_file"), {{QStringLiteral("fileId"), QStringLiteral("src/module3/file4.cpp")}}},
            {QStringLiteral("read_file_range"), {{QStringLiteral("fileId"), QStringLiteral("src/module3/file4.cpp")}, {QStringLiteral("startLine"), 10}, {QStringLiteral("endLine"), 40}}},
            {QStringLiteral("read_file_ranges"), {{QStringLiteral("ranges"), QVariantList{
                QVariantMap{{QStringLiteral("fileId"), QStringLiteral("src/module3/file4.cpp")}, {QStringLiteral("startLine"), 1}, {QStringLiteral("endLine"), 20}},
                QVariantMap{{QStringLiteral("fileId"), QStringLiteral("config/network.yaml")}, {QStringLiteral("startLine"), 1}, {QStringLiteral("endLine"), 3}},
            }}}},
        };
        QJsonObject results;
        for (const auto &[tool, input] : calls) {
            CoreDatabase database;
            database.open(m_databasePath);
            const QString chatId = ChatRepository::createChat(database, {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
            const auto message = [&](const QString &role, const QString &status) {
                return ChatRepository::createMessage(database, chatId, {{QStringLiteral("role"), role}, {QStringLiteral("content"), QStringLiteral("x")}, {QStringLiteral("status"), status}})
                    .value(QStringLiteral("id")).toString();
            };
            const QString userId = message(QStringLiteral("user"), QStringLiteral("complete"));
            const QString assistantId = message(QStringLiteral("assistant"), QStringLiteral("streaming"));
            const QString runId = AIRunRepository::createRun(database, {
                {QStringLiteral("chatId"), chatId},
                {QStringLiteral("libraryId"), m_libraryId},
                {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
                {QStringLiteral("userMessageId"), userId},
                {QStringLiteral("assistantMessageId"), assistantId},
                {QStringLiteral("contextCompiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("recent-history")}, {QStringLiteral("version"), 1}}},
                {QStringLiteral("provider"), QStringLiteral("openai")},
                {QStringLiteral("model"), QStringLiteral("gpt-5-mini")},
            }).value(QStringLiteral("id")).toString();
            QList<double> samples;
            double cold = -1;
            qint64 outputBytes = 0;
            for (int sample = 0; sample < 41; ++sample) {
                QElapsedTimer timer;
                timer.start();
                const QVariantMap execution = AITools::execute(context(database, runId), tool, input);
                const double ms = timer.nsecsElapsed() / 1e6;
                QCOMPARE(execution.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
                if (sample == 0) {
                    cold = std::round(ms * 1000) / 1000;
                    outputBytes = JsonValues::toJson(execution.value(QStringLiteral("output"))).size();
                } else {
                    samples.append(ms);
                }
            }
            QJsonObject entry = stats(samples, cold);
            entry.insert(QStringLiteral("outputBytes"), outputBytes);
            results.insert(tool, entry);
            // In the report before the check, so a failure shows the numbers
            // (Windows ctest hides QtTest's own message).
            m_report.insert(QStringLiteral("executor"), results);
            // An order of magnitude over what this sprint measured.
            const double p95 = percentile(samples, 0.95);
            QVERIFY2(p95 < 500, qPrintable(QStringLiteral("%1 p95 %2 ms").arg(tool).arg(p95)));
            AIRunRepository::completeRun(database, runId, QStringLiteral("done"), {});
        }
    }

    // What typical messages are offered, and Archivist's time per round
    // against an instant provider.
    void chatTurns()
    {
        QJsonArray turns;
        const auto newChat = [&]() {
            CoreDatabase database;
            database.open(m_databasePath);
            return ChatRepository::createChat(database, {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
        };
        const QString range = QStringLiteral(R"({"fileId":"config/network.yaml","startLine":1,"endLine":3})");

        // Retrieval finds the answer: the model answers in one round.
        turns.append(turn(newChat(), QStringLiteral("Where is the network retry limit configured?"),
                          {text(QStringLiteral("r1"), QStringLiteral("In config/network.yaml (retryLimit: 3)."))}).json);
        // A structural question retrieval can't answer: the model explores.
        turns.append(turn(newChat(), QStringLiteral("Which folders under src have the most files?"),
                          {toolCall(QStringLiteral("r1"), QStringLiteral("list_directory"), QStringLiteral(R"({"path":"src","limit":100})")),
                           toolCall(QStringLiteral("r2"), QStringLiteral("list_directory"), QStringLiteral(R"({"path":"src/module1","limit":100})")),
                           toolCall(QStringLiteral("r3"), QStringLiteral("read_file_range"), range),
                           text(QStringLiteral("r4"), QStringLiteral("Every module folder has ten files."))}).json);
        // Repeated tool calls: how many rounds the runtime allows.
        {
            QList<QByteArray> many;
            for (int index = 0; index < 12; ++index) {
                many.append(toolCall(QStringLiteral("m%1").arg(index), QStringLiteral("read_file_range"), range));
            }
            many.append(text(QStringLiteral("mx"), QStringLiteral("Done.")));
            turns.append(turn(newChat(), QStringLiteral("Read config/network.yaml and the files that use it, then summarise."), many).json);
        }
        // An edit request: proposals offered.
        turns.append(turn(newChat(), QStringLiteral("Change the retry limit in config/network.yaml to 5."),
                          {toolCall(QStringLiteral("e1"), QStringLiteral("read_file_range"), range),
                           text(QStringLiteral("e2"), QStringLiteral("I couldn't propose the change."))}).json);
        // Workspace request.
        turns.append(turn(newChat(), QStringLiteral("Open a terminal beside the editor."),
                          {text(QStringLiteral("w1"), QStringLiteral("Done."))}).json);
        // Small talk.
        turns.append(turn(newChat(), QStringLiteral("Thanks, that's all for now."),
                          {text(QStringLiteral("s1"), QStringLiteral("You're welcome."))}).json);
        m_report.insert(QStringLiteral("turns"), turns);

        // The registry as a whole: what every tool would cost if offered.
        AITools::Availability everything;
        everything.mutationProposals = true;
        everything.workspace = true;
        everything.help = true;
        everything.tasks = true;
        everything.agentDrafts = true;
        everything.studio = true;
        everything.lab = true;
        const QVariantList all = AITools::providerTools(everything);
        QJsonArray perTool;
        qint64 total = 0;
        for (const QVariant &tool : all) {
            const qint64 bytes = JsonValues::toJson(tool).size();
            total += bytes;
            perTool.append(QJsonObject{{QStringLiteral("tool"), tool.toMap().value(QStringLiteral("name")).toString()}, {QStringLiteral("bytes"), bytes}});
        }
        m_report.insert(QStringLiteral("catalog"), QJsonObject{
            {QStringLiteral("tools"), all.size()},
            {QStringLiteral("registered"), AITools::toolIds().size()},
            {QStringLiteral("definitionBytes"), total},
            {QStringLiteral("perTool"), perTool},
        });
    }
};

QTEST_GUILESS_MAIN(CoreToolBenchTest)
#include "core_tool_bench_test.moc"
