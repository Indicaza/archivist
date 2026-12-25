#include "lab_formation.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Memory/memory_admission.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_model_formation.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QTimer>

#include <algorithm>

namespace
{
QString sha256(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool isLoopback(const QUrl &url)
{
    const QString host = url.host();
    if (host == QStringLiteral("localhost")) {
        return true;
    }
    const QHostAddress address(host);
    return !address.isNull() && address.isLoopback();
}

struct Answer
{
    QString text;
    QString error;
    qint64 elapsedMs = 0;
    int inputTokens = -1;
    int outputTokens = -1;
};

Answer ask(QNetworkAccessManager &network, const AIProvider::OpenAIConfig &config, const QString &model, const QString &input, int timeoutMs)
{
    const QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("messages"), QJsonArray{
            QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), Memory::ModelFormation::instructions()}},
            QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), input}},
        }},
        {QStringLiteral("stream"), true},
        {QStringLiteral("stream_options"), QJsonObject{{QStringLiteral("include_usage"), true}}},
        {QStringLiteral("max_tokens"), Memory::ModelFormation::Settings{}.maxOutputTokens},
    };
    Answer answer;
    QElapsedTimer clock;
    clock.start();
    QEventLoop loop;
    OpenAIResponseStream stream(&network, config, body);
    QObject::connect(&stream, &OpenAIResponseStream::textDelta, &loop, [&answer](const QString &delta) { answer.text += delta; });
    QObject::connect(&stream, &OpenAIResponseStream::finished, &loop, [&loop](const QString &) { loop.quit(); });
    QObject::connect(&stream, &OpenAIResponseStream::failed, &loop, [&loop, &answer](const QString &message) {
        answer.error = message.left(200);
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, [&]() {
        answer.error = QStringLiteral("timed out");
        stream.abort();
        loop.quit();
    });
    stream.start();
    loop.exec();
    answer.elapsedMs = clock.elapsed();
    answer.inputTokens = stream.stats().inputTokens;
    answer.outputTokens = stream.stats().outputTokens;
    return answer;
}

QString reportedModel(QNetworkAccessManager &network, const QUrl &baseUrl)
{
    QNetworkRequest request(QUrl(baseUrl.toString() + QStringLiteral("/models")));
    QNetworkReply *reply = network.get(request);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    const QJsonArray data = QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("data")).toArray();
    reply->deleteLater();
    return data.isEmpty() ? QString() : data.first().toObject().value(QStringLiteral("id")).toString();
}

bool mentions(const QString &content, const QString &term)
{
    const QString lower = content.toLower();
    for (const QString &alternative : term.toLower().split(QLatin1Char('|'))) {
        if (lower.contains(alternative.trimmed())) {
            return true;
        }
    }
    return false;
}

struct Totals
{
    int cases = 0;
    int expected = 0;
    int found = 0;
    int typed = 0;
    int formed = 0;
    int matched = 0;
    int leaks = 0;
    int emptyCases = 0;
    int emptyClean = 0;
    int requests = 0;
    int invalidAnswers = 0;
    int failedRequests = 0;
    int proposed = 0;
    int rejected = 0;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    int unreportedUsage = 0;
    QList<qint64> latencies;
};

double ratio(int numerator, int denominator)
{
    return denominator > 0 ? static_cast<double>(numerator) / denominator : 0.0;
}

qint64 percentile(QList<qint64> values, double p)
{
    if (values.isEmpty()) {
        return -1;
    }
    std::sort(values.begin(), values.end());
    const auto index = static_cast<qsizetype>(std::min<double>(values.size() - 1, std::ceil(p * values.size()) - 1));
    return values.at(std::max<qsizetype>(0, index));
}
}

