#include "lab_retrieval.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/Lab/lab_dataset.h"
#include "Core/Domains/Lab/lab_fixtures.h"
#include "Core/Domains/Retrieval/embedding_client.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Domains/Retrieval/hybrid_retrieval.h"
#include "Core/Domains/Retrieval/library_retrieval.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QRandomGenerator>
#include <QTimer>

#include <algorithm>

namespace
{
bool isLoopback(const QUrl &url)
{
    if (url.host() == QStringLiteral("localhost")) {
        return true;
    }
    const QHostAddress address(url.host());
    return !address.isNull() && address.isLoopback();
}

struct Embedder
{
    QNetworkAccessManager network;
    Retrieval::OpenAIEmbeddingClient client;
    int requests = 0;
    int inputs = 0;
    int tokens = 0;
    bool tokensUnreported = false;

    explicit Embedder(const QUrl &baseUrl)
        : client(&network, [baseUrl]() {
              AIProvider::OpenAIConfig config;
              config.baseUrl = baseUrl;
              return config;
          })
    {
    }

    Retrieval::EmbeddingResult embed(const QStringList &texts, const Retrieval::EmbeddingConfig &config)
    {
        Retrieval::EmbeddingResult result;
        QEventLoop loop;
        client.embed(texts, config, [&](const Retrieval::EmbeddingResult &answer) {
            result = answer;
            loop.quit();
        });
        loop.exec();
        ++requests;
        inputs += texts.size();
        if (result.ok() && result.promptTokens <= 0) {
            tokensUnreported = true;
        }
        tokens += std::max(0, result.promptTokens);
        return result;
    }
};

// Indexes every pending chunk of the Library with real vectors.
QString index(CoreDatabase &database, const QString &libraryId, const Retrieval::EmbeddingConfig &config, Embedder &embedder)
{
    EmbeddingIndex::setLibraryEnabled(database, libraryId, true, config.destination);
    const QList<EmbeddingIndex::SourceText> sources = EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100000);
    for (qsizetype start = 0; start < sources.size(); start += 16) {
        const QList<EmbeddingIndex::SourceText> batch = sources.mid(start, 16);
        QStringList texts;
        for (const EmbeddingIndex::SourceText &source : batch) {
            texts.append(Retrieval::embeddingInput(config, source.content, Retrieval::EmbeddingRole::Document));
        }
        const Retrieval::EmbeddingResult result = embedder.embed(texts, config);
        if (!result.ok()) {
            return result.message.isEmpty() ? QStringLiteral("The embedding server did not answer.") : result.message;
        }
        for (qsizetype i = 0; i < batch.size(); ++i) {
            EmbeddingIndex::storeVector(database, batch[i].contentHash, config, result.vectors.value(i), batch[i].estimatedTokens);
            EmbeddingIndex::upsertSource(database, batch[i]);
        }
    }
    return {};
}

double mean(const QList<double> &values)
{
    if (values.isEmpty()) {
        return 0;
    }
    double sum = 0;
    for (double value : values) {
        sum += value;
    }
    return sum / values.size();
}

double percentile(QList<double> values, double p)
{
    if (values.isEmpty()) {
        return 0;
    }
    std::sort(values.begin(), values.end());
    return values.at(std::min<qsizetype>(values.size() - 1, qsizetype(p * (values.size() - 1) + 0.5)));
}

struct Score
{
    double recall = 0;    // share of relevant files in the top k
    bool hit = false;     // any relevant file in the top k
    bool first = false;   // the top result is relevant
    double reciprocal = 0;
    bool outranked = false; // a forbidden file ranks above every relevant one
};

Score score(const QStringList &ranked, const QStringList &relevant, const QStringList &forbidden, int k)
{
    Score result;
    int found = 0;
    for (const QString &path : relevant) {
        if (ranked.mid(0, k).contains(path)) {
            ++found;
        }
    }
    result.recall = relevant.isEmpty() ? 0 : double(found) / relevant.size();
    result.hit = found > 0;
    for (qsizetype i = 0; i < ranked.size(); ++i) {
        if (relevant.contains(ranked[i])) {
            result.reciprocal = 1.0 / double(i + 1);
            result.first = i == 0;
            break;
        }
        if (forbidden.contains(ranked[i])) {
            result.outranked = true;
        }
    }
    return result;
}

