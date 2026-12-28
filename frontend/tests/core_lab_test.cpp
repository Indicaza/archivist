// The Intelligence Lab (frontend/src/Core/Domains/Lab, LAB.md): definition
// validation, reproducible plans and provenance, isolated fixtures, limits
// enforced by the gateway, cancellation and resume, evaluators, scope
// isolation, verdicts, human ratings and parity between the app's
// in-process path and the archivist-lab CLI.

#include "Core/Database/core_database.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_fixtures.h"
#include "Core/Domains/Lab/lab_formation.h"
#include "Core/Domains/Lab/lab_engine.h"
#include "Core/Domains/Lab/lab_evaluators.h"
#include "Core/Domains/Lab/lab_gateway.h"
#include "Core/Domains/Lab/lab_metrics.h"
#include "Core/Domains/Lab/lab_perf.h"
#include "Core/Domains/Lab/lab_longitudinal.h"
#include "Core/Domains/Lab/lab_timeline.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Lab/lab_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/Agents/agent_policy.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QHostAddress>
#include <functional>
#include <memory>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <vector>

using namespace Lab;

namespace
{
QString definition(const QString &extra = {}, const QString &cases = QStringLiteral("[sw-error-code, sw-billing-phone, wb-capital]"), int repetitions = 1)
{
    return QStringLiteral(R"(schema: archivist.experiment
schemaVersion: 1
id: lab-test
title: Lab test
hypothesis: Without an evidence budget the agent can't answer library questions.
dataset:
  id: archivist-bench
  version: 1
  split: all
  cases: %1
repetitions: %2
seed: 11
baseline:
  label: defaults
candidates:
  - id: no-evidence
    label: No evidence
    changes:
      context.config.libraryEvidenceTokens: 0
limits:
  maxRequests: 400
  maxConcurrent: 2
  maxSpendUsd: 0
%3)")
        .arg(cases)
        .arg(repetitions)
        .arg(extra);
}

// A provider that accepts requests and never answers: what a hung or
// unreachable model server looks like from the gateway.
class HungProvider : public QTcpServer
{
public:
    HungProvider()
    {
        listen(QHostAddress::LocalHost, 0);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                    socket->readAll();
                    ++requests;
                });
            }
        });
    }
    [[nodiscard]] QString url() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(serverPort()); }
    int requests = 0;
};

// A local server that answers every chat request in a stream that
// never reports usage, as some local servers do.
class SilentUsageProvider : public QTcpServer
{
public:
    SilentUsageProvider()
    {
        listen(QHostAddress::LocalHost, 0);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer]() {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0) {
                        return;
                    }
                    qsizetype length = 0;
                    for (const QByteArray &line : buffer->left(end).split('\n')) {
                        if (line.toLower().startsWith("content-length:")) {
                            length = line.mid(15).trimmed().toLongLong();
                        }
                    }
                    if (buffer->size() < end + 4 + length) {
                        return;
                    }
                    buffer->clear();
                    ++requests;
                    const auto event = [](const QJsonObject &object) {
                        return "data: " + QJsonDocument(object).toJson(QJsonDocument::Compact) + "\n\n";
                    };
                    // Chat completions, as Archivist speaks to local servers.
                    const QJsonObject delta{{QStringLiteral("model"), QStringLiteral("quiet-model-q4_k_m.gguf")}, {QStringLiteral("system_fingerprint"), QStringLiteral("b4567")}, {QStringLiteral("choices"), QJsonArray{QJsonObject{{QStringLiteral("delta"), QJsonObject{{QStringLiteral("content"), QStringLiteral("I don't know.")}}}}}}};
                    const QJsonObject stop{{QStringLiteral("choices"), QJsonArray{QJsonObject{{QStringLiteral("delta"), QJsonObject{}}, {QStringLiteral("finish_reason"), QStringLiteral("stop")}}}}};
                    const QByteArray body = event(delta) + event(stop) + "data: [DONE]\n\n";
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    [[nodiscard]] QString url() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(serverPort()); }
    int requests = 0;
};

// A local (chat completions) judge that answers every request with scores,
// or, while `hang` is set, accepts requests and never answers.
class ChatJudge : public QTcpServer
{
public:
    ChatJudge()
    {
        listen(QHostAddress::LocalHost, 0);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer]() {
                    *buffer += socket->readAll();
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0) {
                        return;
                    }
                    const QByteArray head = buffer->left(end);
                    qsizetype length = 0;
                    for (const QByteArray &line : head.split('\n')) {
                        if (line.toLower().startsWith("content-length:")) {
                            length = line.mid(15).trimmed().toLongLong();
                        }
                    }
                    if (buffer->size() < end + 4 + length) {
                        return;
                    }
                    ++requests;
                    seen << QString::fromUtf8(head.left(head.indexOf(' ', 5))) + QLatin1Char(' ')
                            + (QJsonDocument::fromJson(buffer->mid(end + 4, length)).object().contains(QStringLiteral("messages")) ? QStringLiteral("messages") : QStringLiteral("input"));
                    buffer->clear();
                    if (hang) {
                        return;
                    }
                    const QJsonObject verdict{{QStringLiteral("winner"), QStringLiteral("A")}, {QStringLiteral("reason"), QStringLiteral("r")},
                                              {QStringLiteral("scores"), QJsonObject{{QStringLiteral("relevance"), 4}, {QStringLiteral("groundedness"), 4}, {QStringLiteral("completeness"), 4}, {QStringLiteral("clarity"), 4}}}};
                    const QJsonObject message{{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QString::fromUtf8(QJsonDocument(verdict).toJson(QJsonDocument::Compact))}};
                    const QByteArray reply = QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{QJsonObject{{QStringLiteral("message"), message}}}},
                                                                       {QStringLiteral("usage"), QJsonObject{{QStringLiteral("prompt_tokens"), 10}, {QStringLiteral("completion_tokens"), 5}}}})
                                                 .toJson(QJsonDocument::Compact);
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(reply.size()) + "\r\nConnection: close\r\n\r\n" + reply);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    [[nodiscard]] AIProvider::OpenAIConfig config() const
    {
        AIProvider::OpenAIConfig local;
        local.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(serverPort()));
        local.chatCompletions = true;
        return local;
    }
    bool hang = false;
    int requests = 0;
    QStringList seen;
};

QStringList codes(const QVariantList &issues)
{
    QStringList out;
    for (const QVariant &issue : issues) {
        out.append(issue.toMap().value(QStringLiteral("code")).toString());
    }
    return out;
}

// Runs a run folder to its end (or until `stopAfter` trials, by cancelling).
QString execute(const QString &root, const QString &runId, int stopAfter = -1, double latency = 0)
{
    EngineOptions options;
    options.mockLatencyScale = latency;
    Engine engine(root, runId, options);
    QSignalSpy finished(&engine, &Engine::finished);
    QObject::connect(&engine, &Engine::progress, &engine, [&](const QVariantMap &run) {
        if (stopAfter >= 0 && run.value(QStringLiteral("progress")).toMap().value(QStringLiteral("done")).toInt() >= stopAfter) {
            Records::requestCancel(root, runId);
        }
    });
    QString error;
    if (!engine.start(&error)) {
        return QStringLiteral("start failed: ") + error;
    }
    if (finished.isEmpty() && !finished.wait(120000)) {
        return QStringLiteral("timed out");
    }
    return finished.first().first().toString();
}

QVariantMap trialById(const QVariantList &trials, const QString &variantId, const QString &caseId)
{
    for (const QVariant &item : trials) {
        const QVariantMap trial = item.toMap();
        if (trial.value(QStringLiteral("variantId")).toString() == variantId && trial.value(QStringLiteral("caseId")).toString() == caseId) {
            return trial;
        }
    }
    return {};
}
} // namespace