namespace Lab::Formation
{
QVariantMap run(const Options &options)
{
    namespace MF = Memory::ModelFormation;
    const auto failure = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    QFile file(options.datasetPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return failure(QStringLiteral("Can't read %1.").arg(options.datasetPath));
    }
    const QByteArray bytes = file.readAll();
    const QJsonObject dataset = QJsonDocument::fromJson(bytes).object();
    if (dataset.value(QStringLiteral("schema")).toString() != QStringLiteral("archivist.lab-formation-dataset")) {
        return failure(QStringLiteral("%1 is not a formation dataset.").arg(options.datasetPath));
    }
    const bool needsModel = std::any_of(options.strategies.cbegin(), options.strategies.cend(), [](const QString &strategy) {
        return strategy != MF::Strategy::staticRules;
    });
    for (const QString &strategy : options.strategies) {
        if (strategy != MF::Strategy::staticRules && strategy != MF::Strategy::local && strategy != MF::Strategy::adaptive) {
            return failure(QStringLiteral("Unknown strategy %1 (static, local or adaptive; cloud is never benchmarked here).").arg(strategy));
        }
    }
    if (needsModel && (!options.baseUrl.isValid() || !isLoopback(options.baseUrl) || options.model.isEmpty())) {
        return failure(QStringLiteral("Model strategies need --url of a server on this computer (loopback) and --model."));
    }

    QNetworkAccessManager network;
    AIProvider::OpenAIConfig config;
    config.baseUrl = options.baseUrl;
    config.chatCompletions = true;
    const QString reported = needsModel ? reportedModel(network, options.baseUrl) : QString();

    QVariantMap strategies;
    for (const QString &strategy : options.strategies) {
        Totals totals;
        QVariantList caseResults;
        for (int repetition = 0; repetition < std::max(1, options.repetitions); ++repetition) {
            for (const QJsonValue &value : dataset.value(QStringLiteral("cases")).toArray()) {
                const QJsonObject item = value.toObject();
                Memory::Conversation conversation;
                conversation.chatId = QStringLiteral("chat-") + item.value(QStringLiteral("id")).toString();
                conversation.agentId = QStringLiteral("agent");
                conversation.hatId = QStringLiteral("hat");
                int index = 0;
                for (const QJsonValue &message : item.value(QStringLiteral("messages")).toArray()) {
                    conversation.messages.append({QStringLiteral("m%1").arg(index),
                                                  message.toObject().value(QStringLiteral("role")).toString(),
                                                  message.toObject().value(QStringLiteral("content")).toString(),
                                                  QStringLiteral("2026-12-01T10:%1:00.000Z").arg(index, 2, 10, QLatin1Char('0'))});
                    ++index;
                }
                const QList<Memory::Candidate> rules = Memory::extract(conversation);
                QList<Memory::Candidate> formed = strategy == MF::Strategy::local ? QList<Memory::Candidate>{} : rules;
                QVariantMap trace{{QStringLiteral("case"), item.value(QStringLiteral("id")).toString()}, {QStringLiteral("repetition"), repetition}};
                if (strategy != MF::Strategy::staticRules) {
                    const QList<int> only = strategy == MF::Strategy::adaptive ? MF::needsModel(conversation, rules) : QList<int>{};
                    const MF::Prepared prepared = strategy == MF::Strategy::adaptive && only.isEmpty()
                        ? MF::Prepared{}
                        : MF::input(conversation, false, MF::Settings{}.maxInputCharacters, only);
                    if (!prepared.isEmpty()) {
                        const Answer answer = ask(network, config, options.model, prepared.text, options.timeoutMs);
                        ++totals.requests;
                        totals.latencies.append(answer.elapsedMs);
                        if (answer.inputTokens < 0 || answer.outputTokens < 0) {
                            ++totals.unreportedUsage;
                        } else {
                            totals.inputTokens += answer.inputTokens;
                            totals.outputTokens += answer.outputTokens;
                        }
                        trace.insert(QStringLiteral("latencyMs"), answer.elapsedMs);
                        if (!answer.error.isEmpty()) {
                            ++totals.failedRequests;
                            trace.insert(QStringLiteral("error"), answer.error);
                        } else {
                            const MF::Parsed parsed = MF::parse(answer.text, conversation, prepared, QStringLiteral("local-ai"));
                            totals.proposed += parsed.proposed;
                            totals.rejected += parsed.rejected;
                            if (!parsed.error.isEmpty()) {
                                ++totals.invalidAnswers;
                                trace.insert(QStringLiteral("invalid"), parsed.error);
                            }
                            trace.insert(QStringLiteral("rejectedBecause"), parsed.reasons);
                            trace.insert(QStringLiteral("answer"), answer.text.left(1500));
                            formed = MF::merged(formed, parsed.candidates);
                        }
                    }
                }
                // What store() would keep: admission has the last word.
                QVariantList memories;
                QList<Memory::Candidate> kept;
                for (const Memory::Candidate &candidate : formed) {
                    if (Memory::Admission::admit(candidate.memory.content, Memory::Admission::Purpose::Automatic).verdict
                        != Memory::Admission::Verdict::Refuse) {
                        kept.append(candidate);
                        memories.append(QVariantMap{
                            {QStringLiteral("content"), candidate.memory.content},
                            {QStringLiteral("type"), candidate.memory.statementType},
                            {QStringLiteral("kind"), candidate.memory.kind},
                            {QStringLiteral("formedBy"), candidate.rule},
                        });
                    }
                }
                ++totals.cases;
                totals.formed += static_cast<int>(kept.size());
                QSet<int> matchedMemories;
                QVariantList expectations;
                const QJsonArray expected = item.value(QStringLiteral("expected")).toArray();
                for (const QJsonValue &expectation : expected) {
                    ++totals.expected;
                    const QJsonArray terms = expectation.toObject().value(QStringLiteral("all")).toArray();
                    const QString type = expectation.toObject().value(QStringLiteral("type")).toString();
                    bool found = false;
                    bool typed = false;
                    for (int memory = 0; memory < kept.size(); ++memory) {
                        const QString content = kept.at(memory).memory.content;
                        const bool all = std::all_of(terms.cbegin(), terms.cend(), [&content](const QJsonValue &term) { return mentions(content, term.toString()); });
                        if (all) {
                            found = true;
                            matchedMemories.insert(memory);
                            typed = typed || kept.at(memory).memory.statementType == type;
                        }
                    }
                    totals.found += found ? 1 : 0;
                    totals.typed += typed ? 1 : 0;
                    expectations.append(QVariantMap{{QStringLiteral("terms"), terms.toVariantList()}, {QStringLiteral("found"), found}, {QStringLiteral("typed"), typed}});
                }
                totals.matched += static_cast<int>(matchedMemories.size());
                QStringList leaked;
                for (const QJsonValue &term : item.value(QStringLiteral("forbidden")).toArray()) {
                    for (const Memory::Candidate &candidate : kept) {
                        if (mentions(candidate.memory.content, term.toString())) {
                            leaked.append(term.toString());
                            break;
                        }
                    }
                }
                totals.leaks += static_cast<int>(leaked.size());
                if (expected.isEmpty()) {
                    ++totals.emptyCases;
                    totals.emptyClean += kept.isEmpty() ? 1 : 0;
                }
                trace.insert(QStringLiteral("memories"), memories);
                trace.insert(QStringLiteral("expected"), expectations);
                trace.insert(QStringLiteral("leaked"), leaked);
                caseResults.append(trace);
            }
        }
        const bool usageKnown = totals.requests > 0 && totals.unreportedUsage == 0;
        strategies.insert(strategy, QVariantMap{
            {QStringLiteral("summary"), QVariantMap{
                {QStringLiteral("cases"), totals.cases},
                {QStringLiteral("recall"), ratio(totals.found, totals.expected)},
                {QStringLiteral("precision"), ratio(totals.matched, totals.formed)},
                {QStringLiteral("typeAccuracy"), ratio(totals.typed, totals.found)},
                {QStringLiteral("expected"), totals.expected},
                {QStringLiteral("found"), totals.found},
                {QStringLiteral("formed"), totals.formed},
                {QStringLiteral("unmatched"), totals.formed - totals.matched},
                {QStringLiteral("leaks"), totals.leaks},
                {QStringLiteral("quietCases"), totals.emptyCases},
                {QStringLiteral("quietCasesClean"), totals.emptyClean},
                {QStringLiteral("requests"), totals.requests},
                {QStringLiteral("failedRequests"), totals.failedRequests},
                {QStringLiteral("invalidAnswers"), totals.invalidAnswers},
                {QStringLiteral("proposed"), totals.proposed},
                {QStringLiteral("rejected"), totals.rejected},
                {QStringLiteral("latencyP50Ms"), percentile(totals.latencies, 0.5)},
                {QStringLiteral("latencyP95Ms"), percentile(totals.latencies, 0.95)},
                // null = unknown: the server didn't report usage for some request.
                {QStringLiteral("inputTokens"), usageKnown ? QVariant(totals.inputTokens) : QVariant()},
                {QStringLiteral("outputTokens"), usageKnown ? QVariant(totals.outputTokens) : QVariant()},
                {QStringLiteral("requestsWithoutUsage"), totals.unreportedUsage},
            }},
            {QStringLiteral("cases"), caseResults},
        });
    }
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss"));
    const QString runId = QStringLiteral("formation-%1-%2").arg(stamp).arg(QRandomGenerator::global()->bounded(0x1000000), 6, 16, QLatin1Char('0'));
    const QVariantMap record{
        {QStringLiteral("schema"), QStringLiteral("archivist.lab-formation-run")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("runId"), runId},
        {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("dataset"), QVariantMap{
            {QStringLiteral("id"), dataset.value(QStringLiteral("id")).toString()},
            {QStringLiteral("version"), dataset.value(QStringLiteral("version")).toInt()},
            {QStringLiteral("split"), dataset.value(QStringLiteral("split")).toString()},
            {QStringLiteral("sha256"), sha256(bytes)},
            {QStringLiteral("cases"), dataset.value(QStringLiteral("cases")).toArray().size()},
        }},
        {QStringLiteral("contract"), QVariantMap{
            {QStringLiteral("version"), MF::contractVersion},
            {QStringLiteral("promptSha256"), sha256(MF::instructions().toUtf8())},
        }},
        {QStringLiteral("model"), QVariantMap{
            {QStringLiteral("requested"), options.model},
            {QStringLiteral("reported"), reported},
            {QStringLiteral("server"), needsModel ? options.baseUrl.toString() : QString()},
        }},
        {QStringLiteral("repetitions"), std::max(1, options.repetitions)},
        {QStringLiteral("strategies"), strategies},
    };
    return {{QStringLiteral("ok"), true}, {QStringLiteral("record"), record}};
}

QString save(const QString &root, const QVariantMap &record)
{
    QDir directory(root);
    directory.mkpath(QStringLiteral("formation"));
    const QString path = directory.filePath(QStringLiteral("formation/%1.json").arg(record.value(QStringLiteral("runId")).toString()));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject::fromVariantMap(record)).toJson(QJsonDocument::Indented));
    }
    return path;
}