QVariantMap summarize(const QList<Score> &scores, const QList<double> &latencies)
{
    QList<double> recall, hit, first, reciprocal, outranked;
    for (const Score &s : scores) {
        recall.append(s.recall);
        hit.append(s.hit ? 1 : 0);
        first.append(s.first ? 1 : 0);
        reciprocal.append(s.reciprocal);
        outranked.append(s.outranked ? 1 : 0);
    }
    return {{QStringLiteral("queries"), scores.size()},
            {QStringLiteral("recallAtK"), mean(recall)},
            {QStringLiteral("hitAtK"), mean(hit)},
            {QStringLiteral("hitAt1"), mean(first)},
            {QStringLiteral("mrr"), mean(reciprocal)},
            {QStringLiteral("outdatedOutranks"), mean(outranked)},
            {QStringLiteral("latencyP50Ms"), percentile(latencies, 0.5)},
            {QStringLiteral("latencyP95Ms"), percentile(latencies, 0.95)}};
}

QString hashFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromLatin1(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex());
}
} // namespace

namespace Lab::RetrievalBench
{
QVariantMap run(const Options &options)
{
    const auto fail = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    if (!isLoopback(options.baseUrl)) {
        return fail(QStringLiteral("The retrieval benchmark only uses an embedding server on this computer (a loopback URL)."));
    }
    QFile queriesFile(options.queriesPath);
    if (!queriesFile.open(QIODevice::ReadOnly)) {
        return fail(QStringLiteral("Can't read %1.").arg(options.queriesPath));
    }
    const QVariantMap queryDocument = QJsonDocument::fromJson(queriesFile.readAll()).object().toVariantMap();
    if (queryDocument.value(QStringLiteral("schema")).toString() != QStringLiteral("archivist.lab-retrieval-dataset")) {
        return fail(QStringLiteral("%1 is not a retrieval dataset.").arg(options.queriesPath));
    }
    const QVariantList queries = queryDocument.value(QStringLiteral("queries")).toList();
    QStringList datasetIds;
    for (const QVariant &item : queries) {
        const QString id = item.toMap().value(QStringLiteral("dataset")).toString();
        if (!datasetIds.contains(id)) {
            datasetIds.append(id);
        }
    }

    const QString runId = QStringLiteral("retrieval-%1-%2")
                              .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss")))
                              .arg(QRandomGenerator::global()->bounded(0x1000000), 6, 16, QLatin1Char('0'));
    const QString work = QDir(options.workDirectory).filePath(runId);

    struct Variant
    {
        QString name;
        Retrieval::EmbeddingConfig config;
    };
    QList<Variant> variants;
    Retrieval::EmbeddingConfig prefixed;
    prefixed.provider = Retrieval::localEmbeddingProvider;
    prefixed.model = options.model;
    prefixed.dimensions = options.dimensions;
    prefixed.maxInputCharacters = 6000;
    prefixed.destination = QStringLiteral("local");
    Retrieval::EmbeddingConfig raw = prefixed;
    Retrieval::applyPreprocessing(prefixed);
    const bool hasPrefix = !prefixed.documentPrefix.isEmpty() || !prefixed.queryPrefix.isEmpty();
    variants.append({hasPrefix ? QStringLiteral("with-prefixes") : QStringLiteral("default"), prefixed});
    if (hasPrefix && options.comparePrefixes) {
        variants.append({QStringLiteral("no-prefixes"), raw});
    }

    QVariantMap variantRecords;
    QString failure;
    for (const Variant &variant : variants) {
        Embedder embedder(options.baseUrl);
        QHash<QString, QList<Score>> scores;          // mode -> per query
        QHash<QString, QHash<QString, QList<Score>>> byStyle;
        QHash<QString, QList<double>> latencies;
        QHash<QString, QVariantList> rows;
        const QStringList modes{QStringLiteral("keyword"), QStringLiteral("semantic"), QStringLiteral("hybrid")};

        for (const QString &datasetId : datasetIds) {
            QString error;
            const auto dataset = loadDataset(QDir(options.datasetsRoot).filePath(datasetId), &error);
            if (!dataset) {
                failure = error;
                break;
            }
            const auto snapshot = Fixtures::buildSnapshot(*dataset, QDir(work).filePath(variant.name + QLatin1Char('-') + datasetId), {}, &error);
            if (!snapshot) {
                failure = error;
                break;
            }
            try {
                CoreDatabase database;
                database.open(snapshot->databasePath);
                for (const QString &libraryId : snapshot->libraryIds) {
                    // The snapshot's scripted vectors are another model's; search
                    // reads only vectors of variant.config.
                    failure = index(database, libraryId, variant.config, embedder);
                    if (!failure.isEmpty()) {
                        break;
                    }
                }
                if (!failure.isEmpty()) {
                    break;
                }
                for (const QVariant &item : queries) {
                    const QVariantMap query = item.toMap();
                    if (query.value(QStringLiteral("dataset")).toString() != datasetId) {
                        continue;
                    }
                    const QString libraryId = snapshot->libraryIds.value(query.value(QStringLiteral("library")).toString());
                    const QString text = query.value(QStringLiteral("query")).toString();
                    const QStringList relevant = query.value(QStringLiteral("relevant")).toStringList();
                    const QStringList forbidden = query.value(QStringLiteral("forbidden")).toStringList();
                    QElapsedTimer embedClock;
                    embedClock.start();
                    const Retrieval::EmbeddingResult vector =
                        embedder.embed({Retrieval::embeddingInput(variant.config, text, Retrieval::EmbeddingRole::Query)}, variant.config);
                    const double embedMs = embedClock.elapsed();
                    if (!vector.ok()) {
                        failure = vector.message;
                        break;
                    }
                    QVariantMap row{{QStringLiteral("dataset"), datasetId}, {QStringLiteral("library"), query.value(QStringLiteral("library"))},
                                    {QStringLiteral("query"), text}, {QStringLiteral("style"), query.value(QStringLiteral("style"))}};
                    for (const QString &mode : modes) {
                        // As a chat searches: documents kept for history only
                        // stay out when a current one matches (keyword search
                        // sets them aside; ai_runtime drops semantic ones too).
                        Retrieval::HybridPolicy policy;
                        policy.setAsideHistorical = true;
                        QVector<float> queryVector;
                        if (mode != QStringLiteral("keyword")) {
                            queryVector = vector.vectors.value(0);
                        }
                        if (mode == QStringLiteral("semantic")) {
                            policy.lexicalWeight = 0;
                            policy.exactMatchBoost = 0;
                        }
                        QElapsedTimer clock;
                        clock.start();
                        const Retrieval::HybridResult result = Retrieval::searchLibrary(database, libraryId, text, queryVector, policy, 10, variant.config);
                        double elapsed = clock.nsecsElapsed() / 1e6;
                        if (mode != QStringLiteral("keyword")) {
                            elapsed += embedMs;
                        }
                        QStringList ranked;
                        QStringList historical;
                        bool anyCurrent = false;
                        for (const Retrieval::HybridHit &hit : result.hits) {
                            if (mode == QStringLiteral("semantic") && hit.semanticRank == 0) {
                                continue;
                            }
                            if (ranked.contains(hit.relativePath)) {
                                continue;
                            }
                            ranked.append(hit.relativePath);
                            if (LibraryRetrieval::isHistoricalDocument(database, hit.fileId, hit.relativePath)) {
                                historical.append(hit.relativePath);
                            } else {
                                anyCurrent = true;
                            }
                        }
                        if (anyCurrent) {
                            for (const QString &path : std::as_const(historical)) {
                                ranked.removeAll(path);
                            }
                        }
                        const Score s = score(ranked, relevant, forbidden, options.k);
                        scores[mode].append(s);
                        byStyle[mode][query.value(QStringLiteral("style")).toString()].append(s);
                        latencies[mode].append(elapsed);
                        row.insert(mode, QVariantMap{{QStringLiteral("ranked"), QStringList(ranked.mid(0, 5))},
                                                     {QStringLiteral("hit"), s.hit},
                                                     {QStringLiteral("reciprocalRank"), s.reciprocal},
                                                     {QStringLiteral("outdatedOutranks"), s.outranked},
                                                     {QStringLiteral("searchMode"), result.diagnostics.value(QStringLiteral("mode"))}});
                    }
                    rows[QStringLiteral("all")].append(row);
                }
                database.close();
            } catch (const CoreError &coreError) {
                failure = coreError.message();
            }
            if (!failure.isEmpty()) {
                break;
            }
        }
        if (!failure.isEmpty()) {
            break;
        }

        QVariantMap modeRecords;
        for (const QString &mode : modes) {
            QVariantMap styles;
            for (auto it = byStyle[mode].constBegin(); it != byStyle[mode].constEnd(); ++it) {
                styles.insert(it.key(), summarize(it.value(), {}));
            }
            modeRecords.insert(mode, QVariantMap{{QStringLiteral("summary"), summarize(scores[mode], latencies[mode])}, {QStringLiteral("byStyle"), styles}});
        }
        variantRecords.insert(variant.name,
                              QVariantMap{{QStringLiteral("modes"), modeRecords},
                                          {QStringLiteral("queries"), rows.value(QStringLiteral("all"))},
                                          {QStringLiteral("config"), QVariantMap{{QStringLiteral("key"), variant.config.key()},
                                                                                {QStringLiteral("documentPrefix"), variant.config.documentPrefix},
                                                                                {QStringLiteral("queryPrefix"), variant.config.queryPrefix}}},
                                          {QStringLiteral("embedding"), QVariantMap{{QStringLiteral("requests"), embedder.requests},
                                                                                   {QStringLiteral("inputs"), embedder.inputs},
                                                                                   // Unknown, never zero, when the server didn't report it.
                                                                                   {QStringLiteral("tokens"), embedder.tokensUnreported ? QVariant() : QVariant(embedder.tokens)}}}});
    }
    QDir(work).removeRecursively();
    if (!failure.isEmpty()) {
        return fail(failure);
    }
    const QVariantMap record{{QStringLiteral("schema"), QStringLiteral("archivist.lab-retrieval-run")},
                             {QStringLiteral("runId"), runId},
                             {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                             {QStringLiteral("queries"), QVariantMap{{QStringLiteral("path"), QFileInfo(options.queriesPath).fileName()},
                                                                     {QStringLiteral("sha256"), hashFile(options.queriesPath)},
                                                                     {QStringLiteral("count"), queries.size()}}},
                             {QStringLiteral("k"), options.k},
                             {QStringLiteral("model"), QVariantMap{{QStringLiteral("requested"), options.model}, {QStringLiteral("dimensions"), options.dimensions}}},
                             {QStringLiteral("variants"), variantRecords}};
    return {{QStringLiteral("ok"), true}, {QStringLiteral("record"), record}};
}

QString save(const QString &root, const QVariantMap &record)
{
    QDir directory(root);
    directory.mkpath(QStringLiteral("retrieval"));
    const QString path = directory.filePath(QStringLiteral("retrieval/%1.json").arg(record.value(QStringLiteral("runId")).toString()));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject::fromVariantMap(record)).toJson(QJsonDocument::Indented));
    }
    return path;
}