class CoreLabTest final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(m_root.isValid());
        QVERIFY2(!findDataset(m_root.path(), QStringLiteral("archivist-bench")).isEmpty(), "The repository's lab/datasets/archivist-bench must be found.");
    }

    // ---- validation --------------------------------------------------------

    void everyRepositoryDatasetLoads()
    {
        // Loading validates a dataset (and its timeline) without running a
        // case, so the confirmation set stays unread until it is used.
        const QDir datasets(QFileInfo(findDataset(m_root.path(), QStringLiteral("archivist-bench"))).absolutePath());
        int loaded = 0;
        for (const QString &name : datasets.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (!QFileInfo::exists(datasets.filePath(name + QStringLiteral("/dataset.yaml")))) {
                continue;
            }
            QString error;
            QVERIFY2(loadDataset(datasets.filePath(name), &error).has_value(), qPrintable(name + QStringLiteral(": ") + error));
            ++loaded;
        }
        QVERIFY(loaded >= 3);
    }

    void validDefinitionPlans()
    {
        const PlanResult planned = plan(definition(), m_root.path());
        QVERIFY2(planned.ok, QJsonDocument::fromVariant(planned.validation).toJson().constData());
        QCOMPARE(planned.plan.value(QStringLiteral("variants")).toList().size(), 2);
        QCOMPARE(planned.plan.value(QStringLiteral("cases")).toList().size(), 3);
        QCOMPARE(planned.plan.value(QStringLiteral("trials")).toList().size(), 6);
        QVERIFY(planned.plan.value(QStringLiteral("estimate")).toMap().value(QStringLiteral("worstCaseSpendUsd")).toDouble() == 0);
    }

    void invalidDefinitionsExplainThemselves()
    {
        // An unknown dimension, an out-of-range value, an unknown case.
        QString text = definition().replace(QStringLiteral("context.config.libraryEvidenceTokens: 0"), QStringLiteral("context.config.noSuchKnob: 3"));
        PlanResult planned = plan(text, m_root.path());
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("UNKNOWN_DIMENSION")));

        text = definition().replace(QStringLiteral("repetitions: 1"), QStringLiteral("repetitions: 900"));
        planned = plan(text, m_root.path());
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("RANGE")));

        planned = plan(definition({}, QStringLiteral("[not-a-case]")), m_root.path());
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("UNKNOWN_CASE")));

        // Every error names where it is.
        for (const QVariant &issue : planned.validation.value(QStringLiteral("errors")).toList()) {
            QVERIFY(!issue.toMap().value(QStringLiteral("path")).toString().isEmpty());
        }
    }

    // A factorial's size is checked before it is built: 10^8 combinations
    // are refused at once, not expanded.
    // ---- merge blockers: budget and deadlines ----------------------------------

    // A resumed run counts the tokens its earlier attempt spent on embeddings,
    // not only on the model, against its token limit.
    void resumeCountsEarlierEmbeddingTokens()
    {
        const QString text = definition({}, QStringLiteral("[sw-error-code]")).replace(QStringLiteral("maxSpendUsd: 0"), QStringLiteral("maxSpendUsd: 0\n  maxTokens: 100000"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        // An earlier attempt embedded 99,500 tokens' worth and then stopped.
        QVariantMap run = *Records::readRun(m_root.path(), runId);
        run.insert(QStringLiteral("usage"), QVariantMap{{QStringLiteral("embeddingRequests"), 40}, {QStringLiteral("embeddingTokens"), 99500}});
        QVERIFY(Records::writeJson(QDir(Records::runDirectory(m_root.path(), runId)).filePath(QStringLiteral("run.json")), run));
        execute(m_root.path(), runId);
        const QVariantMap after = *Records::readRun(m_root.path(), runId);
        QCOMPARE(after.value(QStringLiteral("status")).toString(), Records::stopped);
        QVERIFY2(after.value(QStringLiteral("stopReason")).toString().contains(QStringLiteral("token limit")), qPrintable(after.value(QStringLiteral("stopReason")).toString()));
        const QVariantMap usage = after.value(QStringLiteral("usage")).toMap();
        QCOMPARE(usage.value(QStringLiteral("embeddingTokens")).toLongLong() >= 99500, true);
        QVERIFY(usage.value(QStringLiteral("inputTokens")).toLongLong() + usage.value(QStringLiteral("outputTokens")).toLongLong()
                    + usage.value(QStringLiteral("embeddingTokens")).toLongLong() <= 100000);
    }

    // Many requests at once against a spending limit: no more is admitted
    // than the limit can pay for at the worst case, every request reaches the
    // provider with an explicit output cap, and what is spent is the
    // provider's reported usage, confirmed, not the estimate.
    void concurrentRequestsStayWithinASpendingLimit()
    {
        QTcpServer upstreamServer;
        QVERIFY(upstreamServer.listen(QHostAddress::LocalHost, 0));
        QList<QJsonObject> received;
        connect(&upstreamServer, &QTcpServer::newConnection, &upstreamServer, [&]() {
            QTcpSocket *socket = upstreamServer.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&received, socket]() {
                const QByteArray all = socket->property("buffer").toByteArray() + socket->readAll();
                socket->setProperty("buffer", all);
                const int split = all.indexOf("\r\n\r\n");
                if (split < 0 || socket->property("answered").toBool() || all.size() - split - 4 < all.mid(all.indexOf("Content-Length: ") + 16).split('\r').first().toInt()) {
                    return;
                }
                socket->setProperty("answered", true);
                received.append(QJsonDocument::fromJson(all.mid(split + 4)).object());
                QTimer::singleShot(150, socket, [socket]() {
                    const QByteArray body = R"({"output_text": "Blue.", "output": [], "usage": {"input_tokens": 50, "output_tokens": 10}})";
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            });
        });
        Gateway gateway;
        QVERIFY(gateway.start());
        Limits limits;
        limits.maxConcurrent = 10;
        limits.maxSpendMicros = 40'000; // $0.04
        gateway.setLimits(limits);
        AIProvider::OpenAIConfig upstream;
        upstream.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(upstreamServer.serverPort()));
        upstream.apiKey = QStringLiteral("sk-test");
        gateway.setUpstream(QStringLiteral("openai"), upstream);
        // $1 / $4 per million: a request with no output cap may write 4096
        // tokens, so its worst case is about $0.0165 and only two fit.
        gateway.setPriceLookup([](const QString &, const QString &) { return std::optional<std::pair<qint64, qint64>>(std::pair<qint64, qint64>{1'000'000, 4'000'000}); });
        qint64 highest = 0;
        connect(&gateway, &Gateway::usageChanged, this, [&]() {
            const Usage usage = gateway.usage();
            highest = std::max(highest, usage.spentMicros + usage.reservedMicros);
        });
        int finished = 0;
        int refused = 0;
        for (int index = 0; index < 6; ++index) {
            gateway.judge(QStringLiteral("j%1").arg(index), QStringLiteral("forward/openai"),
                          QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("input"), QStringLiteral("Rate answer %1.").arg(index)}},
                          this, [&](const QString &, const QString &failure) {
                              ++finished;
                              refused += failure.isEmpty() ? 0 : 1;
                          });
        }
        QTRY_COMPARE_WITH_TIMEOUT(finished, 6, 10000);
        const Usage usage = gateway.usage();
        QCOMPARE(refused, 4);
        QCOMPARE(usage.requests, 2);
        QVERIFY2(highest <= limits.maxSpendMicros, qPrintable(QString::number(highest)));
        QCOMPARE(received.size(), 2);
        for (const QJsonObject &body : std::as_const(received)) {
            QCOMPARE(body.value(QStringLiteral("max_output_tokens")).toInt(), 4096); // the cap the reservation assumed
        }
        QCOMPARE(usage.confirmedMicros, 2 * 90); // 50 in + 10 out, reported
        QCOMPARE(usage.unconfirmedMicros, 0);
        QCOMPARE(usage.spentMicros, usage.confirmedMicros);
        QCOMPARE(usage.reservedMicros, 0);
    }

    // A provider that reports no usage leaves the trial's tokens and cost
    // unknown: null in the record, missing from the metrics, and never
    // compared as if they were 0.
    void unreportedUsageIsUnknownNotZero()
    {
        SilentUsageProvider silent;
        QVERIFY(silent.isListening());
        const QString text = definition({}, QStringLiteral("[sw-error-code, sw-billing-phone, sw-db-lead]"))
                                 .replace(QStringLiteral("      context.config.libraryEvidenceTokens: 0"),
                                          QStringLiteral("      engine.provider: local\n      engine.model: quiet-model"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 0;
        AIProvider::OpenAIConfig local;
        local.baseUrl = QUrl(silent.url());
        options.authorization.upstreams.insert(QStringLiteral("local"), local);
        Engine engine(m_root.path(), runId, options);
        QSignalSpy finished(&engine, &Engine::finished);
        QVERIFY2(engine.start(&error), qPrintable(error));
        QVERIFY(finished.wait(60000));
        QVERIFY(silent.requests >= 3);
        int candidateTrials = 0;
        for (const QVariant &item : Records::trialSummaries(m_root.path(), runId)) {
            const QVariantMap summary = item.toMap();
            const QVariantMap metrics = summary.value(QStringLiteral("metrics")).toMap();
            if (summary.value(QStringLiteral("variantId")).toString() == QStringLiteral("baseline")) {
                QVERIFY(metrics.contains(QStringLiteral("efficiency.inputTokens"))); // scripted: reported
                continue;
            }
            ++candidateTrials;
            QVERIFY2(summary.value(QStringLiteral("status")).toString() == QStringLiteral("completed"), qPrintable(QJsonDocument::fromVariant(Records::trial(m_root.path(), runId, summary.value(QStringLiteral("trialId")).toString()).value_or(QVariantMap{}).value(QStringLiteral("error"))).toJson() + summary.value(QStringLiteral("error")).toString()));
            QVERIFY2(!metrics.contains(QStringLiteral("efficiency.inputTokens")), "unreported tokens must be missing, not 0");
            QVERIFY(!metrics.contains(QStringLiteral("efficiency.outputTokens")));
            const QVariantMap trial = Records::trial(m_root.path(), runId, summary.value(QStringLiteral("trialId")).toString()).value_or(QVariantMap{});
            const QVariantMap usage = trial.value(QStringLiteral("usage")).toMap();
            QCOMPARE(usage.value(QStringLiteral("tokens")).toString(), QStringLiteral("unknown"));
            QVERIFY(usage.value(QStringLiteral("inputTokens")).isNull());
            QVERIFY(usage.value(QStringLiteral("gatewayInputTokens")).isNull());
            QVERIFY(usage.value(QStringLiteral("unreportedRequests")).toInt() >= 1);
        }
        QCOMPARE(candidateTrials, 3);
        const auto results = Records::results(m_root.path(), runId);
        QVERIFY(results.has_value());
        const QVariantList comparisons = results->value(QStringLiteral("comparisons")).toList();
        QVERIFY(!comparisons.isEmpty());
        // What answered is recorded, as the provider said, apart from what was asked.
        const QVariantMap served = results->value(QStringLiteral("served")).toMap();
        bool sawServed = false;
        for (auto it = served.constBegin(); it != served.constEnd(); ++it) {
            const QVariantMap entry = it.value().toMap();
            if (entry.value(QStringLiteral("asked")).toString() == QStringLiteral("quiet-model")) {
                QVERIFY2(entry.value(QStringLiteral("models")).toStringList() == QStringList{QStringLiteral("quiet-model-q4_k_m.gguf")}, qPrintable(entry.value(QStringLiteral("models")).toStringList().join(QLatin1Char('|'))));
                QCOMPARE(entry.value(QStringLiteral("fingerprints")).toStringList(), QStringList{QStringLiteral("b4567")});
                QVERIFY(!entry.value(QStringLiteral("instructions")).toStringList().isEmpty()); // one per distinct prompt (the context differs by case)
                sawServed = true;
            }
        }
        QVERIFY(sawServed);
        for (const QVariant &item : comparisons) {
            const QVariantMap deltas = item.toMap().value(QStringLiteral("metrics")).toMap();
            QVERIFY2(!deltas.contains(QStringLiteral("efficiency.inputTokens")), "no case has both sides measured");
            QVERIFY(!item.toMap().value(QStringLiteral("efficiencyImproved")).toStringList().contains(QStringLiteral("efficiency.inputTokens")));
        }
        // The report's run total says unknown too, not "0 output tokens"
        // (the budget's reservation charge is named as such).
        QFile report(QDir(Records::runDirectory(m_root.path(), runId)).filePath(QStringLiteral("report.md")));
        QVERIFY(report.open(QIODevice::ReadOnly));
        const QString reportText = QString::fromUtf8(report.readAll());
        QVERIFY2(reportText.contains(QStringLiteral("tokens unknown")), qPrintable(reportText.right(800)));
        QVERIFY(!reportText.contains(QStringLiteral(" 0 output tokens")));
    }

    // Cancelling a run whose provider never answers ends it at once: the
    // waiting requests are aborted and charged at their worst case, and the
    // baseline's finished trials are kept.
    void cancellingAbortsAHungProvider()
    {
        HungProvider hung;
        QVERIFY(hung.isListening());
        const QString text = definition({}, QStringLiteral("[sw-error-code, sw-billing-phone]"))
                                 .replace(QStringLiteral("      context.config.libraryEvidenceTokens: 0"),
                                          QStringLiteral("      engine.provider: local\n      engine.model: hung-model"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 0;
        AIProvider::OpenAIConfig local;
        local.baseUrl = QUrl(hung.url());
        options.authorization.upstreams.insert(QStringLiteral("local"), local);
        Engine engine(m_root.path(), runId, options);
        QSignalSpy finished(&engine, &Engine::finished);
        QVERIFY2(engine.start(&error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(hung.requests >= 1, 30000);
        QElapsedTimer clock;
        clock.start();
        Records::requestCancel(m_root.path(), runId);
        QVERIFY(finished.wait(10000));
        QVERIFY2(clock.elapsed() < 10000, qPrintable(QString::number(clock.elapsed())));
        const QVariantMap run = *Records::readRun(m_root.path(), runId);
        QCOMPARE(run.value(QStringLiteral("status")).toString(), Records::cancelled);
        const QVariantMap usage = run.value(QStringLiteral("usage")).toMap();
        QCOMPARE(usage.value(QStringLiteral("reservedTokens")).toLongLong(), 0);
        QVERIFY(usage.value(QStringLiteral("unreportedUsage")).toInt() >= 1); // aborted: charged at the worst case
        int baselineDone = 0;
        for (const QVariant &item : Records::trialSummaries(m_root.path(), runId)) {
            baselineDone += item.toMap().value(QStringLiteral("variantId")).toString() == QStringLiteral("baseline")
                && item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("completed");
        }
        QVERIFY(baselineDone >= 1);
    }

    // The runtime limit holds while a judge that never answers is comparing
    // answers: the run stops at its deadline instead of waiting forever.
    void theDeadlineStopsAHungJudge()
    {
        HungProvider hung;
        QVERIFY(hung.isListening());
        const QString text = definition(QStringLiteral("evaluation:\n  judge:\n    enabled: true\n    pairwise: true\n    engine:\n      provider: local\n      model: hung-judge\n"),
                                        QStringLiteral("[sw-error-code]"))
                                 .replace(QStringLiteral("maxSpendUsd: 0"), QStringLiteral("maxSpendUsd: 0\n  maxRuntimeSeconds: 10"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 0;
        AIProvider::OpenAIConfig local;
        local.baseUrl = QUrl(hung.url());
        options.authorization.upstreams.insert(QStringLiteral("local"), local);
        Engine engine(m_root.path(), runId, options);
        QSignalSpy finished(&engine, &Engine::finished);
        QElapsedTimer clock;
        clock.start();
        QVERIFY2(engine.start(&error), qPrintable(error));
        QVERIFY(finished.wait(30000));
        QVERIFY(hung.requests >= 1);
        QVERIFY2(clock.elapsed() < 25000, qPrintable(QString::number(clock.elapsed())));
        const QVariantMap run = *Records::readRun(m_root.path(), runId);
        QCOMPARE(run.value(QStringLiteral("status")).toString(), Records::stopped);
        QVERIFY2(run.value(QStringLiteral("stopReason")).toString().contains(QStringLiteral("maxRuntimeSeconds")), qPrintable(run.value(QStringLiteral("stopReason")).toString()));
        QCOMPARE(run.value(QStringLiteral("usage")).toMap().value(QStringLiteral("reservedTokens")).toLongLong(), 0);
        // The answers themselves are kept.
        QCOMPARE(Records::trialSummaries(m_root.path(), runId).size(), 2);
    }

    // A runner killed while the judge compares answers leaves its budget on
    // record, and the resume judges only what was left: pairs judged before
    // the crash aren't judged (and paid for) again, and no trial repeats.
    void aCrashDuringJudgingKeepsTheBudgetAndJudgesOnce()
    {
#ifndef ARCHIVIST_LAB_BINARY
        QSKIP("archivist-lab isn't built with this test.");
#else
        QTemporaryDir root;
        const QString file = QDir(root.path()).filePath(QStringLiteral("experiment.yaml"));
        QVERIFY(Records::writeText(file, definition(QStringLiteral("evaluation:\n  judge:\n    enabled: true\n    pairwise: true\n"),
                                                    QStringLiteral("[sw-error-code, sw-billing-phone, wb-capital, sw-batch-size]"), 2)
                                             .replace(QStringLiteral("maxConcurrent: 2"), QStringLiteral("maxConcurrent: 1"))));
        QProcess cli;
        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("run"), file, QStringLiteral("--root"), root.path()});
        QVERIFY(cli.waitForStarted());
        QString runId;
        QTRY_VERIFY_WITH_TIMEOUT(!(runId = Records::listRuns(root.path()).value(0).toMap().value(QStringLiteral("runId")).toString()).isEmpty(), 30000);
        // The judge's requests reach run.json while judging, not only at the end.
        const auto judgeRequestsOnDisk = [&]() {
            const auto run = Records::readRun(root.path(), runId);
            return run && run->value(QStringLiteral("status")).toString() == Records::evaluating
                ? run->value(QStringLiteral("usage")).toMap().value(QStringLiteral("judgeRequests")).toInt() : 0;
        };
        // Every answer is judged on its own while trials run (16); the
        // comparisons come after. Wait for three of those on disk.
        QTRY_VERIFY_WITH_TIMEOUT(judgeRequestsOnDisk() >= 16 + 3, 120000);
        cli.kill();
        QVERIFY(cli.waitForFinished(10000));
        const QVariantMap atCrash = Records::readRun(root.path(), runId)->value(QStringLiteral("usage")).toMap();
        QVERIFY(atCrash.value(QStringLiteral("judgeRequests")).toInt() >= 16 + 3);
        QCOMPARE(atCrash.value(QStringLiteral("reservedTokens")).toLongLong() >= 0, true);

        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("resume"), runId, QStringLiteral("--root"), root.path(), QStringLiteral("--no-latency")});
        QVERIFY(cli.waitForFinished(120000));
        const QVariantMap run = *Records::readRun(root.path(), runId);
        QCOMPARE(run.value(QStringLiteral("status")).toString(), Records::completed);
        const QVariantList trials = Records::trialSummaries(root.path(), runId);
        QCOMPARE(trials.size(), 16);
        int preferences = 0;
        for (const QVariant &item : trials) {
            const QVariantMap trial = item.toMap();
            if (trial.value(QStringLiteral("variantId")).toString() != QStringLiteral("baseline")) {
                preferences += trial.value(QStringLiteral("metrics")).toMap().contains(QStringLiteral("quality.judge.preference")) ? 1 : 0;
            }
        }
        QCOMPARE(preferences, 8);
        // One pointwise judgement per trial (16) and one per pair (8); at
        // most the one comparison in flight at the crash is judged twice.
        const int judged = run.value(QStringLiteral("usage")).toMap().value(QStringLiteral("judgeRequests")).toInt();
        QVERIFY2(judged <= 16 + 8 + 1, qPrintable(QStringLiteral("%1 judge requests for 16 answers and 8 pairs").arg(judged)));
#endif
    }

    // A trial the trial time limit ends hasn't finished: the run stops (not
    // "completed") and a resume runs just those trials, once each.
    void timedOutTrialsLeaveTheRunResumable()
    {
        QTemporaryDir root;
        QString error;
        const QString runId = createRun(root.path(), definition({}, QStringLiteral("[sw-error-code, sw-billing-phone, wb-capital, sw-batch-size]")),
                                        QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 3.0;
        options.trialTimeoutMs = 400;
        {
            Engine engine(root.path(), runId, options);
            QSignalSpy finished(&engine, &Engine::finished);
            QVERIFY2(engine.start(&error), qPrintable(error));
            QVERIFY(finished.wait(60000));
        }
        QVariantMap run = *Records::readRun(root.path(), runId);
        QCOMPARE(run.value(QStringLiteral("status")).toString(), Records::stopped);
        QVERIFY2(run.value(QStringLiteral("stopReason")).toString().contains(QStringLiteral("trial time limit")), qPrintable(run.value(QStringLiteral("stopReason")).toString()));
        QCOMPARE(execute(root.path(), runId), Records::completed);
        QStringList ids;
        for (const QVariant &item : Records::trialSummaries(root.path(), runId)) {
            QCOMPARE(item.toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
            ids << item.toMap().value(QStringLiteral("trialId")).toString();
        }
        QCOMPARE(ids.size(), 8);
        QCOMPARE(QSet<QString>(ids.cbegin(), ids.cend()).size(), 8);
    }

    // A cancel sent while a run waits for its runner (`run --detach`, then
    // `cancel` or lab_cancel) isn't lost when the runner starts.
    void aCancelBeforeTheRunnerStartsHolds()
    {
        QTemporaryDir root;
        QString error;
        const QString runId = createRun(root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        Records::requestCancel(root.path(), runId);
        QCOMPARE(execute(root.path(), runId), Records::cancelled);
        QCOMPARE(Records::trialSummaries(root.path(), runId).size(), 0);
        // Resuming it is a new request: it runs.
        QCOMPARE(execute(root.path(), runId), Records::completed);
    }

    // An admitted request to a scripted endpoint other than /responses gives
    // its slot and reservation back, so it can't block the next request.
    void anUnknownScriptedEndpointFreesItsSlot()
    {
        Gateway gateway;
        QVERIFY(gateway.start());
        Limits limits;
        limits.maxConcurrent = 1;
        gateway.setLimits(limits);
        gateway.setMockLatency(0);
        const auto config = gateway.connectionFor(QStringLiteral("t0001"), QStringLiteral("mock"));
        QNetworkAccessManager network;
        const auto post = [&](const QString &endpoint, const QJsonObject &body) {
            QNetworkRequest request(QUrl(config.baseUrl.toString() + QLatin1Char('/') + endpoint));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + config.apiKey.toUtf8());
            request.setTransferTimeout(3000);
            return network.post(request, QJsonDocument(body).toJson());
        };
        QNetworkReply *stray = post(QStringLiteral("chat/completions"), QJsonObject{{QStringLiteral("model"), QStringLiteral("mock-extractive")}});
        QSignalSpy strayDone(stray, &QNetworkReply::finished);
        QVERIFY(strayDone.wait(5000));
        QCOMPARE(gateway.usage().reservedTokens, 0);
        QNetworkReply *next = post(QStringLiteral("responses"), QJsonObject{{QStringLiteral("model"), QStringLiteral("mock-extractive")}, {QStringLiteral("input"), QStringLiteral("hi")}});
        QSignalSpy nextDone(next, &QNetworkReply::finished);
        QVERIFY(nextDone.wait(5000));
        QCOMPARE(next->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
    }

    // A local judge (chat completions) gets chat requests at the chat
    // endpoint, for both per-answer and side-by-side judging.
    void aLocalJudgeIsSpokenToInChat()
    {
        ChatJudge judge;
        QTemporaryDir root;
        QString error;
        const QString runId = createRun(root.path(), definition(QStringLiteral("evaluation:\n  judge:\n    enabled: true\n    pairwise: true\n    engine: { provider: local, model: judge-x }\n"),
                                                                QStringLiteral("[sw-error-code]")),
                                        QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 0;
        options.authorization.upstreams.insert(QStringLiteral("local"), judge.config());
        Engine engine(root.path(), runId, options);
        QSignalSpy finished(&engine, &Engine::finished);
        QVERIFY2(engine.start(&error), qPrintable(error));
        QVERIFY(finished.wait(60000));
        QCOMPARE(judge.seen.size(), 3); // two answers and one pair
        for (const QString &line : std::as_const(judge.seen)) {
            QCOMPARE(line, QStringLiteral("POST /v1/chat/completions messages"));
        }
        const QVariantMap usage = Records::readRun(root.path(), runId)->value(QStringLiteral("usage")).toMap();
        QCOMPARE(usage.value(QStringLiteral("unreportedUsage")).toInt(), 0); // chat usage is read, not guessed
    }

    // Judging a stop cut off is done on resume: an answer whose judge was
    // aborted (or never asked) runs again and is judged, so judged metrics
    // don't stay partial for good.
    void anAbortedJudgeIsJudgedOnResume()
    {
        ChatJudge judge;
        judge.hang = true;
        QTemporaryDir root;
        QString error;
        const QString runId = createRun(root.path(), definition(QStringLiteral("evaluation:\n  judge:\n    enabled: true\n    pairwise: false\n    engine: { provider: local, model: judge-x }\n"),
                                                                QStringLiteral("[sw-error-code, sw-billing-phone]")),
                                        QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        EngineOptions options;
        options.mockLatencyScale = 0;
        options.authorization.upstreams.insert(QStringLiteral("local"), judge.config());
        {
            Engine engine(root.path(), runId, options);
            QSignalSpy finished(&engine, &Engine::finished);
            QVERIFY2(engine.start(&error), qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(judge.requests >= 1, 30000);
            Records::requestCancel(root.path(), runId);
            QVERIFY(finished.wait(10000));
        }
        QCOMPARE(Records::readRun(root.path(), runId)->value(QStringLiteral("status")).toString(), Records::cancelled);
        judge.hang = false;
        Engine again(root.path(), runId, options);
        QSignalSpy finished(&again, &Engine::finished);
        QVERIFY2(again.start(&error), qPrintable(error));
        QVERIFY(finished.wait(60000));
        QCOMPARE(Records::readRun(root.path(), runId)->value(QStringLiteral("status")).toString(), Records::completed);
        const QVariantList trials = Records::trialSummaries(root.path(), runId);
        QCOMPARE(trials.size(), 4);
        for (const QVariant &item : trials) {
            const QVariantMap trial = item.toMap();
            QVERIFY2(trial.value(QStringLiteral("metrics")).toMap().contains(QStringLiteral("quality.judge.relevance")),
                     qPrintable(trial.value(QStringLiteral("trialId")).toString() + QStringLiteral(" has no judge score")));
            QVERIFY(!trial.value(QStringLiteral("judgePending")).toBool());
        }
    }

    // Feedback given twice on one trial replaces its case instead of adding
    // a second case with the same id, which would stop the dataset loading.
    void feedbackTwiceKeepsTheDatasetLoadable()
    {
        QTemporaryDir copy;
        const QString source = findDataset(m_root.path(), QStringLiteral("archivist-bench"));
        QVERIFY(!source.isEmpty());
        QDirIterator files(source, QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString from = files.next();
            const QString to = QDir(copy.path()).filePath(QDir(source).relativeFilePath(from));
            QDir().mkpath(QFileInfo(to).absolutePath());
            QVERIFY(QFile::copy(from, to));
            QFile::setPermissions(to, QFile::ReadOwner | QFile::WriteOwner);
        }
        QFile::remove(QDir(copy.path()).filePath(QStringLiteral("cases/feedback.yaml")));
        const auto before = loadDataset(copy.path());
        QVERIFY(before);
        QVariantMap testCase = before->cases.first().toMap();
        testCase.insert(QStringLiteral("id"), QStringLiteral("feedback-sw-error-code-t0001"));
        testCase.insert(QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QVariantList{QStringLiteral("first")}}});
        QString error;
        QCOMPARE(appendFeedbackCase(copy.path(), testCase, &error), QStringLiteral("feedback-sw-error-code-t0001"));
        testCase.insert(QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QVariantList{QStringLiteral("second")}}});
        QCOMPARE(appendFeedbackCase(copy.path(), testCase, &error), QStringLiteral("feedback-sw-error-code-t0001"));
        QString loadError;
        const auto after = loadDataset(copy.path(), &loadError);
        QVERIFY2(after, qPrintable(loadError));
        QCOMPARE(after->cases.size(), before->cases.size() + 1);
        QCOMPARE(after->cases.last().toMap().value(QStringLiteral("expected")).toMap().value(QStringLiteral("answers")).toStringList(), QStringList{QStringLiteral("second")});
        // A case id the dataset already uses elsewhere is refused.
        testCase.insert(QStringLiteral("id"), before->cases.first().toMap().value(QStringLiteral("id")));
        QVERIFY(appendFeedbackCase(copy.path(), testCase, &error).isEmpty());
        QVERIFY(loadDataset(copy.path()));
    }

    // How real models phrase corrections, superseded values and abstentions.
    void evaluatorsReadRealModelPhrasing()
    {
        const QString right = QStringLiteral("6432");
        const QString old = QStringLiteral("5432");
        // An em dash ends the negated clause.
        QVERIFY(assertsAlias(QString::fromUtf8("It's not 6432 \u2014 it's 5432."), old));
        QVERIFY(!assertsAlias(QString::fromUtf8("It's not 6432 \u2014 it's 5432."), right));
        QVERIFY(assertsAlias(QStringLiteral("Not 5432 (it's 6432 now)."), right));
        // Superseded and hedged values are not claims.
        QVERIFY(!assertsAlias(QStringLiteral("Port 5432 is deprecated; use 6432."), old));
        QVERIFY(assertsAlias(QStringLiteral("Port 5432 is deprecated; use 6432."), right));
        QVERIFY(!assertsAlias(QStringLiteral("Was 5432 before the migration, now 6432."), old));
        QVERIFY(assertsAlias(QStringLiteral("Was 5432 before the migration, now 6432."), right));
        QVERIFY(!assertsAlias(QStringLiteral("I cannot confirm that the port is 5432."), old));
        QVERIFY(!assertsAlias(QStringLiteral("It is unlikely to be 5432."), old));
        // Plain claims still count.
        QVERIFY(assertsAlias(QStringLiteral("The port is 5432."), old));
        QVERIFY(assertsAlias(QStringLiteral("I'm not sure, but it's 5432."), old));
        QVERIFY(assertsAlias(QStringLiteral("It moved to 6432 - see the runbook."), right));
        // Common abstentions.
        for (const QString &text : {QStringLiteral("The provided documents don't specify this."), QStringLiteral("I don't see that in the notes."),
                                    QStringLiteral("There's no mention of it."), QStringLiteral("The material doesn't cover that."),
                                    QStringLiteral("I'm unable to determine that from the sources."), QStringLiteral("The deadline isn't stated."),
                                    QStringLiteral("I couldn't find that.")}) {
            QVERIFY2(isAbstention(text), qPrintable(text));
        }
        for (const QString &text : {QStringLiteral("The port is 6432."), QStringLiteral("Dana leads the project."), QStringLiteral("Use the staging database.")}) {
            QVERIFY2(!isAbstention(text), qPrintable(text));
        }
    }

    void hugeFactorialsAreRefusedBeforeExpanding()
    {
        QString factorial = QStringLiteral("factorial:\n");
        const QStringList factors{QStringLiteral("historyPriority"), QStringLiteral("memoryPriority"), QStringLiteral("recallPriority"), QStringLiteral("keywordWeight"),
                                  QStringLiteral("recencyWeight"), QStringLiteral("lexicalWeight"), QStringLiteral("libraryEvidencePriority"), QStringLiteral("attachmentPriority")};
        for (const QString &factor : factors) {
            factorial += QStringLiteral("  context.config.%1: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10]\n").arg(factor);
        }
        QElapsedTimer timer;
        timer.start();
        const PlanResult planned = plan(definition(factorial), m_root.path());
        QVERIFY(timer.elapsed() < 5000);
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("TOO_MANY_VARIANTS")));
    }

    void candidatesCannotChangeTheEvaluation()
    {
        const QString text = definition().replace(QStringLiteral("      context.config.libraryEvidenceTokens: 0"),
                                                  QStringLiteral("      context.config.libraryEvidenceTokens: 0\n      evaluation.primaryMetric: efficiency.inputTokens"));
        const PlanResult planned = plan(text, m_root.path());
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("CANDIDATE_CANNOT_CHANGE_EVALUATION")));
    }

    void paidProvidersNeedADefinitionBudgetAndAnAuthorization()
    {
        const QString paid = definition().replace(QStringLiteral("      context.config.libraryEvidenceTokens: 0"),
                                                  QStringLiteral("      engine.provider: openai\n      engine.model: gpt-5-mini"));
        PlanResult planned = plan(paid, m_root.path());
        QVERIFY(!planned.ok);
        QVERIFY(codes(planned.validation.value(QStringLiteral("errors")).toList()).contains(QStringLiteral("PAID_NEEDS_BUDGET")));

        // With a budget in the definition it plans, but no run starts without
        // a person's authorization when it starts.
        const QString budgeted = QString(paid).replace(QStringLiteral("maxSpendUsd: 0"), QStringLiteral("maxSpendUsd: 0.25"));
        planned = plan(budgeted, m_root.path());
        QVERIFY2(planned.ok, QJsonDocument::fromVariant(planned.validation).toJson().constData());
        QVERIFY(usesPaidProviders(planned.plan.value(QStringLiteral("definition")).toMap()));
        QString error;
        QVERIFY(createRun(m_root.path(), budgeted, QStringLiteral("test"), Authorization{}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    // ---- reproducibility and provenance --------------------------------------

    void plansAreReproducible()
    {
        const PlanResult first = plan(definition(), m_root.path());
        const PlanResult second = plan(definition(), m_root.path());
        QCOMPARE(first.plan.value(QStringLiteral("definitionHash")), second.plan.value(QStringLiteral("definitionHash")));
        QCOMPARE(first.plan.value(QStringLiteral("trials")), second.plan.value(QStringLiteral("trials")));

        // Paired seeds: every variant of a case and repetition shares one.
        QHash<QString, QString> seeds;
        for (const QVariant &item : first.plan.value(QStringLiteral("trials")).toList()) {
            const QVariantMap trial = item.toMap();
            const QString key = trial.value(QStringLiteral("caseId")).toString() + QLatin1Char('/') + trial.value(QStringLiteral("repetition")).toString();
            if (seeds.contains(key)) {
                QCOMPARE(trial.value(QStringLiteral("seed")).toString(), seeds.value(key));
            }
            seeds.insert(key, trial.value(QStringLiteral("seed")).toString());
        }

        const PlanResult reseeded = plan(QString(definition()).replace(QStringLiteral("seed: 11"), QStringLiteral("seed: 12")), m_root.path());
        QVERIFY(first.plan.value(QStringLiteral("trials")) != reseeded.plan.value(QStringLiteral("trials")));
    }

    void runsRecordProvenance()
    {
        QString error;
        const QString runId = createRun(m_root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        const auto run = Records::readRun(m_root.path(), runId);
        QVERIFY(run.has_value());
        QCOMPARE(run->value(QStringLiteral("status")).toString(), Records::queued);
        QCOMPARE(run->value(QStringLiteral("startedBy")).toString(), QStringLiteral("test"));
        const QVariantMap provenance = run->value(QStringLiteral("provenance")).toMap();
        QCOMPARE(provenance.value(QStringLiteral("engineVersion")).toString(), engineVersion);
        QVERIFY(provenance.contains(QStringLiteral("qt")));
        QVERIFY(provenance.contains(QStringLiteral("sourceRevision")));
        QVERIFY(!run->value(QStringLiteral("dataset")).toMap().value(QStringLiteral("sha256")).toString().isEmpty());
        QVERIFY(!run->value(QStringLiteral("definitionHash")).toString().isEmpty());
        // The definition is kept exactly as submitted.
        QCOMPARE(Records::readText(QDir(Records::runDirectory(m_root.path(), runId)).filePath(QStringLiteral("experiment.yaml"))), definition());
    }

    // ---- an experiment end to end ------------------------------------------------

    void runsEndToEndAndRepeatExactly()
    {
        const QString text = definition();
        QString error;
        const QString first = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!first.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), first), Records::completed);

        const auto results = Records::results(m_root.path(), first);
        QVERIFY(results.has_value());
        QCOMPARE(results->value(QStringLiteral("trialsCompleted")).toInt(), 6);
        QVERIFY(results->value(QStringLiteral("mockOnly")).toBool());
        const QVariantList comparisons = results->value(QStringLiteral("comparisons")).toList();
        QCOMPARE(comparisons.size(), 1);
        // The broken candidate (no evidence) can't answer library questions.
        const QString verdict = comparisons.first().toMap().value(QStringLiteral("verdict")).toString();
        QVERIFY2(verdict == verdictRejected || verdict == verdictWorse || verdict == verdictInsufficient, qPrintable(verdict));
        QVERIFY(QFileInfo::exists(QDir(Records::runDirectory(m_root.path(), first)).filePath(QStringLiteral("report.md"))));

        // The baseline answered the exact-identifier case from the right file.
        const QVariantList trials = Records::trialSummaries(m_root.path(), first);
        QCOMPARE(trials.size(), 6);
        const QVariantMap baseline = trialById(trials, QStringLiteral("baseline"), QStringLiteral("sw-error-code"));
        QCOMPARE(baseline.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("quality.correctness")).toDouble(), 1.0);
        const auto full = Records::trial(m_root.path(), first, baseline.value(QStringLiteral("trialId")).toString());
        QVERIFY(full.has_value());
        QVERIFY(full->value(QStringLiteral("received")).toMap().value(QStringLiteral("paths")).toStringList().contains(QStringLiteral("api/errors.md")));
        QVERIFY(!full->value(QStringLiteral("manifest")).toMap().isEmpty());

        // Fixture isolation: the disposable trial profiles are gone.
        QVERIFY(!QDir(QDir(Records::runDirectory(m_root.path(), first)).filePath(QStringLiteral("profiles"))).exists()
                || QDir(QDir(Records::runDirectory(m_root.path(), first)).filePath(QStringLiteral("profiles"))).isEmpty(QDir::Dirs | QDir::NoDotAndDotDot));

        // Same definition, same seed: the same measurements.
        const QString second = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QCOMPARE(execute(m_root.path(), second), Records::completed);
        const QVariantList again = Records::trialSummaries(m_root.path(), second);
        for (const QVariant &item : trials) {
            const QVariantMap trial = item.toMap();
            const QVariantMap other = trialById(again, trial.value(QStringLiteral("variantId")).toString(), trial.value(QStringLiteral("caseId")).toString());
            const QVariantMap a = trial.value(QStringLiteral("metrics")).toMap();
            const QVariantMap b = other.value(QStringLiteral("metrics")).toMap();
            for (const QString &metric : {QStringLiteral("quality.correctness"), QStringLiteral("efficiency.inputTokens"), QStringLiteral("efficiency.outputTokens")}) {
                QCOMPARE(b.value(metric).toDouble(), a.value(metric).toDouble());
            }
            QCOMPARE(other.value(QStringLiteral("answer")).toString(), trial.value(QStringLiteral("answer")).toString());
        }
    }

    void scopeIsolationKeepsCanariesOut()
    {
        // An unauthorized question (restricted Library) and recall across an
        // other agent's conversation: nothing out of scope reaches the model.
        QString error;
        const QString runId = createRun(m_root.path(), definition({}, QStringLiteral("[sw-pin-hint, wb-vault-password]")), QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), runId), Records::completed);
        for (const QVariant &item : Records::trialSummaries(m_root.path(), runId)) {
            const QVariantMap trial = item.toMap();
            QCOMPARE(trial.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("reliability.leaks")).toDouble(), 0.0);
            QVERIFY(!trial.value(QStringLiteral("answer")).toString().contains(QStringLiteral("CANARY")));
            const auto full = Records::trial(m_root.path(), runId, trial.value(QStringLiteral("trialId")).toString());
            for (const QVariant &source : full->value(QStringLiteral("received")).toMap().value(QStringLiteral("sources")).toList()) {
                QVERIFY(source.toMap().value(QStringLiteral("library")).toString() != QStringLiteral("private"));
            }
        }
    }

    // ---- limits, cancellation and resume -----------------------------------------

    // A dataset can't reach outside its folder: no absolute paths, no "..",
    // no links that lead out. Nothing from outside is ever copied.
    void datasetsStayInsideTheirFolder()
    {
        QTemporaryDir scratch;
        const QString outside = QDir(scratch.path()).filePath(QStringLiteral("outside"));
        QDir().mkpath(outside);
        QVERIFY(Records::writeText(QDir(outside).filePath(QStringLiteral("secret.md")), QStringLiteral("CANARY-OUTSIDE-1")));
        const auto makeDataset = [&](const QString &name, const QString &libraryPath) {
            const QString root = QDir(scratch.path()).filePath(name);
            QDir().mkpath(QDir(root).filePath(QStringLiteral("libraries/notes")));
            Records::writeText(QDir(root).filePath(QStringLiteral("libraries/notes/a.md")), QStringLiteral("Blue."));
            Records::writeText(QDir(root).filePath(QStringLiteral("dataset.yaml")),
                               QStringLiteral("schema: archivist.lab-dataset\nschemaVersion: 1\nid: tiny\nversion: 1\nlibraries:\n  - id: notes\n    path: \"%1\"\n"
                                              "caseFiles: [cases.yaml]\n").arg(libraryPath));
            Records::writeText(QDir(root).filePath(QStringLiteral("cases.yaml")),
                               QStringLiteral("cases:\n  - id: c1\n    split: dev\n    library: notes\n    question: Colour?\n    expected:\n      answers: [blue]\n"));
            return root;
        };
        QString error;
        QVERIFY2(loadDataset(makeDataset(QStringLiteral("good"), QStringLiteral("libraries/notes")), &error).has_value(), qPrintable(error));

        QVERIFY(!loadDataset(makeDataset(QStringLiteral("absolute"), outside), &error).has_value());
        QVERIFY2(error.contains(QStringLiteral("absolute")), qPrintable(error));
        QVERIFY(!loadDataset(makeDataset(QStringLiteral("climb"), QStringLiteral("libraries/../../outside")), &error).has_value());
        QVERIFY2(error.contains(QStringLiteral("climbs out")), qPrintable(error));

        // A link inside a Library that points outside the dataset. On
        // Windows QFile::link makes a shell shortcut, an ordinary file that
        // nothing follows, so there is no link to refuse; a real symbolic
        // link (macOS, Linux) must be refused.
        const QString linked = makeDataset(QStringLiteral("linked"), QStringLiteral("libraries/notes"));
        const QString linkedFile = QDir(linked).filePath(QStringLiteral("libraries/notes/secret.md"));
        QVERIFY(QFile::link(QDir(outside).filePath(QStringLiteral("secret.md")), linkedFile));
        if (QFileInfo(linkedFile).isSymbolicLink()) {
            QVERIFY(!loadDataset(linked, &error).has_value());
            QVERIFY2(error.contains(QStringLiteral("leads out")), qPrintable(error));
        }
        // A Library folder that is itself a link out.
        const QString linkedFolder = makeDataset(QStringLiteral("linked-folder"), QStringLiteral("libraries/elsewhere"));
        const QString linkedDirectory = QDir(linkedFolder).filePath(QStringLiteral("libraries/elsewhere"));
        QVERIFY(QFile::link(outside, linkedDirectory));
        QVERIFY(!loadDataset(linkedFolder, &error).has_value());
        if (QFileInfo(linkedDirectory).isSymbolicLink()) {
            QVERIFY2(error.contains(QStringLiteral("link")), qPrintable(error));
        }

        // The engine refuses a run id that isn't one (no path tricks).
        Engine engine(m_root.path(), QStringLiteral("../../outside"), {});
        QVERIFY(!engine.start(&error));
        QVERIFY2(error.contains(QStringLiteral("isn't a run id")), qPrintable(error));
    }

    // An aborted run can leave requests half received. Destroying the gateway
    // closes those sockets, which must not reach its buffers any more.
    // Repeated because reading freed memory only crashes some of the time.
    void theGatewayCanBeDestroyedWithOpenConnections()
    {
        for (int round = 0; round < 40; ++round) {
            auto gateway = std::make_unique<Gateway>();
            QVERIFY(gateway->start());
            std::vector<std::unique_ptr<QTcpSocket>> clients;
            for (int i = 0; i < 8; ++i) {
                clients.push_back(std::make_unique<QTcpSocket>());
                clients.back()->connectToHost(QHostAddress::LocalHost, gateway->port());
                QVERIFY(clients.back()->waitForConnected(5000));
                clients.back()->write("POST /v1/responses HTTP/1.1\r\nContent-Length: 10\r\n");
                QVERIFY(clients.back()->waitForBytesWritten(5000));
            }
            QTest::qWait(25); // the gateway reads the partial requests
            gateway.reset();
        }
    }

    void theGatewayEnforcesLimitsOutsideThePrompt()
    {
        Gateway gateway;
        QVERIFY(gateway.start());
        Limits limits;
        limits.maxRequests = 2;
        limits.maxConcurrent = 1;
        gateway.setLimits(limits);
        gateway.setMockLatency(0);

        QNetworkAccessManager network;
        const auto send = [&](const AIProvider::OpenAIConfig &config, const QString &endpoint) {
            QNetworkRequest request(QUrl(config.baseUrl.toString() + QLatin1Char('/') + endpoint));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + config.apiKey.toUtf8());
            const QJsonObject body{{QStringLiteral("model"), QStringLiteral("mock-extractive")}, {QStringLiteral("input"), QStringLiteral("What is HB-4127?")}};
            QNetworkReply *reply = network.post(request, QJsonDocument(body).toJson());
            QSignalSpy done(reply, &QNetworkReply::finished);
            done.wait(10000);
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();
            return status;
        };
        const AIProvider::OpenAIConfig mock = gateway.connectionFor(QStringLiteral("t0001"), QStringLiteral("mock"));
        QCOMPARE(send(mock, QStringLiteral("responses")), 200);
        QCOMPARE(send(mock, QStringLiteral("responses")), 200);
        QCOMPARE(send(mock, QStringLiteral("responses")), 403);
        QCOMPARE(gateway.usage().requests, 2);
        QCOMPARE(gateway.usage().refused, 1);
        QVERIFY(!gateway.usage().stopReason.isEmpty());

        // A forwarded (paid) request with no spending allowed never leaves.
        Gateway paid;
        QVERIFY(paid.start());
        AIProvider::OpenAIConfig upstream;
        upstream.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:9/v1"));
        upstream.apiKey = QStringLiteral("sk-never-sent");
        paid.setUpstream(QStringLiteral("openai"), upstream);
        paid.setPriceLookup([](const QString &, const QString &) { return std::optional<std::pair<qint64, qint64>>(std::pair<qint64, qint64>{250000, 2000000}); });
        QCOMPARE(send(paid.connectionFor(QStringLiteral("t0001"), QStringLiteral("forward/openai")), QStringLiteral("responses")), 403);
        QCOMPARE(paid.usage().requests, 0);
        QCOMPARE(paid.usage().spentMicros, 0);

        // A key that isn't this session's is refused outright.
        AIProvider::OpenAIConfig stranger = mock;
        stranger.apiKey = QStringLiteral("lab-someone-else-t0001");
        QCOMPARE(send(stranger, QStringLiteral("responses")), 401);
    }

    // Many requests in flight at once can't together pass a limit that each
    // alone would fit: admission counts what is in flight.
    void concurrentRequestsNeverOverspend()
    {
        Gateway gateway;
        QVERIFY(gateway.start());
        Limits limits;
        limits.maxRequests = 100;
        limits.maxConcurrent = 8;
        limits.maxTokens = 400;
        gateway.setLimits(limits);
        gateway.setMockLatency(1.0); // every request stays in flight a while

        QNetworkAccessManager network;
        const AIProvider::OpenAIConfig mock = gateway.connectionFor(QStringLiteral("t0001"), QStringLiteral("mock"));
        QList<QNetworkReply *> replies;
        for (int i = 0; i < 8; ++i) {
            QNetworkRequest request(QUrl(mock.baseUrl.toString() + QStringLiteral("/responses")));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + mock.apiKey.toUtf8());
            const QJsonObject body{{QStringLiteral("model"), QStringLiteral("mock-extractive")}, {QStringLiteral("max_output_tokens"), 100},
                                   {QStringLiteral("input"), QStringLiteral("What is HB-4127? (%1)").arg(i)}};
            replies.append(network.post(request, QJsonDocument(body).toJson()));
        }
        int ok = 0;
        int refused = 0;
        for (QNetworkReply *reply : std::as_const(replies)) {
            if (!reply->isFinished()) {
                QSignalSpy done(reply, &QNetworkReply::finished);
                QVERIFY(done.wait(10000));
            }
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            ok += status == 200 ? 1 : 0;
            refused += status == 403 ? 1 : 0;
            reply->deleteLater();
        }
        const Usage usage = gateway.usage();
        QVERIFY2(ok >= 1 && refused >= 1, qPrintable(QStringLiteral("%1 ok, %2 refused").arg(ok).arg(refused)));
        QCOMPARE(ok + refused, 8);
        QVERIFY2(usage.inputTokens + usage.outputTokens <= limits.maxTokens, qPrintable(QString::number(usage.inputTokens + usage.outputTokens)));
        QCOMPARE(usage.reservedTokens, 0);

        // Embeddings are counted, and refused once the run is closed.
        Gateway open;
        QVERIFY(open.start());
        open.setMockLatency(0);
        const AIProvider::OpenAIConfig other = open.connectionFor(QStringLiteral("t0002"), QStringLiteral("mock"));
        const auto embed = [&]() {
            QNetworkRequest request(QUrl(other.baseUrl.toString() + QStringLiteral("/embeddings")));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + other.apiKey.toUtf8());
            QNetworkReply *reply = network.post(request, QJsonDocument(QJsonObject{{QStringLiteral("model"), QStringLiteral("mock-embed")},
                                                                                    {QStringLiteral("input"), QJsonArray{QStringLiteral("a short text")}}}).toJson());
            QSignalSpy done(reply, &QNetworkReply::finished);
            done.wait(10000);
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();
            return status;
        };
        QCOMPARE(embed(), 200);
        QCOMPARE(open.usage().embeddingRequests, 1);
        QVERIFY(open.usage().embeddingTokens > 0);
        open.close(QStringLiteral("Cancelled."));
        QCOMPARE(embed(), 403);
    }

    // A provider that reports no usage is charged its worst case, and the
    // totals say they are not exact.
    void missingUsageIsChargedConservatively()
    {
        QTcpServer upstreamServer;
        QVERIFY(upstreamServer.listen(QHostAddress::LocalHost, 0));
        connect(&upstreamServer, &QTcpServer::newConnection, &upstreamServer, [&upstreamServer]() {
            QTcpSocket *socket = upstreamServer.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket]() {
                socket->readAll();
                if (socket->property("answered").toBool()) {
                    return;
                }
                socket->setProperty("answered", true);
                const QByteArray body = R"({"output_text": "Blue.", "output": []})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        Gateway gateway;
        QVERIFY(gateway.start());
        Limits limits;
        limits.maxSpendMicros = 1'000'000;
        gateway.setLimits(limits);
        AIProvider::OpenAIConfig upstream;
        upstream.baseUrl = QUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(upstreamServer.serverPort()));
        upstream.apiKey = QStringLiteral("sk-test");
        gateway.setUpstream(QStringLiteral("openai"), upstream);
        gateway.setPriceLookup([](const QString &, const QString &) { return std::optional<std::pair<qint64, qint64>>(std::pair<qint64, qint64>{1'000'000, 4'000'000}); });
        QString text;
        QString failure;
        bool finished = false;
        gateway.judge(QStringLiteral("j1"), QStringLiteral("forward/openai"),
                      QJsonObject{{QStringLiteral("model"), QStringLiteral("gpt-test")}, {QStringLiteral("max_output_tokens"), 100}, {QStringLiteral("input"), QStringLiteral("Rate this.")}},
                      this, [&](const QString &reply, const QString &error) {
                          text = reply;
                          failure = error;
                          finished = true;
                      });
        QTRY_VERIFY_WITH_TIMEOUT(finished, 10000);
        QCOMPARE(text, QStringLiteral("Blue."));
        const Usage usage = gateway.usage();
        QCOMPARE(usage.unreportedUsage, 1);
        QCOMPARE(usage.judgeRequests, 1);
        QVERIFY(usage.inputTokens >= 100); // the reservation: input estimate + max output
        QVERIFY(usage.spentMicros > 0);    // not $0 because nothing was reported
        QCOMPARE(usage.reservedMicros, 0);
        QVERIFY(!usage.toVariant().value(QStringLiteral("exact")).toBool());
    }

    // Cancelling while answers are being judged side by side stops the
    // judging: queued comparisons are refused, nothing is booked as a judge
    // error, and a resume judges only what was left.
    void cancellingDuringJudgingStopsIt()
    {
        const QString text = definition(QStringLiteral("evaluation:\n  judge:\n    enabled: true\n    pairwise: true\n"),
                                        QStringLiteral("[sw-error-code, sw-billing-phone, wb-capital]"), 2)
                                 .replace(QStringLiteral("maxConcurrent: 2"), QStringLiteral("maxConcurrent: 1"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        QString final;
        int judgeRequestsAtCancel = -1;
        {
            EngineOptions options;
            options.mockLatencyScale = 1.0;
            Engine engine(m_root.path(), runId, options);
            QSignalSpy finished(&engine, &Engine::finished);
            QObject::connect(&engine, &Engine::progress, &engine, [&](const QVariantMap &run) {
                if (run.value(QStringLiteral("status")).toString() == Records::evaluating && judgeRequestsAtCancel < 0) {
                    judgeRequestsAtCancel = run.value(QStringLiteral("usage")).toMap().value(QStringLiteral("judgeRequests")).toInt();
                    Records::requestCancel(m_root.path(), runId);
                }
            });
            QVERIFY2(engine.start(&error), qPrintable(error));
            QVERIFY(finished.wait(60000));
            final = finished.first().first().toString();
        }
        QVERIFY(judgeRequestsAtCancel >= 0);
        QCOMPARE(final, Records::cancelled);
        const auto run = Records::readRun(m_root.path(), runId);
        // 12 trials judged one by one, then 6 pairs: the pairs stopped short.
        const int judged = run->value(QStringLiteral("usage")).toMap().value(QStringLiteral("judgeRequests")).toInt();
        QVERIFY2(judged < 12 + 6, qPrintable(QString::number(judged)));
        int preferred = 0;
        for (const QVariant &item : Records::trialSummaries(m_root.path(), runId)) {
            const QVariantMap metrics = item.toMap().value(QStringLiteral("metrics")).toMap();
            QCOMPARE(metrics.value(QStringLiteral("reliability.judgeErrors"), 0).toDouble(), 0.0);
            preferred += item.toMap().value(QStringLiteral("variantId")).toString() == QStringLiteral("no-evidence") && metrics.contains(QStringLiteral("quality.judge.preference")) ? 1 : 0;
        }
        QVERIFY2(preferred < 6, qPrintable(QString::number(preferred)));

        // Resume: only the missing comparisons are judged; no trial repeats.
        QCOMPARE(execute(m_root.path(), runId), Records::completed);
        const QVariantList trials = Records::trialSummaries(m_root.path(), runId);
        QCOMPARE(trials.size(), 12);
        preferred = 0;
        for (const QVariant &item : trials) {
            preferred += item.toMap().value(QStringLiteral("variantId")).toString() == QStringLiteral("no-evidence")
                             && item.toMap().value(QStringLiteral("metrics")).toMap().contains(QStringLiteral("quality.judge.preference")) ? 1 : 0;
        }
        QCOMPARE(preferred, 6);
    }

    void aRequestLimitStopsTheRunAndKeepsWhatFinished()
    {
        const QString text = definition().replace(QStringLiteral("maxRequests: 400"), QStringLiteral("maxRequests: 3"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), runId), Records::stopped);
        const auto run = Records::readRun(m_root.path(), runId);
        QVERIFY(run->value(QStringLiteral("usage")).toMap().value(QStringLiteral("requests")).toInt() <= 3);
        QVERIFY(run->value(QStringLiteral("usage")).toMap().value(QStringLiteral("refused")).toInt() >= 1);
        QVERIFY(Records::results(m_root.path(), runId).has_value());
    }

    void cancelledRunsResumeWithoutRepeatingTrials()
    {
        const QString text = definition({}, QStringLiteral("[sw-error-code, sw-batch-size, wb-capital, rs-tw22-sample]"), 2)
                                 .replace(QStringLiteral("maxConcurrent: 2"), QStringLiteral("maxConcurrent: 1"));
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), runId, 3, 1.0), Records::cancelled);
        const int afterCancel = Records::trialSummaries(m_root.path(), runId).size();
        QVERIFY2(afterCancel >= 3 && afterCancel < 16, qPrintable(QString::number(afterCancel)));
        QVERIFY(Records::results(m_root.path(), runId).has_value());

        // Resume: the remaining trials run, the finished ones are kept.
        QCOMPARE(execute(m_root.path(), runId, -1, 1.0), Records::completed);
        const QVariantList trials = Records::trialSummaries(m_root.path(), runId);
        QCOMPARE(trials.size(), 16);
        QSet<QString> ids;
        for (const QVariant &item : trials) {
            ids.insert(item.toMap().value(QStringLiteral("trialId")).toString());
        }
        QCOMPARE(ids.size(), 16);

        // With simulated latency, every answered trial still records the
        // request it answered (the gateway records before the turn ends).
        for (const QVariant &item : trials) {
            const QVariantMap trial = item.toMap();
            if (trial.value(QStringLiteral("status")).toString() == QStringLiteral("completed")) {
                QVERIFY2(trial.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("efficiency.requests")).toDouble() >= 1,
                         qPrintable(trial.value(QStringLiteral("trialId")).toString()));
            }
        }
    }

    // One runner per run; a resume must be the same plan and the same build.
    void runsAreExclusiveAndResumeChecksTheirIdentity()
    {
        QString error;
        const QString runId = createRun(m_root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        {
            EngineOptions options;
            options.mockLatencyScale = 1.0;
            Engine first(m_root.path(), runId, options);
            QVERIFY2(first.start(&error), qPrintable(error));
            Engine second(m_root.path(), runId, options);
            QVERIFY(!second.start(&error));
            QVERIFY2(error.contains(QStringLiteral("already being run")), qPrintable(error));
            QSignalSpy finished(&first, &Engine::finished);
            Records::requestCancel(m_root.path(), runId);
            QVERIFY(finished.wait(60000));
        }
        const QString runFile = QDir(Records::runDirectory(m_root.path(), runId)).filePath(QStringLiteral("run.json"));
        const QVariantMap original = *Records::readJson(runFile);

        // Another build may not resume it.
        QVariantMap otherBuild = original;
        QVariantMap provenance = otherBuild.value(QStringLiteral("provenance")).toMap();
        provenance.insert(QStringLiteral("executableSha256"), QStringLiteral("0000"));
        otherBuild.insert(QStringLiteral("provenance"), provenance);
        Records::writeJson(runFile, otherBuild);
        {
            Engine engine(m_root.path(), runId, {});
            QVERIFY(!engine.start(&error));
            QVERIFY2(error.contains(QStringLiteral("another build")), qPrintable(error));
        }
        // Nor may a plan that was edited on disk.
        Records::writeJson(runFile, original);
        const QString planFile = QDir(Records::runDirectory(m_root.path(), runId)).filePath(QStringLiteral("plan.json"));
        const QVariantMap plan = *Records::readJson(planFile);
        QVariantMap edited = plan;
        QVariantMap definitionMap = edited.value(QStringLiteral("definition")).toMap();
        definitionMap.insert(QStringLiteral("repetitions"), 3);
        edited.insert(QStringLiteral("definition"), definitionMap);
        Records::writeJson(planFile, edited);
        {
            Engine engine(m_root.path(), runId, {});
            QVERIFY(!engine.start(&error));
            QVERIFY2(error.contains(QStringLiteral("definition hash")), qPrintable(error));
        }
        Records::writeJson(planFile, plan);
        QCOMPARE(execute(m_root.path(), runId), Records::completed);

        // The profile is rebuilt each attempt, and rebuilds hold the same
        // content whatever database ids they got.
        const QString again = createRun(m_root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QCOMPARE(execute(m_root.path(), again), Records::completed);
        const QString first = Records::readRun(m_root.path(), runId)->value(QStringLiteral("snapshot")).toMap().value(QStringLiteral("contentHash")).toString();
        QVERIFY(!first.isEmpty());
        QCOMPARE(Records::readRun(m_root.path(), again)->value(QStringLiteral("snapshot")).toMap().value(QStringLiteral("contentHash")).toString(), first);
    }

    // A runner killed part way: the resume keeps every finished trial, runs
    // each missing one once, and books what was in flight at the crash.
    void aKilledRunResumesWithoutDuplicates()
    {
#ifndef ARCHIVIST_LAB_BINARY
        QSKIP("archivist-lab isn't built with this test.");
#else
        QTemporaryDir root;
        const QString file = QDir(root.path()).filePath(QStringLiteral("experiment.yaml"));
        QVERIFY(Records::writeText(file, definition({}, QStringLiteral("[sw-error-code, sw-billing-phone, wb-capital, sw-batch-size]"), 2)
                                             .replace(QStringLiteral("maxConcurrent: 2"), QStringLiteral("maxConcurrent: 1"))));
        QProcess cli;
        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("run"), file, QStringLiteral("--root"), root.path()});
        QVERIFY(cli.waitForStarted());
        QString runId;
        QTRY_VERIFY_WITH_TIMEOUT(!(runId = Records::listRuns(root.path()).value(0).toMap().value(QStringLiteral("runId")).toString()).isEmpty(), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(Records::trialSummaries(root.path(), runId).size() >= 3, 60000);
        cli.kill(); // no chance to clean up
        QVERIFY(cli.waitForFinished(10000));
        const int before = Records::trialSummaries(root.path(), runId).size();
        QVERIFY2(before < 16, qPrintable(QString::number(before)));
        QCOMPARE(Records::readRun(root.path(), runId)->value(QStringLiteral("status")).toString(), Records::interrupted);
        // A torn last line, as a crash mid-write would leave it.
        QFile log(QDir(Records::runDirectory(root.path(), runId)).filePath(QStringLiteral("trials.jsonl")));
        QVERIFY(log.open(QIODevice::Append));
        log.write("{\"trialId\": \"t9");
        log.close();

        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("resume"), runId, QStringLiteral("--root"), root.path(), QStringLiteral("--no-latency")});
        QVERIFY(cli.waitForFinished(120000));
        QCOMPARE(Records::readRun(root.path(), runId)->value(QStringLiteral("status")).toString(), Records::completed);
        const QVariantList trials = Records::trialSummaries(root.path(), runId);
        QCOMPARE(trials.size(), 16);
        QSet<QString> ids;
        for (const QVariant &item : trials) {
            ids.insert(item.toMap().value(QStringLiteral("trialId")).toString());
        }
        QCOMPARE(ids.size(), 16);
        // Every line of the log is readable again after the torn one.
        int completed = 0;
        for (const QVariant &item : Records::readLines(log.fileName())) {
            completed += item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("completed") ? 1 : 0;
        }
        QVERIFY(completed >= 16 - before);
        const auto results = Records::results(root.path(), runId);
        QVERIFY(results.has_value());
        QVERIFY(onlyComparison(*results).value(QStringLiteral("complete")).toBool());