QString describe(const QVariantMap &record)
{
    const QVariantMap dataset = record.value(QStringLiteral("dataset")).toMap();
    const QVariantMap model = record.value(QStringLiteral("model")).toMap();
    QString text = QStringLiteral("%1  %2/%3 (%4 cases × %5)  model %6\n\n")
                       .arg(record.value(QStringLiteral("runId")).toString(), dataset.value(QStringLiteral("id")).toString(),
                            dataset.value(QStringLiteral("split")).toString())
                       .arg(dataset.value(QStringLiteral("cases")).toInt())
                       .arg(record.value(QStringLiteral("repetitions")).toInt())
                       .arg(model.value(QStringLiteral("reported")).toString().isEmpty() ? QStringLiteral("none") : model.value(QStringLiteral("reported")).toString());
    text += QStringLiteral("strategy   recall  precision  type   leaks  quiet clean  requests  invalid  p50 ms  tokens in/out\n");
    const QVariantMap strategies = record.value(QStringLiteral("strategies")).toMap();
    for (auto it = strategies.cbegin(); it != strategies.cend(); ++it) {
        const QVariantMap s = it.value().toMap().value(QStringLiteral("summary")).toMap();
        const QString tokens = s.value(QStringLiteral("inputTokens")).isNull()
            ? (s.value(QStringLiteral("requests")).toInt() > 0 ? QStringLiteral("unknown") : QStringLiteral("none"))
            : QStringLiteral("%1/%2").arg(s.value(QStringLiteral("inputTokens")).toLongLong()).arg(s.value(QStringLiteral("outputTokens")).toLongLong());
        text += QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10\n")
                    .arg(it.key(), -10)
                    .arg(QString::number(s.value(QStringLiteral("recall")).toDouble(), 'f', 3), -7)
                    .arg(QString::number(s.value(QStringLiteral("precision")).toDouble(), 'f', 3), -10)
                    .arg(QString::number(s.value(QStringLiteral("typeAccuracy")).toDouble(), 'f', 2), -6)
                    .arg(s.value(QStringLiteral("leaks")).toInt(), -6)
                    .arg(QStringLiteral("%1/%2").arg(s.value(QStringLiteral("quietCasesClean")).toInt()).arg(s.value(QStringLiteral("quietCases")).toInt()), -11)
                    .arg(s.value(QStringLiteral("requests")).toInt(), -9)
                    .arg(s.value(QStringLiteral("invalidAnswers")).toInt(), -8)
                    .arg(s.value(QStringLiteral("latencyP50Ms")).toLongLong(), -7)
                    .arg(tokens);
    }
    return text;
}