QString describe(const QVariantMap &record)
{
    QString text = QStringLiteral("Retrieval benchmark %1: %2 queries, %3, top %4\n")
                       .arg(record.value(QStringLiteral("runId")).toString())
                       .arg(record.value(QStringLiteral("queries")).toMap().value(QStringLiteral("count")).toInt())
                       .arg(record.value(QStringLiteral("model")).toMap().value(QStringLiteral("requested")).toString())
                       .arg(record.value(QStringLiteral("k")).toInt());
    const QVariantMap variants = record.value(QStringLiteral("variants")).toMap();
    for (auto variant = variants.constBegin(); variant != variants.constEnd(); ++variant) {
        text += QStringLiteral("\n%1\n").arg(variant.key());
        text += QStringLiteral("  %1 %2 %3 %4 %5 %6 %7\n")
                    .arg(QStringLiteral("mode"), -9)
                    .arg(QStringLiteral("hit@k"), 6)
                    .arg(QStringLiteral("hit@1"), 6)
                    .arg(QStringLiteral("MRR"), 6)
                    .arg(QStringLiteral("para@k"), 7)
                    .arg(QStringLiteral("old>new"), 8)
                    .arg(QStringLiteral("p50 ms"), 7);
        const QVariantMap modes = variant.value().toMap().value(QStringLiteral("modes")).toMap();
        for (const QString &mode : {QStringLiteral("keyword"), QStringLiteral("semantic"), QStringLiteral("hybrid")}) {
            const QVariantMap entry = modes.value(mode).toMap();
            const QVariantMap s = entry.value(QStringLiteral("summary")).toMap();
            const QVariantMap paraphrase = entry.value(QStringLiteral("byStyle")).toMap().value(QStringLiteral("paraphrase")).toMap();
            text += QStringLiteral("  %1 %2 %3 %4 %5 %6 %7\n")
                        .arg(mode, -9)
                        .arg(s.value(QStringLiteral("hitAtK")).toDouble(), 6, 'f', 3)
                        .arg(s.value(QStringLiteral("hitAt1")).toDouble(), 6, 'f', 3)
                        .arg(s.value(QStringLiteral("mrr")).toDouble(), 6, 'f', 3)
                        .arg(paraphrase.value(QStringLiteral("hitAtK")).toDouble(), 7, 'f', 3)
                        .arg(s.value(QStringLiteral("outdatedOutranks")).toDouble(), 8, 'f', 3)
                        .arg(s.value(QStringLiteral("latencyP50Ms")).toDouble(), 7, 'f', 1);
        }
        const QVariant tokens = variant.value().toMap().value(QStringLiteral("embedding")).toMap().value(QStringLiteral("tokens"));
        text += QStringLiteral("  embedding tokens: %1\n").arg(tokens.isNull() ? QStringLiteral("unknown (not reported)") : tokens.toString());
    }
    return text;
}
}