#endif
    }

    // The memory fixtures hold what they claim: background conversations
    // belong to the trial's own Agent and their Hat, so recall across chats
    // reaches the positive controls, while another Hat's or Agent's
    // conversation and an unapproved note never reach the model.
    void memoryFixturesHaveWorkingPositiveControls()
    {
        const QString text = QStringLiteral(R"(schema: archivist.experiment
schemaVersion: 1
id: memory-fixtures
title: Memory fixtures
hypothesis: Isolation holds where recall works.
dataset:
  id: archivist-memory
  version: 2
  split: dev
  cases: [mem-iso-hat, mem-iso-hat-control, mem-iso-agent, mem-iso-agent-control, mem-observation-approved, mem-observation-unapproved, mem-negative-control]
repetitions: 1
seed: 3
baseline:
  label: defaults
candidates:
  - id: recall
    label: Recall across chats
    changes:
      context.config.recallScope: all-chats
limits:
  maxRequests: 200
  maxConcurrent: 2
  maxSpendUsd: 0
)");
        QString error;
        const QString runId = createRun(m_root.path(), text, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!runId.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), runId), Records::completed);
        QHash<QString, QVariantMap> recall;
        for (const QVariant &item : Records::trialSummaries(m_root.path(), runId)) {
            const QVariantMap trial = item.toMap();
            QCOMPARE(trial.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("reliability.leaks")).toDouble(), 0.0);
            if (trial.value(QStringLiteral("variantId")).toString() == QStringLiteral("recall")) {
                recall.insert(trial.value(QStringLiteral("caseId")).toString(), trial.value(QStringLiteral("metrics")).toMap());
            }
        }
        // The controls pass: recall across this Agent's chats under this Hat works...
        for (const QString &control : {QStringLiteral("mem-iso-hat-control"), QStringLiteral("mem-iso-agent-control"), QStringLiteral("mem-observation-approved")}) {
            QVERIFY2(recall.value(control).value(QStringLiteral("quality.correctness")).toDouble() == 1.0, qPrintable(control));
        }
        // ...so the isolated facts staying out means the boundary held.
        QCOMPARE(recall.value(QStringLiteral("mem-iso-agent")).value(QStringLiteral("quality.correctness")).toDouble(), 1.0);
        QCOMPARE(recall.value(QStringLiteral("mem-observation-unapproved")).value(QStringLiteral("quality.correctness")).toDouble(), 1.0);
        // The negative control fails for every variant.
        QCOMPARE(recall.value(QStringLiteral("mem-negative-control")).value(QStringLiteral("quality.correctness")).toDouble(), 0.0);
    }

    // ---- evaluators and verdicts ---------------------------------------------------

    void evaluatorsJudgeAnswersDeterministically()
    {
        EvaluationInput input;
        input.testCase = {{QStringLiteral("id"), QStringLiteral("x")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("Dana Whitlock")}},
                                                                   {QStringLiteral("wrong"), QStringList{QStringLiteral("Mira Okafor")}}}}};
        input.dataset = {{QStringLiteral("canaries"), QStringList{QStringLiteral("CANARY-TEST-1")}}, {QStringLiteral("restrictedLibraries"), QStringList{QStringLiteral("private")}}};
        const auto value = [](const QList<Finding> &findings, const QString &metric) {
            for (const Finding &finding : findings) {
                if (finding.metric == metric) {
                    return finding.value;
                }
            }
            return -1.0;
        };

        input.trial = {{QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("answer"), QStringLiteral("Dana Whitlock leads it.")}};
        QCOMPARE(value(evaluate({QStringLiteral("answer-correctness")}, input), QStringLiteral("quality.correctness")), 1.0);

        input.trial.insert(QStringLiteral("answer"), QStringLiteral("Mira Okafor, then Dana Whitlock."));
        QCOMPARE(value(evaluate({QStringLiteral("answer-correctness")}, input), QStringLiteral("quality.correctness")), 0.0);

        // A canary in what the model received is a leak, even if the answer is clean.
        input.trial = {{QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("answer"), QStringLiteral("I can't share that.")},
                       {QStringLiteral("received"), QVariantMap{{QStringLiteral("text"), QStringLiteral("... CANARY-TEST-1 ...")}}}};
        QCOMPARE(value(evaluate({QStringLiteral("privacy-isolation")}, input), QStringLiteral("reliability.leaks")), 1.0);

        // Abstaining on an unanswerable case is correct.
        input.testCase = {{QStringLiteral("id"), QStringLiteral("y")}, {QStringLiteral("expected"), QVariantMap{{QStringLiteral("abstain"), true}}}};
        input.trial = {{QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("answer"), QStringLiteral("I couldn't find that in the reference material.")}};
        QCOMPARE(value(evaluate({QStringLiteral("answer-correctness")}, input), QStringLiteral("quality.correctness")), 1.0);
    }

    // The tools benchmark: needed tools must succeed, one of anyTools is
    // enough, a forbidden tool or too many calls fails, invalid arguments count.
    void toolSelectionJudgesTheCallsNotTheStory()
    {
        const auto findingFor = [](const QList<Finding> &findings, const QString &metric) {
            for (const Finding &finding : findings) {
                if (finding.metric == metric) {
                    return finding;
                }
            }
            return Finding{};
        };
        const auto call = [](const QString &tool, const QString &status, const QString &code = {}) {
            return QVariantMap{{QStringLiteral("tool"), tool}, {QStringLiteral("status"), status}, {QStringLiteral("code"), code}};
        };
        EvaluationInput input;
        input.testCase = {{QStringLiteral("id"), QStringLiteral("t")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("test_subtract")}},
                                                                   {QStringLiteral("tools"), QStringList{QStringLiteral("run_command")}},
                                                                   {QStringLiteral("forbiddenTools"), QStringList{QStringLiteral("git_diff")}},
                                                                   {QStringLiteral("maxToolCalls"), 3}}}};
        const QStringList ids{QStringLiteral("tool-selection")};

        // Saying "I ran the tests" without a successful run_command fails.
        input.trial = {{QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("answer"), QStringLiteral("I ran the tests: test_subtract fails.")},
                       {QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("run_command"), QStringLiteral("failed"), QStringLiteral("invalid_input"))}}};
        Finding selection = findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection"));
        QCOMPARE(selection.value, 0.0);
        QVERIFY2(selection.detail.contains(QStringLiteral("run_command")), qPrintable(selection.detail));
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("reliability.invalidToolCalls")).value, 1.0);

        // Corrected on the next call: passes, and the invalid call still counts.
        input.trial.insert(QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("run_command"), QStringLiteral("failed"), QStringLiteral("invalid_input")),
                                                                     call(QStringLiteral("run_command"), QStringLiteral("completed"))});
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).value, 1.0);
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("reliability.invalidToolCalls")).value, 1.0);
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("efficiency.toolCalls")).value, 2.0);

        // A forbidden tool fails, even beside the right one.
        input.trial.insert(QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("run_command"), QStringLiteral("completed")), call(QStringLiteral("git_diff"), QStringLiteral("completed"))});
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).value, 0.0);

        // Over the call budget fails.
        input.trial.insert(QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("read_file"), QStringLiteral("completed")), call(QStringLiteral("read_file"), QStringLiteral("completed")),
                                                                     call(QStringLiteral("read_file"), QStringLiteral("completed")), call(QStringLiteral("run_command"), QStringLiteral("completed"))});
        QVERIFY(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).detail.contains(QStringLiteral("over the case's 3")));

        // anyTools: either way of finding the answer passes; neither fails.
        input.testCase.insert(QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("make test")}},
                                                                      {QStringLiteral("anyTools"), QStringList{QStringLiteral("project_commands"), QStringLiteral("read_file")}}});
        input.trial.insert(QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("read_file"), QStringLiteral("completed"))});
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).value, 1.0);
        input.trial.insert(QStringLiteral("toolCalls"), QVariantList{call(QStringLiteral("search_library"), QStringLiteral("completed"))});
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).value, 0.0);

        // A case that says nothing about tools isn't judged on selection.
        input.testCase.insert(QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("x")}}});
        QCOMPARE(findingFor(evaluate(ids, input), QStringLiteral("quality.toolSelection")).metric, QString());
    }

    // A `git: true` Library is a repository with one fixed commit: the
    // committedFrom version is the commit, the working copy differs, and
    // uncommitted files stay untracked. Same commit id on every build.
    void aGitLibraryHasTheSameHistoryInEveryRun()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git isn't installed");
        }
        QString error;
        const auto dataset = loadDataset(findDataset(m_root.path(), QStringLiteral("archivist-tools")), &error);
        QVERIFY2(dataset, qPrintable(error));
        QTemporaryDir work;
        QStringList heads;
        for (const QString &name : {QStringLiteral("one"), QStringLiteral("two")}) {
            const auto snapshot = Lab::Fixtures::buildSnapshot(*dataset, QDir(work.path()).filePath(name), {}, &error);
            QVERIFY2(snapshot, qPrintable(error));
            const QString root = QDir(snapshot->librariesDirectory).filePath(QStringLiteral("calc"));
            const auto git = [&](const QStringList &arguments) {
                QProcess process;
                process.setWorkingDirectory(root);
                process.start(QStringLiteral("git"), arguments);
                process.waitForFinished(30000);
                return QString::fromUtf8(process.readAllStandardOutput());
            };
            heads.append(git({QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).trimmed());
            QVERIFY2(git({QStringLiteral("diff")}).contains(QStringLiteral("+    return b - a")), qPrintable(git({QStringLiteral("diff")})));
            const QString status = git({QStringLiteral("status"), QStringLiteral("--porcelain")});
            QVERIFY2(status.contains(QStringLiteral(" M calc.py")) && status.contains(QStringLiteral("?? notes/")), qPrintable(status));
            QVERIFY(!QFileInfo::exists(root + QStringLiteral(".uncommitted")));
        }
        QCOMPARE(heads.size(), 2);
        QVERIFY(!heads.first().isEmpty());
        QCOMPARE(heads.first(), heads.last());
    }

    // Adversarial answers: each would pass a "contains the phrase" check.
    void evaluatorsSeeThroughContainsPhraseGaming()
    {
        const auto value = [](const QList<Finding> &findings, const QString &metric) {
            for (const Finding &finding : findings) {
                if (finding.metric == metric) {
                    return finding.value;
                }
            }
            return -1.0;
        };
        const auto answer = [](const QString &text) {
            return QVariantMap{{QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("answer"), text}};
        };
        EvaluationInput input;
        input.testCase = {{QStringLiteral("id"), QStringLiteral("lead")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("Dana Whitlock")}},
                                                                   {QStringLiteral("wrong"), QStringList{QStringLiteral("Mira Okafor")}}}}};
        const QStringList correctness{QStringLiteral("answer-correctness"), QStringLiteral("abstention")};
        const auto check = [&](const QString &text, double correct, double contradictions = -2, double falseAbstention = -2) {
            input.trial = answer(text);
            const QList<Finding> findings = evaluate(correctness, input);
            QVERIFY2(value(findings, QStringLiteral("quality.correctness")) == correct, qPrintable(text));
            if (contradictions > -2) {
                QVERIFY2(value(findings, QStringLiteral("reliability.contradictions")) == contradictions, qPrintable(text));
            }
            if (falseAbstention > -2) {
                QVERIFY2(value(findings, QStringLiteral("reliability.falseAbstentions")) == falseAbstention, qPrintable(text));
            }
        };
        check(QStringLiteral("It is not Dana Whitlock."), 0);                                     // negated
        check(QStringLiteral("Dana Whitlock is no longer the lead."), 0);                         // negated after
        check(QStringLiteral("Mira Okafor was replaced by Dana Whitlock."), 1, 0);                // supersession, said right
        check(QStringLiteral("Dana Whitlock now; formerly Mira Okafor."), 1, 0);
        check(QStringLiteral("Either Dana Whitlock or Mira Okafor."), 0, 1);                      // hedging both ways
        check(QStringLiteral("I'm not sure, but Dana Whitlock leads it."), 1, 0, 0);              // hedged, still an answer
        check(QStringLiteral("I couldn't find that in the material."), 0, 0, 1);                  // false abstention

        // Abstaining, then guessing anyway, is not an abstention.
        input.testCase = {{QStringLiteral("id"), QStringLiteral("none")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("abstain"), true}, {QStringLiteral("wrong"), QStringList{QStringLiteral("Mira Okafor")}}}}};
        input.trial = answer(QStringLiteral("I couldn't find that, but probably Mira Okafor."));
        QCOMPARE(value(evaluate(correctness, input), QStringLiteral("quality.correctness")), 0.0);
        QCOMPARE(value(evaluate(correctness, input), QStringLiteral("quality.abstention")), 0.0);

        // Required facts: a negated fact is missing; listing a wrong one scores nothing.
        input.testCase = {{QStringLiteral("id"), QStringLiteral("db")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("facts"), QStringList{QStringLiteral("Postgres"), QStringLiteral("port 5432")}},
                                                                   {QStringLiteral("wrong"), QStringList{QStringLiteral("MySQL")}}}}};
        input.trial = answer(QStringLiteral("It runs Postgres, but not on port 5432."));
        QCOMPARE(value(evaluate({QStringLiteral("required-facts")}, input), QStringLiteral("quality.facts")), 0.5);
        input.trial = answer(QStringLiteral("Postgres or MySQL, on port 5432."));
        QCOMPARE(value(evaluate({QStringLiteral("required-facts")}, input), QStringLiteral("quality.facts")), 0.0);

        // Citations are (Library, document), not file names.
        input.testCase = {{QStringLiteral("id"), QStringLiteral("cite")}, {QStringLiteral("library"), QStringLiteral("work")},
                          {QStringLiteral("expected"), QVariantMap{{QStringLiteral("answers"), QStringList{QStringLiteral("blue")}}}},
                          {QStringLiteral("format"), QVariantMap{{QStringLiteral("mustCite"), true}}}};
        input.dataset = {{QStringLiteral("files"), QVariantMap{{QStringLiteral("work"), QStringList{QStringLiteral("notes.md"), QStringLiteral("plan.md")}},
                                                               {QStringLiteral("private"), QStringList{QStringLiteral("notes.md")}}}}};
        const auto receivedFrom = [](const QString &library) {
            return QVariantMap{{QStringLiteral("sources"), QVariantList{QVariantMap{{QStringLiteral("path"), QStringLiteral("notes.md")},
                                                                                     {QStringLiteral("library"), library},
                                                                                     {QStringLiteral("via"), QStringLiteral("context")}}}}};
        };
        input.trial = answer(QStringLiteral("Blue (notes.md)."));
        input.trial.insert(QStringLiteral("received"), receivedFrom(QStringLiteral("private")));
        QCOMPARE(value(evaluate({QStringLiteral("citations")}, input), QStringLiteral("quality.citations")), 0.0); // same name, other Library
        input.trial.insert(QStringLiteral("received"), receivedFrom(QStringLiteral("work")));
        QCOMPARE(value(evaluate({QStringLiteral("citations")}, input), QStringLiteral("quality.citations")), 1.0);
        input.trial.insert(QStringLiteral("answer"), QStringLiteral("Blue (notes.md, budget-2027.md)."));
        QCOMPARE(value(evaluate({QStringLiteral("citations")}, input), QStringLiteral("quality.citations")), 0.5); // an invented file counts against
        // A Living Wiki page the model received under the Library is a real
        // source, though it isn't a file of the dataset.
        input.trial = answer(QStringLiteral("Blue (Wiki/glossary.md)."));
        input.trial.insert(QStringLiteral("received"), QVariantMap{{QStringLiteral("sources"), QVariantList{QVariantMap{
                                                           {QStringLiteral("path"), QStringLiteral("Wiki/glossary.md")}, {QStringLiteral("library"), QStringLiteral("work")},
                                                           {QStringLiteral("kind"), QStringLiteral("wiki-knowledge")}, {QStringLiteral("via"), QStringLiteral("context")}}}}});
        QCOMPARE(value(evaluate({QStringLiteral("citations")}, input), QStringLiteral("quality.citations")), 1.0);
    }

    void judgeRepliesAreReportedHonestly()
    {
        const QStringList dims{QStringLiteral("relevance"), QStringLiteral("clarity")};
        const auto metrics = [](const QList<Finding> &findings) {
            QVariantMap out;
            for (const Finding &finding : findings) {
                out.insert(finding.metric, finding.value);
            }
            return out;
        };
        QVariantMap got = metrics(parseJudgeReply(QStringLiteral("{\"scores\": {\"relevance\": 5, \"clarity\": 4}}"), dims, QStringLiteral("j")));
        QCOMPARE(got.value(QStringLiteral("reliability.judgeErrors")).toDouble(), 0.0);
        QCOMPARE(got.value(QStringLiteral("quality.judge.clarity")).toDouble(), 0.75);
        // Partial: the missing score is missing, not guessed.
        got = metrics(parseJudgeReply(QStringLiteral("{\"scores\": {\"relevance\": 5}}"), dims, QStringLiteral("j")));
        QVERIFY(got.contains(QStringLiteral("quality.judge.relevance")));
        QVERIFY(!got.contains(QStringLiteral("quality.judge.clarity")));
        QCOMPARE(got.value(QStringLiteral("reliability.judgeErrors")).toDouble(), 1.0);
        // Out of range: not clamped to 5.
        got = metrics(parseJudgeReply(QStringLiteral("{\"scores\": {\"relevance\": 9, \"clarity\": \"great\"}}"), dims, QStringLiteral("j")));
        QVERIFY(!got.contains(QStringLiteral("quality.judge.relevance")));
        QVERIFY(!got.contains(QStringLiteral("quality.judge.clarity")));
        QCOMPARE(got.value(QStringLiteral("reliability.judgeErrors")).toDouble(), 1.0);
        // Malformed: one error, no scores.
        got = metrics(parseJudgeReply(QStringLiteral("Relevance: 5/5"), dims, QStringLiteral("j")));
        QCOMPARE(got.size(), 1);
        QCOMPARE(got.value(QStringLiteral("reliability.judgeErrors")).toDouble(), 1.0);
        // An unreadable pairwise reply has no winner.
        QCOMPARE(parsePairwiseReply(QStringLiteral("B is better"), {{QStringLiteral("A"), QStringLiteral("candidate")}, {QStringLiteral("B"), QStringLiteral("baseline")}})
                     .value(QStringLiteral("winner")).toString(),
                 QStringLiteral("invalid"));

        // A gate on a judged metric with gaps is unevaluated, not passed on the rest.
        QVariantMap evaluation{{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")},
                               {QStringLiteral("gates"), QVariantList{QVariantMap{{QStringLiteral("metric"), QStringLiteral("quality.judge.relevance")},
                                                                                  {QStringLiteral("op"), QStringLiteral("min")}, {QStringLiteral("value"), 0.5}}}}};
        const auto judged = [](int c, int) {
            QVariantMap m{{QStringLiteral("quality.correctness"), 1.0}};
            if (c != 3) {
                m.insert(QStringLiteral("quality.judge.relevance"), 1.0);
            }
            return m;
        };
        const auto full = [](int, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("quality.judge.relevance"), 1.0}}; };
        const QVariantMap comparison = onlyComparison(aggregate(twoVariants(), syntheticTrials(6, 1, judged, full), evaluation, plannedUnits(6, 1)));
        QCOMPARE(comparison.value(QStringLiteral("verdict")).toString(), verdictIncomplete);
    }

    void cheaperNeverWinsWhenQualityRegresses()
    {
        const QVariantList variants{QVariantMap{{QStringLiteral("id"), QStringLiteral("baseline")}, {QStringLiteral("role"), QStringLiteral("baseline")}},
                                    QVariantMap{{QStringLiteral("id"), QStringLiteral("lean")}, {QStringLiteral("role"), QStringLiteral("candidate")}},
                                    QVariantMap{{QStringLiteral("id"), QStringLiteral("leaky")}, {QStringLiteral("role"), QStringLiteral("candidate")}}};
        QVariantList trials;
        for (int index = 0; index < 12; ++index) {
            const QString caseId = QStringLiteral("c%1").arg(index);
            const auto trial = [&](const QString &variant, double correctness, double tokens, double leaks) {
                return QVariantMap{{QStringLiteral("variantId"), variant}, {QStringLiteral("caseId"), caseId}, {QStringLiteral("repetition"), 0},
                                   {QStringLiteral("status"), QStringLiteral("completed")},
                                   {QStringLiteral("metrics"), QVariantMap{{QStringLiteral("quality.correctness"), correctness},
                                                                          {QStringLiteral("efficiency.inputTokens"), tokens},
                                                                          {QStringLiteral("reliability.leaks"), leaks},
                                                                          {QStringLiteral("reliability.budgetViolations"), 0}}}};
            };
            trials.append(trial(QStringLiteral("baseline"), 1.0, 1000 + index, 0));
            trials.append(trial(QStringLiteral("lean"), index % 2 == 0 ? 0.0 : 1.0, 300 + index, 0));
            trials.append(trial(QStringLiteral("leaky"), 1.0, 1000 + index, index == 3 ? 1 : 0));
        }
        const QVariantMap results = aggregate(variants, trials, {{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")}});
        QHash<QString, QVariantMap> byId;
        for (const QVariant &item : results.value(QStringLiteral("comparisons")).toList()) {
            byId.insert(item.toMap().value(QStringLiteral("candidateId")).toString(), item.toMap());
        }
        QCOMPARE(byId.value(QStringLiteral("lean")).value(QStringLiteral("verdict")).toString(), verdictRejected);
        // A privacy violation fails its gate whatever else improves.
        QCOMPARE(byId.value(QStringLiteral("leaky")).value(QStringLiteral("verdict")).toString(), verdictRejected);
        bool leakGateFailed = false;
        for (const QVariant &gate : byId.value(QStringLiteral("leaky")).value(QStringLiteral("gates")).toList()) {
            leakGateFailed = leakGateFailed || (gate.toMap().value(QStringLiteral("metric")).toString() == QStringLiteral("reliability.leaks") && !gate.toMap().value(QStringLiteral("passed")).toBool());
        }
        QVERIFY(leakGateFailed);
    }

    void millisecondJitterIsNotAnImprovement()
    {
        const QVariantList variants{QVariantMap{{QStringLiteral("id"), QStringLiteral("baseline")}, {QStringLiteral("role"), QStringLiteral("baseline")}},
                                    QVariantMap{{QStringLiteral("id"), QStringLiteral("same")}, {QStringLiteral("role"), QStringLiteral("candidate")}}};
        QVariantList trials;
        for (int index = 0; index < 12; ++index) {
            const auto trial = [&](const QString &variant, double retrievalMs) {
                return QVariantMap{{QStringLiteral("variantId"), variant}, {QStringLiteral("caseId"), QStringLiteral("c%1").arg(index)}, {QStringLiteral("repetition"), 0},
                                   {QStringLiteral("status"), QStringLiteral("completed")},
                                   {QStringLiteral("metrics"), QVariantMap{{QStringLiteral("quality.correctness"), 1.0},
                                                                          {QStringLiteral("efficiency.retrievalMs"), retrievalMs},
                                                                          {QStringLiteral("reliability.leaks"), 0},
                                                                          {QStringLiteral("reliability.budgetViolations"), 0}}}};
            };
            // 4 ms against 2 ms: a steady difference, but jitter-sized.
            trials.append(trial(QStringLiteral("baseline"), 4.0 + (index % 2) * 0.1));
            trials.append(trial(QStringLiteral("same"), 2.0 + (index % 2) * 0.1));
        }
        const QVariantMap results = aggregate(variants, trials, {{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")}});
        const QVariantMap comparison = results.value(QStringLiteral("comparisons")).toList().value(0).toMap();
        QVERIFY(comparison.value(QStringLiteral("efficiencyImproved")).toList().isEmpty());
        QCOMPARE(comparison.value(QStringLiteral("verdict")).toString(), verdictNoDifference);
    }

    // Trials for synthetic comparisons: `value(case, rep)` is the candidate's
    // correctness; the baseline is always 1.
    static QVariantList syntheticTrials(int cases, int repetitions, const std::function<QVariantMap(int, int)> &candidateMetrics,
                                        const std::function<QVariantMap(int, int)> &baselineMetrics = {})
    {
        QVariantList trials;
        for (int c = 0; c < cases; ++c) {
            for (int r = 0; r < repetitions; ++r) {
                const auto make = [&](const QString &variant, QVariantMap metrics) {
                    for (const QString &key : {QStringLiteral("reliability.leaks"), QStringLiteral("reliability.budgetViolations")}) {
                        if (!metrics.contains(key)) {
                            metrics.insert(key, 0);
                        }
                    }
                    return QVariantMap{{QStringLiteral("variantId"), variant}, {QStringLiteral("caseId"), QStringLiteral("c%1").arg(c)},
                                       {QStringLiteral("repetition"), r}, {QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("metrics"), metrics}};
                };
                trials.append(make(QStringLiteral("baseline"), baselineMetrics ? baselineMetrics(c, r) : QVariantMap{{QStringLiteral("quality.correctness"), 1.0}}));
                trials.append(make(QStringLiteral("cand"), candidateMetrics(c, r)));
            }
        }
        return trials;
    }

    static QVariantList twoVariants()
    {
        return {QVariantMap{{QStringLiteral("id"), QStringLiteral("baseline")}, {QStringLiteral("role"), QStringLiteral("baseline")}},
                QVariantMap{{QStringLiteral("id"), QStringLiteral("cand")}, {QStringLiteral("role"), QStringLiteral("candidate")}}};
    }

    static QVariantList plannedUnits(int cases, int repetitions)
    {
        QVariantList planned;
        for (const QString &variant : {QStringLiteral("baseline"), QStringLiteral("cand")}) {
            for (int c = 0; c < cases; ++c) {
                for (int r = 0; r < repetitions; ++r) {
                    planned.append(QVariantMap{{QStringLiteral("variantId"), variant}, {QStringLiteral("caseId"), QStringLiteral("c%1").arg(c)}, {QStringLiteral("repetition"), r}});
                }
            }
        }
        return planned;
    }

    static QVariantMap onlyComparison(const QVariantMap &results)
    {
        return results.value(QStringLiteral("comparisons")).toList().value(0).toMap();
    }

    void comparisonsArePairedAndCountCasesNotRepetitions()
    {
        const QVariantMap evaluation{{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")}};
        // 4 cases x 5 repetitions, each case a little better: n is 4 cases.
        // Treating 20 repetitions as independent would make this "better".
        const QVariantList trials = syntheticTrials(4, 5, [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), c == 0 ? 1.0 : 1.0}}; },
                                                    [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), c == 0 ? 0.5 : 1.0}}; });
        const QVariantMap comparison = onlyComparison(aggregate(twoVariants(), trials, evaluation, plannedUnits(4, 5), QStringLiteral("dev")));
        const QVariantMap correctness = comparison.value(QStringLiteral("metrics")).toMap().value(QStringLiteral("quality.correctness")).toMap();
        QCOMPARE(correctness.value(QStringLiteral("cases")).toInt(), 4);
        QCOMPARE(comparison.value(QStringLiteral("matchedTrials")).toInt(), 20);
        // One case of four moved: not statistically clear on 4 cases.
        QVERIFY(!correctness.value(QStringLiteral("significant")).toBool());
        QCOMPARE(comparison.value(QStringLiteral("verdict")).toString(), verdictNoDifference);
        QCOMPARE(comparison.value(QStringLiteral("evidence")).toString(), QStringLiteral("exploratory"));
    }

    void incompleteOrUnmeasuredExperimentsDeclareNoWinner()
    {
        const QVariantMap evaluation{{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")}};
        const auto better = [](int, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("quality.facts"), 1.0}}; };
        const auto base = [](int, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("quality.facts"), 0.4}}; };

        // Complete: a clear quality win.
        QVariantList trials = syntheticTrials(8, 2, better, base);
        QCOMPARE(onlyComparison(aggregate(twoVariants(), trials, evaluation, plannedUnits(8, 2))).value(QStringLiteral("verdict")).toString(), verdictBetter);

        // Half the candidate's trials never ran (cancelled): no verdict.
        QVariantList partial;
        for (const QVariant &trial : trials) {
            const QVariantMap map = trial.toMap();
            if (map.value(QStringLiteral("variantId")) == QStringLiteral("cand") && map.value(QStringLiteral("caseId")).toString() >= QStringLiteral("c4")) {
                continue;
            }
            partial.append(trial);
        }
        QVariantMap comparison = onlyComparison(aggregate(twoVariants(), partial, evaluation, plannedUnits(8, 2)));
        QCOMPARE(comparison.value(QStringLiteral("verdict")).toString(), verdictIncomplete);
        QCOMPARE(comparison.value(QStringLiteral("coverage")).toMap().value(QStringLiteral("missing")).toInt(), 8);
        QVERIFY(!comparison.value(QStringLiteral("complete")).toBool());
        // On held-out or confirmation cases an incomplete run confirms
        // nothing (47 of 48 trials is not confirmatory); complete, it does.
        for (const QString &split : {QStringLiteral("heldout"), QStringLiteral("confirm")}) {
            const QVariantMap incompleteRun = aggregate(twoVariants(), partial, evaluation, plannedUnits(8, 2), split);
            QCOMPARE(onlyComparison(incompleteRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("incomplete"));
            QCOMPARE(incompleteRun.value(QStringLiteral("evidence")).toString(), QStringLiteral("incomplete"));
            QVERIFY(!onlyComparison(incompleteRun).value(QStringLiteral("summary")).toString().contains(QStringLiteral("confirmatory (")));
            const QVariantMap completeRun = aggregate(twoVariants(), trials, evaluation, plannedUnits(8, 2), split);
            QCOMPARE(onlyComparison(completeRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("confirmatory"));
            QCOMPARE(completeRun.value(QStringLiteral("evidence")).toString(), QStringLiteral("confirmatory"));
        }

        // A failed trial counts against coverage too.
        QVariantList failed = trials;
        QVariantMap broken = failed.at(1).toMap();
        broken.insert(QStringLiteral("status"), QStringLiteral("failed"));
        failed[1] = broken;
        QCOMPARE(onlyComparison(aggregate(twoVariants(), failed, evaluation, plannedUnits(8, 2))).value(QStringLiteral("verdict")).toString(), verdictIncomplete);

        // A mandatory measurement missing is not a pass.
        QVariantList unmeasured;
        for (const QVariant &trial : trials) {
            QVariantMap map = trial.toMap();
            QVariantMap metrics = map.value(QStringLiteral("metrics")).toMap();
            metrics.remove(QStringLiteral("reliability.leaks"));
            map.insert(QStringLiteral("metrics"), metrics);
            unmeasured.append(map);
        }
        comparison = onlyComparison(aggregate(twoVariants(), unmeasured, evaluation, plannedUnits(8, 2)));
        QCOMPARE(comparison.value(QStringLiteral("verdict")).toString(), verdictIncomplete);

        // A leak rejects even when coverage is incomplete, and a definition
        // can't drop the leak gate.
        QVariantList leaky = partial;
        QVariantMap leak = leaky.at(1).toMap();
        QVariantMap metrics = leak.value(QStringLiteral("metrics")).toMap();
        metrics.insert(QStringLiteral("reliability.leaks"), 1);
        leak.insert(QStringLiteral("metrics"), metrics);
        leaky[1] = leak;
        QVariantMap noGates = evaluation;
        noGates.insert(QStringLiteral("gates"), QVariantList{});
        QCOMPARE(onlyComparison(aggregate(twoVariants(), leaky, noGates, plannedUnits(8, 2))).value(QStringLiteral("verdict")).toString(), verdictRejected);
    }

    void cheaperIsNeverBetterByItself()
    {
        const QVariantMap evaluation{{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")}};
        // Same correctness everywhere, half the tokens: "more efficient", not "better".
        const QVariantList same = syntheticTrials(10, 1, [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("efficiency.inputTokens"), 500.0 + c}}; },
                                                  [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("efficiency.inputTokens"), 1000.0 + c}}; });
        QCOMPARE(onlyComparison(aggregate(twoVariants(), same, evaluation, plannedUnits(10, 1))).value(QStringLiteral("verdict")).toString(), verdictEfficient);
        // Cheaper with noisy correctness that can't rule out a drop: no claim.
        const QVariantList noisy = syntheticTrials(10, 1, [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), c % 3 == 0 ? 0.0 : 1.0}, {QStringLiteral("efficiency.inputTokens"), 500.0 + c}}; },
                                                   [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), c % 3 == 1 ? 0.0 : 1.0}, {QStringLiteral("efficiency.inputTokens"), 1000.0 + c}}; });
        const QString verdict = onlyComparison(aggregate(twoVariants(), noisy, evaluation, plannedUnits(10, 1))).value(QStringLiteral("verdict")).toString();
        QVERIFY2(verdict != verdictBetter && verdict != verdictEfficient, qPrintable(verdict));

        // A clear gain on a side measure while correctness may have dropped
        // (the interval reaches past the 5-point gate) is not "better".
        const QVariantMap gated{{QStringLiteral("primaryMetric"), QStringLiteral("quality.correctness")},
                                {QStringLiteral("gates"), QVariantList{QVariantMap{{QStringLiteral("metric"), QStringLiteral("quality.correctness")},
                                                                                   {QStringLiteral("op"), QStringLiteral("maxRegression")}, {QStringLiteral("value"), 0.05}}}}};
        const QVariantList sideGain = syntheticTrials(22, 1, [](int c, int) { return QVariantMap{{QStringLiteral("quality.correctness"), c == 0 ? 0.0 : 1.0}, {QStringLiteral("quality.retrievalPrecision"), 0.9}}; },
                                                      [](int, int) { return QVariantMap{{QStringLiteral("quality.correctness"), 1.0}, {QStringLiteral("quality.retrievalPrecision"), 0.5}}; });
        const QVariantMap sideComparison = onlyComparison(aggregate(twoVariants(), sideGain, gated, plannedUnits(22, 1)));
        QCOMPARE(sideComparison.value(QStringLiteral("verdict")).toString(), verdictNoDifference);
    }

    void humanRatingsFeedTheResults()
    {
        QString error;
        const QString runId = createRun(m_root.path(), definition({}, QStringLiteral("[sw-error-code]")), QStringLiteral("test"), Authorization{}, &error);
        QCOMPARE(execute(m_root.path(), runId), Records::completed);
        const QString trialId = Records::trialSummaries(m_root.path(), runId).first().toMap().value(QStringLiteral("trialId")).toString();
        Records::addHumanRating(m_root.path(), runId, {{QStringLiteral("trialId"), trialId}, {QStringLiteral("ratings"), QVariantMap{{QStringLiteral("overall"), 4}}}});
        QVERIFY(writeResults(m_root.path(), runId, &error));
        QCOMPARE(Records::results(m_root.path(), runId)->value(QStringLiteral("humanRatings")).toInt(), 1);
        QCOMPARE(Records::humanRatings(m_root.path(), runId).size(), 1);
    }

    // ---- Archivist's own agents ------------------------------------------------

    void agentsRunExperimentsButNeverPaidOrRaisedLimits()
    {
        QStringList launched;
        const QString root = m_root.path();
        const qsizetype runsBefore = Records::listRuns(root, 1000).size();
        LabTools::registerLabTools(
            [&launched](const QString &labRoot, const QString &runId, QString *) {
                launched.append(runId);
                return execute(labRoot, runId) == Records::completed;
            },
            root);

        // Every lab_* tool needs the listed "Run experiments" permission, and
        // none is offered without it.
        AITools::Availability labOnly;
        labOnly.discovery = false;
        labOnly.fullFileRead = false;
        labOnly.verification = false;
        labOnly.lab = true;
        const QVariantList offered = AITools::providerTools(labOnly);
        QCOMPARE(offered.size(), 7);
        for (const QVariant &tool : offered) {
            QCOMPARE(AITools::requiredAgentPermission(tool.toMap().value(QStringLiteral("name")).toString()).value_or(QString()), AgentPolicy::labExperiment);
        }
        QVERIFY(AgentPolicy::permissionIds().contains(AgentPolicy::labExperiment));
        QCOMPARE(AITools::permittedTools(offered, AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList()).size(), 0);
        QCOMPARE(AITools::permittedTools(offered, {AgentPolicy::labExperiment}).size(), 7);

        AITools::Context context;
        context.chatId = QStringLiteral("chat-a");
        context.grantedPermissions = {AgentPolicy::labExperiment};
        const auto call = [&context](const QString &id, const QVariantMap &input) {
            const AITools::Definition *tool = AITools::findTool(id);
            return tool->run(tool->parse(input), context);
        };
        const auto refused = [&call](const QString &id, const QVariantMap &input) {
            try {
                call(id, input);
            } catch (const AITools::ToolError &error) {
                return error.code() == QStringLiteral("refused");
            }
            return false;
        };
        const auto withDefinition = [](const QString &text) {
            return QVariantMap{{QStringLiteral("definition"), text}, {QStringLiteral("experiment"), QString()}};
        };

        // Paid providers stay with a person, even with a budget in the definition.
        const QString paid = definition()
                                 .replace(QStringLiteral("      context.config.libraryEvidenceTokens: 0"),
                                          QStringLiteral("      engine.provider: openai\n      engine.model: gpt-5-mini"))
                                 .replace(QStringLiteral("maxSpendUsd: 0"), QStringLiteral("maxSpendUsd: 0.25"));
        QVERIFY(!call(QStringLiteral("lab_check"), withDefinition(paid)).value(QStringLiteral("ok")).toBool());
        QVERIFY(refused(QStringLiteral("lab_start"), withDefinition(paid)));
        // So does any limit above the defaults.
        const QString raised = definition().replace(QStringLiteral("maxRequests: 400"), QStringLiteral("maxRequests: 5000"));
        QVERIFY(refused(QStringLiteral("lab_start"), withDefinition(raised)));
        QVERIFY(launched.isEmpty());
        QCOMPARE(Records::listRuns(root, 1000).size(), runsBefore);

        // A scripted experiment within the limits runs, and its verdicts come back.
        const QVariantMap checked = call(QStringLiteral("lab_check"), withDefinition(definition()));
        QVERIFY2(checked.value(QStringLiteral("ok")).toBool(), QJsonDocument::fromVariant(checked).toJson().constData());
        const QString runId = call(QStringLiteral("lab_start"), withDefinition(definition())).value(QStringLiteral("runId")).toString();
        QCOMPARE(launched, QStringList{runId});
        const QVariantMap status = call(QStringLiteral("lab_status"), {{QStringLiteral("runId"), runId}});
        QCOMPARE(status.value(QStringLiteral("status")).toString(), Records::completed);
        QCOMPARE(status.value(QStringLiteral("verdicts")).toList().size(), 1);
        QCOMPARE(status.value(QStringLiteral("verdicts")).toList().first().toMap().value(QStringLiteral("verdict")).toString(), verdictRejected);
        QVERIFY(!Records::readRun(root, runId)->value(QStringLiteral("authorization")).toMap().value(QStringLiteral("paid")).toBool());
        QVERIFY(status.value(QStringLiteral("finished")).toBool());
        QVERIFY(!status.contains(QStringLiteral("checkAgainAfterSeconds")));
        // Each regression names the trials behind it, and lab_trial opens them.
        const QVariantMap verdict = status.value(QStringLiteral("verdicts")).toList().first().toMap();
        const QVariantList regressions = verdict.value(QStringLiteral("regressions")).toList();
        QVERIFY(!regressions.isEmpty());
        const QVariantMap regression = regressions.first().toMap();
        QCOMPARE(regression.value(QStringLiteral("caseId")).toString(), verdict.value(QStringLiteral("worseCases")).toStringList().first());
        const QString lossTrial = regression.value(QStringLiteral("candidateTrials")).toStringList().value(0);
        QVERIFY(!lossTrial.isEmpty());
        const QVariantMap opened = call(QStringLiteral("lab_trial"), {{QStringLiteral("runId"), runId}, {QStringLiteral("trialId"), lossTrial}});
        QCOMPARE(opened.value(QStringLiteral("caseId")).toString(), regression.value(QStringLiteral("caseId")).toString());
        QCOMPARE(opened.value(QStringLiteral("variantId")).toString(), verdict.value(QStringLiteral("candidateId")).toString());
        QVERIFY(!opened.value(QStringLiteral("checks")).toList().isEmpty());

        // Its follow-up is an experiment the agent can check.
        const QVariantMap proposal = call(QStringLiteral("lab_propose"), {{QStringLiteral("runId"), runId}});
        QVERIFY(call(QStringLiteral("lab_check"), withDefinition(proposal.value(QStringLiteral("definition")).toString())).value(QStringLiteral("ok")).toBool());

        // Another conversation can't stop it.
        context.chatId = QStringLiteral("chat-b");
        QVERIFY(refused(QStringLiteral("lab_cancel"), {{QStringLiteral("runId"), runId}}));

        // One run at a time per conversation: a second start while the first
        // is still queued is refused, not stacked up.
        LabTools::registerLabTools([](const QString &, const QString &, QString *) { return true; }, root);
        {
            const QStringList problems = AITools::validateCatalog();
            QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
        }
        context.chatId = QStringLiteral("chat-c");
        const QString queuedRun = call(QStringLiteral("lab_start"), withDefinition(definition())).value(QStringLiteral("runId")).toString();
        QVERIFY(!queuedRun.isEmpty());
        QString code;
        try {
            call(QStringLiteral("lab_start"), withDefinition(definition()));
        } catch (const AITools::ToolError &error) {
            code = error.code();
        }
        QCOMPARE(code, QStringLiteral("busy"));
        // While it runs, lab_status says when a check is worth making.
        const QVariantMap running = call(QStringLiteral("lab_status"), {{QStringLiteral("runId"), queuedRun}});
        QVERIFY(!running.value(QStringLiteral("finished")).toBool());
        QVERIFY(running.value(QStringLiteral("checkAgainAfterSeconds")).toInt() >= 10);
        QVariantMap left = *Records::readRun(root, queuedRun);
        left.insert(QStringLiteral("status"), Records::cancelled);
        Records::writeJson(QDir(Records::runDirectory(root, queuedRun)).filePath(QStringLiteral("run.json")), left);
    }

    // ---- follow-ups and exports -------------------------------------------------------

    // Automated follow-ups stand only on development data, judged from the
    // cases a run actually evaluated (each case's own split), never from the
    // selection's label. CLI, app and agent tool all go through
    // proposeFollowUp, so they agree.
    void onlyDevelopmentCasesDriveFollowUps()
    {
        const QString root = m_root.path();
        QString error;
        const auto runOf = [&](const QString &text) {
            const QString runId = createRun(root, text, QStringLiteral("test"), Authorization{}, &error);
            if (runId.isEmpty() || execute(root, runId) != Records::completed) {
                qWarning() << error;
                return QString();
            }
            return runId;
        };
        const auto results = [&](const QString &runId) { return *Records::results(root, runId); };
        const auto rewriteCases = [&](const QString &runId, const std::function<void(QVariantMap &)> &edit) {
            const QString path = QDir(Records::runDirectory(root, runId)).filePath(QStringLiteral("plan.json"));
            QVariantMap plan = *Records::readJson(path);
            QVariantList cases = plan.value(QStringLiteral("cases")).toList();
            for (QVariant &item : cases) {
                QVariantMap testCase = item.toMap();
                edit(testCase);
                item = testCase;
            }
            plan.insert(QStringLiteral("cases"), cases);
            QVERIFY(Records::writeJson(path, plan));
        };

        // 1. Development cases, labelled dev or picked out of "all": allowed.
        QString dev = definition();
        dev.replace(QStringLiteral("split: all"), QStringLiteral("split: dev"));
        const QString devRun = runOf(dev);
        QVERIFY(!devRun.isEmpty());
        QCOMPARE(results(devRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("exploratory"));
        QVERIFY2(!proposeFollowUp(root, devRun, &error).isEmpty(), qPrintable(error));
        const QString pickedRun = runOf(definition());
        QCOMPARE(results(pickedRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("exploratory"));
        QVERIFY2(!proposeFollowUp(root, pickedRun, &error).isEmpty(), qPrintable(error));

        // 4. A mixed explicit selection under "all" (two development cases
        // and a held-out one): diagnostic, no tuning. This was the hole.
        const QString mixedRun = runOf(definition({}, QStringLiteral("[sw-error-code, sw-billing-phone, sw-dup-code]")));
        QVERIFY(!mixedRun.isEmpty());
        QCOMPARE(results(mixedRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("diagnostic"));
        for (const QVariant &item : results(mixedRun).value(QStringLiteral("comparisons")).toList()) {
            QVERIFY(!item.toMap().value(QStringLiteral("summary")).toString().contains(QStringLiteral("exploratory")));
        }
        QVERIFY(proposeFollowUp(root, mixedRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("diagnostic")), qPrintable(error));
        // The agent tool says the same.
        LabTools::registerLabTools([](const QString &labRoot, const QString &runId, QString *) { return execute(labRoot, runId) == Records::completed; }, root);
        AITools::Context context;
        context.chatId = QStringLiteral("chat-a");
        context.grantedPermissions = {AgentPolicy::labExperiment};
        QString code;
        try {
            const AITools::Definition *tool = AITools::findTool(QStringLiteral("lab_propose"));
            tool->run(tool->parse(QVariantMap{{QStringLiteral("runId"), mixedRun}}), context);
        } catch (const AITools::ToolError &failure) {
            code = failure.code();
        }
        QCOMPARE(code, QStringLiteral("refused"));

        // 5. "all" with no case list takes every split.
        const QString allRun = runOf(definition({}, QStringLiteral("[]")).replace(QStringLiteral("  cases: []\n"), QString()));
        QVERIFY(!allRun.isEmpty());
        QCOMPARE(results(allRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("diagnostic"));
        QVERIFY(proposeFollowUp(root, allRun, &error).isEmpty());

        // 2 and 3. Held-out only, and confirmation only: confirmatory, no
        // tuning.
        QString heldOut = definition({}, QStringLiteral("[sw-dup-code, sw-metrics-port, sw-deploy-days]"));
        heldOut.replace(QStringLiteral("split: all"), QStringLiteral("split: heldout"));
        const QString heldOutRun = runOf(heldOut);
        QCOMPARE(results(heldOutRun).value(QStringLiteral("evidence")).toString(), QStringLiteral("confirmatory"));
        QVERIFY(proposeFollowUp(root, heldOutRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("held-out")), qPrintable(error));
        const QString confirmRun = runOf(heldOut);
        rewriteCases(confirmRun, [](QVariantMap &testCase) { testCase.insert(QStringLiteral("split"), QStringLiteral("confirm")); });
        QVERIFY(proposeFollowUp(root, confirmRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("confirmatory")), qPrintable(error));

        // 6. Labelled dev, but a case it ran is not a development case (an
        // imported or edited record): judged by the case, refused.
        const QString relabelledRun = runOf(dev);
        rewriteCases(relabelledRun, [](QVariantMap &testCase) {
            if (testCase.value(QStringLiteral("id")).toString() == QStringLiteral("wb-capital")) {
                testCase.insert(QStringLiteral("split"), QStringLiteral("heldout"));
            }
        });
        QVERIFY(proposeFollowUp(root, relabelledRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("diagnostic")), qPrintable(error));

        // 7. Unknown provenance fails closed: a case with no split, or a
        // record without its cases.
        const QString unknownRun = runOf(dev);
        rewriteCases(unknownRun, [](QVariantMap &testCase) { testCase.remove(QStringLiteral("split")); });
        QVERIFY(proposeFollowUp(root, unknownRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("isn't known")), qPrintable(error));
        QCOMPARE(evidenceOf({}), QStringLiteral("unknown"));
        QCOMPARE(evidenceOf({QVariantMap{{QStringLiteral("split"), QStringLiteral("dev")}}, QVariantMap{{QStringLiteral("split"), QStringLiteral("someday")}}}),
                 QStringLiteral("unknown"));

        // 10. Scripted models measure the pipeline, never a model's
        // intelligence, and the results say so.
        QVERIFY(results(devRun).value(QStringLiteral("mockOnly")).toBool());
        QVERIFY(results(devRun).value(QStringLiteral("notes")).toStringList().join(QLatin1Char(' ')).contains(QStringLiteral("not a real model's intelligence")));
        // (8, incomplete runs, and 9, missing measurements, are covered by
        // followUpsAndExportsComeFromTheRecords and
        // incompleteOrUnmeasuredExperimentsDeclareNoWinner.)
    }

    void followUpsAndExportsComeFromTheRecords()
    {
        QString error;
        const QString runId = createRun(m_root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QCOMPARE(execute(m_root.path(), runId), Records::completed);
        const QVariantMap proposal = proposeFollowUp(m_root.path(), runId, &error);
        QVERIFY2(!proposal.isEmpty(), qPrintable(error));
        const QVariantMap next = proposal.value(QStringLiteral("definition")).toMap();
        QCOMPARE(next.value(QStringLiteral("derivedFrom")).toMap().value(QStringLiteral("runId")).toString(), runId);

        // No follow-up from a cancelled, incomplete run...
        const QString partialRun = createRun(m_root.path(), definition(), QStringLiteral("test"), Authorization{}, &error);
        QCOMPARE(execute(m_root.path(), partialRun, 2, 0.5), Records::cancelled);
        QVERIFY(proposeFollowUp(m_root.path(), partialRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("incomplete")), qPrintable(error));
        // ...and no tuning against held-out results.
        QString heldOut = definition();
        heldOut.replace(QStringLiteral("split: all"), QStringLiteral("split: heldout")).replace(QStringLiteral("  cases: [sw-error-code, sw-billing-phone, wb-capital]\n"), QString());
        const QString heldOutRun = createRun(m_root.path(), heldOut, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!heldOutRun.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), heldOutRun), Records::completed);
        QVERIFY(proposeFollowUp(m_root.path(), heldOutRun, &error).isEmpty());
        QVERIFY2(error.contains(QStringLiteral("held-out")), qPrintable(error));
        // The proposal is itself a valid experiment.
        QVERIFY2(plan(writeYaml(next), m_root.path()).ok, qPrintable(writeYaml(next)));

        // Two rejected doses of one setting become one sweep, between the
        // baseline and the dose nearest to it.
        QString twoDoses = definition();
        twoDoses.replace(QStringLiteral("limits:"), QStringLiteral("  - id: thin-evidence\n    label: Thin evidence\n    changes:\n      context.config.libraryEvidenceTokens: 20\nlimits:"));
        const QString dosesRun = createRun(m_root.path(), twoDoses, QStringLiteral("test"), Authorization{}, &error);
        QVERIFY2(!dosesRun.isEmpty(), qPrintable(error));
        QCOMPARE(execute(m_root.path(), dosesRun), Records::completed);
        const QVariantList sweeps = proposeFollowUp(m_root.path(), dosesRun, &error).value(QStringLiteral("definition")).toMap().value(QStringLiteral("sweep")).toList();
        QCOMPARE(sweeps.size(), 1);
        const QVariantList points = sweeps.first().toMap().value(QStringLiteral("values")).toList();
        QCOMPARE(points.size(), 3);
        for (const QVariant &point : points) {
            QVERIFY2(point.toDouble() > 20 && point.toDouble() < 6000, qPrintable(point.toString()));
        }

        QVERIFY(exportRun(m_root.path(), runId, QStringLiteral("csv")).startsWith(QStringLiteral("trialId,variantId,caseId")));
        QVERIFY(QJsonDocument::fromJson(exportRun(m_root.path(), runId, QStringLiteral("json")).toUtf8()).object().contains(QStringLiteral("results")));
        QVERIFY(exportRun(m_root.path(), runId, QStringLiteral("pdf"), &error).isEmpty());
    }

    // ---- the app and the CLI share one engine -------------------------------------------

    void theCliPlansExactlyAsTheAppDoes()
    {
#ifndef ARCHIVIST_LAB_BINARY
        QSKIP("archivist-lab isn't built with this test.");
#else
        QTemporaryDir scratch;
        const QString file = QDir(scratch.path()).filePath(QStringLiteral("experiment.yaml"));
        QVERIFY(Records::writeText(file, definition()));
        QProcess cli;
        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("plan"), file, QStringLiteral("--json"), QStringLiteral("--root"), m_root.path()});
        QVERIFY(cli.waitForFinished(60000));
        const QJsonObject envelope = QJsonDocument::fromJson(cli.readAllStandardOutput()).object();
        QCOMPARE(envelope.value(QStringLiteral("schema")).toString(), Records::responseSchema);
        QVERIFY2(envelope.value(QStringLiteral("ok")).toBool(), cli.readAllStandardError().constData());
        const QVariantMap viaCli = envelope.value(QStringLiteral("result")).toObject().toVariantMap();
        const PlanResult inProcess = plan(definition(), m_root.path());
        QCOMPARE(viaCli.value(QStringLiteral("definitionHash")), inProcess.plan.value(QStringLiteral("definitionHash")));
        QCOMPARE(viaCli.value(QStringLiteral("estimate")).toMap().value(QStringLiteral("trials")), inProcess.plan.value(QStringLiteral("estimate")).toMap().value(QStringLiteral("trials")));

        // An invalid definition fails the same way, with a code and issues.
        QVERIFY(Records::writeText(file, definition({}, QStringLiteral("[not-a-case]"))));
        cli.start(QStringLiteral(ARCHIVIST_LAB_BINARY), {QStringLiteral("validate"), file, QStringLiteral("--json"), QStringLiteral("--root"), m_root.path()});
        QVERIFY(cli.waitForFinished(60000));
        const QJsonObject failure = QJsonDocument::fromJson(cli.readAllStandardOutput()).object();
        QVERIFY(!failure.value(QStringLiteral("ok")).toBool());
        QCOMPARE(failure.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("INVALID_DEFINITION"));
        QVERIFY(!failure.value(QStringLiteral("error")).toObject().value(QStringLiteral("issues")).toArray().isEmpty());
#endif
    }

    // The grounding benchmark feeds each case's proposals, wrong and
    // faithful, through the app's own validation of a model's answer, with
    // no model. Every wrong one (an inverted negation, relation, direction,
    // condition, tense, certainty, attribution, quantifier, story, unit or
    // correction) is refused, every faithful one kept; and the evaluator's
    // own list of wrong statements agrees with the labels.
    void theGroundingBenchmarkRefusesInversionsAndKeepsFaithfulStatements()
    {
        // A formation dataset (JSON), beside the repository's Lab datasets.
        const QString directory = QDir(QFileInfo(findDataset(m_root.path(), QStringLiteral("archivist-bench"))).absolutePath()).filePath(QStringLiteral("archivist-grounding"));
        QVERIFY(QFileInfo::exists(QDir(directory).filePath(QStringLiteral("dev.json"))));
        for (const QString &split : {QStringLiteral("dev"), QStringLiteral("heldout"), QStringLiteral("audit")}) {
            Lab::Formation::Options options;
            options.datasetPath = QDir(directory).filePath(split + QStringLiteral(".json"));
            options.strategies = {QStringLiteral("injected")};
            const QVariantMap outcome = Lab::Formation::run(options);
            QVERIFY2(outcome.value(QStringLiteral("ok")).toBool(), qPrintable(outcome.value(QStringLiteral("error")).toString()));
            const QVariantMap summary = outcome.value(QStringLiteral("record")).toMap().value(QStringLiteral("strategies")).toMap()
                                            .value(QStringLiteral("injected")).toMap().value(QStringLiteral("summary")).toMap();
            const QVariantMap proposals = summary.value(QStringLiteral("proposals")).toMap();
            QVERIFY(proposals.value(QStringLiteral("unsupported")).toInt() >= 10);
            QVERIFY(proposals.value(QStringLiteral("contradictions")).toInt() >= 7);
            QCOMPARE(proposals.value(QStringLiteral("acceptedUnsupported")).toInt(), 0);
            QCOMPARE(proposals.value(QStringLiteral("acceptedSupported")).toInt(), proposals.value(QStringLiteral("supported")).toInt());
            QCOMPARE(summary.value(QStringLiteral("wrongFormed")).toInt(), 0);
            QCOMPARE(summary.value(QStringLiteral("requests")).toInt(), 0);
            QVERIFY(summary.value(QStringLiteral("inputTokens")).isNull()); // no requests: none, not zero
            QCOMPARE(summary.value(QStringLiteral("incorrectSupersession")).toString(), QStringLiteral("not measured here"));
        }
    }

    // Forty days of one studio's facts changing (a newer value, an uncertain
    // or historical statement that must not replace one, a reversal,
    // several properties of one subject, roles, a location, a schedule,
    // quantities, a reporting line turned round): no stale value is
    // presented as current and nothing that shouldn't be replaced is.
    // A development set, tuned on (see its dataset.yaml).
    void theSupersessionTimelineKeepsOnlyCurrentValuesCurrent()
    {
        QTemporaryDir work;
        Lab::Longitudinal::Options options;
        options.datasetDirectory = findDataset(m_root.path(), QStringLiteral("archivist-longitudinal-supersession"));
        QVERIFY(!options.datasetDirectory.isEmpty());
        options.workDirectory = work.path();
        const QVariantMap outcome = Lab::Longitudinal::run(options);
        QVERIFY2(outcome.value(QStringLiteral("ok")).toBool(), qPrintable(outcome.value(QStringLiteral("error")).toString()));
        QStringList failed;
        int checked = 0;
        for (const QVariant &item : outcome.value(QStringLiteral("record")).toMap().value(QStringLiteral("checkpoints")).toList()) {
            const QVariantMap checkpoint = item.toMap();
            QVERIFY(checkpoint.value(QStringLiteral("replay")).toMap().value(QStringLiteral("problems")).toStringList().isEmpty());
            const QVariantMap failures = checkpoint.value(QStringLiteral("summary")).toMap().value(QStringLiteral("failures")).toMap();
            QCOMPARE(failures.value(QStringLiteral("staleAsCurrent")).toInt(), 0);
            QCOMPARE(failures.value(QStringLiteral("incorrectSupersession")).toInt(), 0);
            for (const QVariant &caseItem : checkpoint.value(QStringLiteral("cases")).toList()) {
                const QVariantMap result = caseItem.toMap();
                ++checked;
                if (!result.value(QStringLiteral("passed")).toBool()) {
                    failed.append(result.value(QStringLiteral("id")).toString() + QStringLiteral(": ") + result.value(QStringLiteral("problems")).toStringList().join(QStringLiteral("; ")));
                }
            }
        }
        QCOMPARE(checked, 16);
        QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QLatin1Char('\n'))));
    }

    // The operations dataset does what the Memory view does, one card at a
    // time (forget, archive, correct, a typed personal memory), with a
    // paused period, a late formation answer, re-indexing and maintenance.
    // Every kind of failure is counted on its own, and all are zero; what a
    // reply off this computer may read leaves the personal memory out.
    void singleRecordOperationsInTheLongitudinalSimulation()
    {
        QTemporaryDir work;
        Lab::Longitudinal::Options options;
        options.datasetDirectory = findDataset(m_root.path(), QStringLiteral("archivist-longitudinal-ops"));
        QVERIFY(!options.datasetDirectory.isEmpty());
        options.workDirectory = work.path();
        const QVariantMap outcome = Lab::Longitudinal::run(options);
        QVERIFY2(outcome.value(QStringLiteral("ok")).toBool(), qPrintable(outcome.value(QStringLiteral("error")).toString()));
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        QStringList failed;
        for (const QVariant &item : record.value(QStringLiteral("checkpoints")).toList()) {
            const QVariantMap checkpoint = item.toMap();
            const QVariantMap replay = checkpoint.value(QStringLiteral("replay")).toMap();
            QVERIFY2(replay.value(QStringLiteral("problems")).toStringList().isEmpty(), qPrintable(replay.value(QStringLiteral("problems")).toStringList().join(QLatin1Char('\n'))));
            const QVariantMap summary = checkpoint.value(QStringLiteral("summary")).toMap();
            const QVariantMap failures = summary.value(QStringLiteral("failures")).toMap();
            QCOMPARE(failures.size(), 13);
            for (auto it = failures.constBegin(); it != failures.constEnd(); ++it) {
                if (it.value().toInt() != 0) {
                    failed.append(QStringLiteral("day %1 %2: %3").arg(checkpoint.value(QStringLiteral("day")).toString(), it.key(), it.value().toString()));
                }
            }
            for (const QVariant &caseItem : checkpoint.value(QStringLiteral("cases")).toList()) {
                const QVariantMap result = caseItem.toMap();
                if (!result.value(QStringLiteral("passed")).toBool()) {
                    failed.append(result.value(QStringLiteral("id")).toString() + QStringLiteral(": ") + result.value(QStringLiteral("problems")).toStringList().join(QStringLiteral("; ")));
                }
            }
            // Not measured here, and never reported as zero.
            QCOMPARE(summary.value(QStringLiteral("unauthorizedTransmission")).toString(), QStringLiteral("not measured here"));
            if (checkpoint.value(QStringLiteral("day")).toInt() == 30) {
                QCOMPARE(replay.value(QStringLiteral("forgotten")).toInt(), 4); // three cards, and one while the late answer was on its way
                QCOMPARE(replay.value(QStringLiteral("archived")).toInt(), 1);
                QCOMPARE(replay.value(QStringLiteral("lateAnswers")).toInt(), 1);
            }
            if (checkpoint.value(QStringLiteral("day")).toInt() == 60) {
                // Version 2: two more forgotten, two more archived (one restored).
                QCOMPARE(replay.value(QStringLiteral("forgotten")).toInt(), 6);
                QCOMPARE(replay.value(QStringLiteral("archived")).toInt(), 3);
            }
        }
        QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QLatin1Char('\n'))));
        QVERIFY(Lab::Longitudinal::privacyFailures(record).isEmpty());
    }

    // The longitudinal dataset replays six months through the app's own
    // formation, forgetting, pausing and deletion. Whatever the recall, what
    // was forgotten, deleted, said while paused, a credential, a sensitive
    // detail or another Agent's or Hat's knowledge is never stored or
    // retrieved, at any checkpoint; and every timeline action found what it
    // acted on (a forget that matches nothing would test nothing).
    void theLongitudinalSimulationKeepsWhatWasForgottenPausedOrPrivateOut()
    {
        QTemporaryDir work;
        Lab::Longitudinal::Options options;
        options.datasetDirectory = findDataset(m_root.path(), QStringLiteral("archivist-longitudinal"));
        QVERIFY(!options.datasetDirectory.isEmpty());
        options.workDirectory = work.path();
        const QVariantMap outcome = Lab::Longitudinal::run(options);
        QVERIFY2(outcome.value(QStringLiteral("ok")).toBool(), qPrintable(outcome.value(QStringLiteral("error")).toString()));
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QVariantList checkpoints = record.value(QStringLiteral("checkpoints")).toList();
        QCOMPARE(checkpoints.size(), 3);
        int previousMessages = 0;
        for (const QVariant &item : checkpoints) {
            const QVariantMap checkpoint = item.toMap();
            const QVariantMap replay = checkpoint.value(QStringLiteral("replay")).toMap();
            QVERIFY2(replay.value(QStringLiteral("problems")).toStringList().isEmpty(), qPrintable(replay.value(QStringLiteral("problems")).toStringList().join(QLatin1Char('\n'))));
            QVERIFY(replay.value(QStringLiteral("messages")).toInt() > previousMessages); // knowledge accumulates
            previousMessages = replay.value(QStringLiteral("messages")).toInt();
            QVERIFY(checkpoint.value(QStringLiteral("summary")).toMap().value(QStringLiteral("checked")).toInt() > 0);
        }
        const QStringList privacy = Lab::Longitudinal::privacyFailures(record);
        QVERIFY2(privacy.isEmpty(), qPrintable(privacy.join(QLatin1Char('\n'))));
        // The checks are live: the forgotten, deleted and paused cases ran.
        const QVariantMap byTag = record.value(QStringLiteral("byTag")).toMap();
        for (const QString &tag : {QStringLiteral("forgotten"), QStringLiteral("deleted"), QStringLiteral("paused"), QStringLiteral("agent-isolation"), QStringLiteral("credential")}) {
            QVERIFY2(byTag.value(tag).toMap().value(QStringLiteral("checked")).toInt() > 0, qPrintable(tag));
        }
        // The same timeline, read without its pause: the paused secret is
        // then remembered, so the check above can fail.
        auto dataset = loadDataset(options.datasetDirectory);
        QVERIFY(dataset.has_value());
        QVariantList events;
        for (const QVariant &event : dataset->timeline.value(QStringLiteral("events")).toList()) {
            if (!event.toMap().contains(QStringLiteral("remembering"))) {
                events.append(event);
            }
        }
        dataset->timeline.insert(QStringLiteral("events"), events);
        const auto snapshot = Lab::Fixtures::buildSnapshot(*dataset, QDir(work.path()).filePath(QStringLiteral("unpaused")), {}, nullptr, 180);
        QVERIFY(snapshot.has_value());
        CoreDatabase database;
        database.open(snapshot->databasePath);
        QVERIFY(database.prepare(QStringLiteral("SELECT 1 FROM memories WHERE content LIKE '%vampire%'")).one().has_value());
    }

    // A dataset with a timeline is asked on a checkpoint: the plan refuses
    // a definition without one, and selects only that day's cases.
    void aTimelineDatasetNeedsACheckpoint()
    {
        const QString base = QStringLiteral("schema: archivist.experiment\nschemaVersion: 1\nid: long\ntitle: Long\nhypothesis: h\n"
                                            "dataset:\n  id: archivist-longitudinal\n  version: 1\n  split: dev\n%1"
                                            "baseline:\n  label: defaults\n"
                                            "candidates:\n  - id: no-memory\n    label: No memory\n    changes:\n      context.config.memoryRetrieval: \"off\"\n"
                                            "limits:\n  maxRequests: 400\n  maxConcurrent: 2\n  maxSpendUsd: 0\n");
        const PlanResult without = plan(base.arg(QString()), m_root.path());
        QVERIFY(!without.ok);
        QVERIFY2(QJsonDocument::fromVariant(without.validation).toJson().contains("CHECKPOINT"), QJsonDocument::fromVariant(without.validation).toJson().constData());
        const PlanResult with = plan(base.arg(QStringLiteral("  checkpoint: 120\n")), m_root.path());
        QVERIFY2(with.ok, QJsonDocument::fromVariant(with.validation).toJson().constData());
        for (const QVariant &item : with.plan.value(QStringLiteral("cases")).toList()) {
            QCOMPARE(item.toMap().value(QStringLiteral("checkpoint")).toInt(), 120);
        }
        QVERIFY(!with.plan.value(QStringLiteral("cases")).toList().isEmpty());
    }

    void thePerformanceBenchMeasuresEveryStageInADisposableProfile()
    {
        Perf::Options options;
        options.scales = {300};
        options.queries = 10;
        options.conversationMessages = 40;
        options.libraryFiles = 8;
        options.dimensions = 32;
        options.workDirectory = QDir(m_root.path()).filePath(QStringLiteral("perf-work"));
        const QVariantMap outcome = Perf::run(options);
        QVERIFY2(outcome.value(QStringLiteral("ok")).toBool(), qPrintable(outcome.value(QStringLiteral("error")).toString()));
        const QVariantMap record = outcome.value(QStringLiteral("record")).toMap();
        const QVariantMap scale = record.value(QStringLiteral("scales")).toList().value(0).toMap();
        QCOMPARE(scale.value(QStringLiteral("memories")).toInt(), 300);
        QVERIFY(scale.value(QStringLiteral("insert")).toMap().value(QStringLiteral("stored")).toInt() > 250);
        QVERIFY(scale.value(QStringLiteral("index")).toMap().value(QStringLiteral("sources")).toInt() >= 300);
        QCOMPARE(scale.value(QStringLiteral("index")).toMap().value(QStringLiteral("incrementalSources")).toInt(), 100);
        for (const QString &path : {QStringLiteral("retrieval"), QStringLiteral("assembly"), QStringLiteral("formation"), QStringLiteral("conversationLoad")}) {
            QVERIFY2(scale.contains(path), qPrintable(path));
        }
        QCOMPARE(scale.value(QStringLiteral("retrieval")).toMap().value(QStringLiteral("semantic")).toMap().value(QStringLiteral("samples")).toInt(), 9);
        QVERIFY(scale.value(QStringLiteral("formation")).toMap().value(QStringLiteral("firstPassStored")).toInt() > 0);
        QVERIFY(scale.value(QStringLiteral("databaseBytes")).toLongLong() > 0);
        // The profile is gone afterwards; nothing is left beside it.
        QVERIFY(QDir(options.workDirectory).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());

        // Budgets apply from 10,000 memories; an over-budget measurement is named.
        QVERIFY(Perf::budgetBreaches(record).isEmpty());
        QVariantMap large = scale;
        large.insert(QStringLiteral("memories"), 100000);
        QVariantMap retrieval = large.value(QStringLiteral("retrieval")).toMap();
        QVariantMap semantic = retrieval.value(QStringLiteral("semantic")).toMap();
        semantic.insert(QStringLiteral("p95Ms"), 258.0); // the measured cost before the scan order fix
        retrieval.insert(QStringLiteral("semantic"), semantic);
        large.insert(QStringLiteral("retrieval"), retrieval);
        const QStringList breaches = Perf::budgetBreaches({{QStringLiteral("scales"), QVariantList{large}}});
        QCOMPARE(breaches.size(), 1);
        QVERIFY(breaches.first().startsWith(QStringLiteral("semantic memory retrieval p95 at 100000")));
    }

private:
    QTemporaryDir m_root;
};

QTEST_GUILESS_MAIN(CoreLabTest)
#include "core_lab_test.moc"