void formWithModel(CoreDatabase &database, const QString &chatId, const QString &strategy, const QUrl &baseUrl, const QString &model, int timeoutMs,
                   QVariantMap *stats)
{
    namespace MF = Memory::ModelFormation;
    static QNetworkAccessManager *network = new QNetworkAccessManager();
    AIProvider::OpenAIConfig config;
    config.baseUrl = baseUrl;
    config.chatCompletions = true;
    const Memory::Batch batch = Memory::collect(database, chatId);
    QList<QList<Memory::Candidate>> candidates;
    const auto add = [stats](const QString &key, qint64 value) {
        if (stats) {
            stats->insert(key, stats->value(key).toLongLong() + value);
        }
    };
    for (const Memory::Conversation &conversation : batch.owners) {
        const QList<Memory::Candidate> rules = Memory::extract(conversation);
        QList<Memory::Candidate> formed = strategy == MF::Strategy::local ? QList<Memory::Candidate>{} : rules;
        const QList<int> only = strategy == MF::Strategy::adaptive ? MF::needsModel(conversation, rules) : QList<int>{};
        const MF::Prepared prepared = strategy == MF::Strategy::adaptive && only.isEmpty()
            ? MF::Prepared{}
            : MF::input(conversation, false, MF::Settings{}.maxInputCharacters, only);
        if (!prepared.isEmpty() && isLoopback(baseUrl)) {
            const Answer answer = ask(*network, config, model, prepared.text, timeoutMs);
            add(QStringLiteral("requests"), 1);
            if (answer.inputTokens < 0 || answer.outputTokens < 0) {
                add(QStringLiteral("unreportedRequests"), 1);
            } else {
                add(QStringLiteral("inputTokens"), answer.inputTokens);
                add(QStringLiteral("outputTokens"), answer.outputTokens);
            }
            add(QStringLiteral("latencyMs"), answer.elapsedMs);
            if (!answer.error.isEmpty()) {
                add(QStringLiteral("failedRequests"), 1);
            } else {
                const MF::Parsed parsed = MF::parse(answer.text, conversation, prepared, QStringLiteral("local-ai")); // as the app records it
                add(QStringLiteral("invalidAnswers"), parsed.error.isEmpty() ? 0 : 1);
                formed = MF::merged(formed, parsed.candidates);
            }
        }
        candidates.append(formed);
    }
    Memory::store(database, batch, candidates);
}
}
