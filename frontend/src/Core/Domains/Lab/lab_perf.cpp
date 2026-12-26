#include "lab_perf.h"

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Context/context_assembler.h"
#include "Core/Domains/Context/context_sources.h"
#include "Core/Domains/Knowledge/librarian_analysis.h"
#include "Core/Domains/Lab/lab_mock_models.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/core_error.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QSysInfo>
#include <QThread>

#include <algorithm>

#if defined(Q_OS_UNIX)
#include <sys/resource.h>
#endif

namespace
{
double ms(const QElapsedTimer &timer)
{
    return std::round(static_cast<double>(timer.nsecsElapsed()) / 1e4) / 100.0;
}

QVariantMap distribution(QList<double> values)
{
    if (values.isEmpty()) {
        return {};
    }
    std::sort(values.begin(), values.end());
    const auto at = [&values](double p) { return values.at(std::min<qsizetype>(values.size() - 1, qsizetype(p * (values.size() - 1) + 0.5))); };
    double sum = 0;
    for (double value : values) {
        sum += value;
    }
    return {{QStringLiteral("samples"), values.size()},
            {QStringLiteral("p50Ms"), at(0.5)},
            {QStringLiteral("p95Ms"), at(0.95)},
            {QStringLiteral("maxMs"), values.constLast()},
            {QStringLiteral("meanMs"), std::round(sum / values.size() * 100) / 100}};
}

// Peak resident memory of this process so far; -1 where unknown.
qint64 peakRss()
{
#if defined(Q_OS_UNIX)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(Q_OS_MACOS)
        return usage.ru_maxrss; // bytes
#else
        return static_cast<qint64>(usage.ru_maxrss) * 1024; // kilobytes
#endif
    }
#endif
    return -1;
}

double cpuSeconds()
{
#if defined(Q_OS_UNIX)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        return usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6 + usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
    }
#endif
    return -1;
}

qint64 databaseBytes(const QString &path)
{
    qint64 total = 0;
    for (const QString &suffix : {QString(), QStringLiteral("-wal"), QStringLiteral("-shm")}) {
        total += QFileInfo(path + suffix).size();
    }
    return total;
}

// Synthetic knowledge: four projects, each with entities and properties;
// values vary so slots change over time and many memories coexist.
struct World
{
    QStringList projects{QStringLiteral("ember"), QStringLiteral("ledger"), QStringLiteral("forge"), QStringLiteral("novel")};
    QStringList entities{QStringLiteral("harbour"), QStringLiteral("granary"), QStringLiteral("scheduler"), QStringLiteral("sourdough"), QStringLiteral("abbey"),
                         QStringLiteral("ferry"), QStringLiteral("vault"),   QStringLiteral("archive"),   QStringLiteral("oven"),      QStringLiteral("regent"),
                         QStringLiteral("pipeline"), QStringLiteral("ledger"), QStringLiteral("market"), QStringLiteral("tower"), QStringLiteral("contract"),
                         QStringLiteral("supplier")};
    QStringList properties{QStringLiteral("owner"), QStringLiteral("deadline"), QStringLiteral("price"), QStringLiteral("location"), QStringLiteral("status"),
                           QStringLiteral("colour"), QStringLiteral("size"), QStringLiteral("schedule")};
    QStringList words{QStringLiteral("northern"), QStringLiteral("quiet"), QStringLiteral("copper"), QStringLiteral("spring"), QStringLiteral("weekly"),
                      QStringLiteral("blue"), QStringLiteral("tall"), QStringLiteral("cheap"), QStringLiteral("delayed"), QStringLiteral("shared")};

    QString statement(QRandomGenerator &random, QString *subject) const
    {
        const QString project = projects.at(random.bounded(projects.size()));
        const QString entity = entities.at(random.bounded(entities.size()));
        const QString property = properties.at(random.bounded(properties.size()));
        const int variant = random.bounded(400);
        *subject = QStringLiteral("%1 %2 %3 %4").arg(project, entity, property).arg(variant);
        return QStringLiteral("For %1, the %2 %3 is %4 %5 number %6.")
            .arg(project, entity, property, words.at(random.bounded(words.size())), words.at(random.bounded(words.size())))
            .arg(random.bounded(10000));
    }
};

struct Profile
{
    QString directory;
    QString databasePath;
    QStringList libraryIds;
    QStringList agents{QStringLiteral("agent-a"), QStringLiteral("agent-b"), QStringLiteral("agent-c"), QStringLiteral("agent-d"), QStringLiteral("agent-e")};
    QStringList hats{QStringLiteral("hat-work"), QStringLiteral("hat-play"), QStringLiteral("hat-home")};
};
}

namespace Lab::Perf
{
QVariantMap run(const Options &options)
{
    const auto fail = [](const QString &message) { return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}; };
    const QString runId = QStringLiteral("perf-%1-%2")
                              .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd'T'HHmmss")))
                              .arg(QRandomGenerator::global()->bounded(0x1000000), 6, 16, QLatin1Char('0'));
    QVariantList scales;
    const World world;

    Retrieval::EmbeddingConfig config;
    config.provider = Retrieval::localEmbeddingProvider;
    config.model = QStringLiteral("lab-mock-embedding");
    config.dimensions = options.dimensions;
    config.destination = QStringLiteral("local");

    for (const int scale : options.scales) {
        QString error;
        const auto prepared = HarnessProfile::prepare(QDir(options.workDirectory).filePath(QStringLiteral("%1-%2").arg(runId).arg(scale)), &error);
        if (!prepared) {
            return fail(error);
        }
        Profile profile;
        profile.directory = *prepared;
        profile.databasePath = QDir(profile.directory).filePath(QStringLiteral("perf.db"));
        QVariantMap result{{QStringLiteral("memories"), scale}};
        QRandomGenerator random(42);

        try {
            QElapsedTimer timer;
            timer.start();
            {
                CoreDatabase database;
                database.open(profile.databasePath);
                database.runMigrations();
                result.insert(QStringLiteral("migrateEmptyMs"), ms(timer));

                // A large Library: files on disk, scanned and FTS-indexed.
                for (int library = 0; library < 4; ++library) {
                    const QString root = QDir(profile.directory).filePath(QStringLiteral("library-%1").arg(library));
                    QDir().mkpath(root);
                    for (int file = 0; file < options.libraryFiles / 4; ++file) {
                        QFile out(QDir(root).filePath(QStringLiteral("notes/file-%1.md").arg(file)));
                        QDir().mkpath(QFileInfo(out).absolutePath());
                        if (out.open(QIODevice::WriteOnly)) {
                            QString text = QStringLiteral("# Note %1\n\n").arg(file);
                            for (int line = 0; line < 30; ++line) {
                                QString subject;
                                text += world.statement(random, &subject) + QLatin1Char('\n');
                            }
                            out.write(text.toUtf8());
                        }
                    }
                    profile.libraryIds.append(LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), root}, {QStringLiteral("name"), QStringLiteral("perf-%1").arg(library)}})
                                                  .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString());
                }
                timer.restart();
                for (const QString &libraryId : std::as_const(profile.libraryIds)) {
                    (void)LibraryFiles::scan(database, libraryId);
                }
                result.insert(QStringLiteral("libraryScanMs"), ms(timer));

                // Memories through remember(): admission, identity, slots.
                timer.restart();
                const double cpuBefore = cpuSeconds();
                int stored = 0;
                for (int start = 0; start < scale; start += 1000) {
                    database.transaction([&]() {
                        for (int i = start; i < std::min(scale, start + 1000); ++i) {
                            Memory::NewMemory memory;
                            memory.agentId = profile.agents.at(i % profile.agents.size());
                            memory.hatId = profile.hats.at(i % profile.hats.size());
                            memory.libraryId = profile.libraryIds.at(i % profile.libraryIds.size());
                            memory.content = world.statement(random, &memory.subject);
                            memory.kind = i % 10 == 0 ? Memory::Kind::procedural : Memory::Kind::semantic;
                            if (Memory::remember(database, memory).memory.contains(QStringLiteral("id"))) {
                                ++stored;
                            }
                        }
                        return true;
                    });
                }
                const double insertMs = ms(timer);
                result.insert(QStringLiteral("insert"), QVariantMap{{QStringLiteral("stored"), stored},
                                                                    {QStringLiteral("totalMs"), insertMs},
                                                                    {QStringLiteral("perMemoryMs"), std::round(insertMs / std::max(1, scale) * 1000) / 1000},
                                                                    {QStringLiteral("cpuSeconds"), cpuSeconds() - cpuBefore}});

                // Embedding index: every memory and chunk, then an increment.
                timer.restart();
                int embedded = 0;
                for (const QString &libraryId : std::as_const(profile.libraryIds)) {
                    EmbeddingIndex::setLibraryEnabled(database, libraryId, true, config.destination);
                    database.transaction([&]() {
                        for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 1000000)) {
                            EmbeddingIndex::storeVector(database, source.contentHash, config, Mock::embed(source.content, config.dimensions), Mock::estimateTokens(source.content));
                            EmbeddingIndex::upsertSource(database, source);
                            ++embedded;
                        }
                        return true;
                    });
                }
                const double indexMs = ms(timer);
                // 100 new memories: what the next pass costs.
                database.transaction([&]() {
                    for (int i = 0; i < 100; ++i) {
                        Memory::NewMemory memory;
                        memory.agentId = profile.agents.first();
                        memory.hatId = profile.hats.first();
                        memory.libraryId = profile.libraryIds.first();
                        memory.content = world.statement(random, &memory.subject);
                        (void)Memory::remember(database, memory);
                    }
                    return true;
                });
                timer.restart();
                int incremental = 0;
                database.transaction([&]() {
                    for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, profile.libraryIds.first(), config, 1000000)) {
                        EmbeddingIndex::storeVector(database, source.contentHash, config, Mock::embed(source.content, config.dimensions), Mock::estimateTokens(source.content));
                        EmbeddingIndex::upsertSource(database, source);
                        ++incremental;
                    }
                    return true;
                });
                result.insert(QStringLiteral("index"), QVariantMap{{QStringLiteral("sources"), embedded},
                                                                   {QStringLiteral("totalMs"), indexMs},
                                                                   {QStringLiteral("sourcesPerSecond"), std::round(embedded / std::max(0.001, indexMs / 1000))},
                                                                   {QStringLiteral("incrementalSources"), incremental},
                                                                   {QStringLiteral("incrementalMs"), ms(timer)}});

                // A long conversation; formation over it once, then one turn.
                const QString chatId = ChatRepository::createChat(database, {{QStringLiteral("title"), QStringLiteral("Long planning session")},
                                                                             {QStringLiteral("libraryId"), profile.libraryIds.first()}})
                                           .value(QStringLiteral("id")).toString();
                database.transaction([&]() {
                    for (int i = 0; i < options.conversationMessages; ++i) {
                        QString subject;
                        const QString text = i % 2 == 0 ? QStringLiteral("We decided that %1").arg(world.statement(random, &subject).toLower())
                                                        : QStringLiteral("Noted. %1").arg(world.statement(random, &subject));
                        ChatRepository::insertMessage(database, chatId, i % 2 == 0 ? QStringLiteral("user") : QStringLiteral("assistant"), text, QStringLiteral("complete"));
                    }
                    return true;
                });
                database.prepare(QStringLiteral("UPDATE messages SET agent_id = ?1, hat_id = ?2 WHERE chat_id = ?3")).bind(1, profile.agents.first()).bind(2, profile.hats.first()).bind(3, chatId).run();
                timer.restart();
                const Memory::FormationResult bulk = Memory::formFromChat(database, chatId);
                const double bulkMs = ms(timer);
                QList<double> turns;
                for (int turn = 0; turn < 10; ++turn) {
                    QString subject;
                    ChatRepository::insertMessage(database, chatId, QStringLiteral("user"), QStringLiteral("We decided that %1").arg(world.statement(random, &subject).toLower()), QStringLiteral("complete"));
                    ChatRepository::insertMessage(database, chatId, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("complete"));
                    database.prepare(QStringLiteral("UPDATE messages SET agent_id = ?1, hat_id = ?2 WHERE chat_id = ?3 AND agent_id IS NULL")).bind(1, profile.agents.first()).bind(2, profile.hats.first()).bind(3, chatId).run();
                    timer.restart();
                    (void)Memory::formFromChat(database, chatId);
                    turns.append(ms(timer));
                }
                // What a turn reads back: the whole conversation, as the
                // AI runtime loads it to compile context.
                QList<double> loads;
                for (int i = 0; i < 20; ++i) {
                    QElapsedTimer one;
                    one.start();
                    (void)ChatRepository::messages(database, chatId);
                    loads.append(ms(one));
                }
                result.insert(QStringLiteral("conversationLoad"), distribution(loads));
                // Recall into a new conversation of the same reader (v3,
                // recallScope all-chats): the long conversation's messages,
                // through Memory::recallableMessageSql.
                QList<double> recalls;
                QRandomGenerator recallQueries(11);
                for (int q = 0; q < std::min(options.queries, 100); ++q) {
                    QString subject;
                    const QString query = QStringLiteral("What did we decide about %1?").arg(world.statement(recallQueries, &subject).section(QStringLiteral(" is "), 0, 0).trimmed());
                    QElapsedTimer one;
                    one.start();
                    (void)ContextSources::conversationRecall(database, query, 16, Memory::Reader{profile.agents.first(), profile.hats.first(), profile.libraryIds.first(), QStringLiteral("perf-new-conversation")}, true, false);
                    recalls.append(ms(one));
                }
                result.insert(QStringLiteral("recall"), distribution(recalls.mid(1)));
                result.insert(QStringLiteral("formation"), QVariantMap{{QStringLiteral("messages"), options.conversationMessages},
                                                                       {QStringLiteral("firstPassMs"), bulkMs},
                                                                       {QStringLiteral("firstPassStored"), bulk.created},
                                                                       {QStringLiteral("perTurn"), distribution(turns)}});

                // Retrieval as a chat does it: the reader's own memories,
                // keyword alone and with a query vector.
                const auto measureRetrieval = [&](bool semantic) {
                    QList<double> samples;
                    QRandomGenerator queries(7);
                    for (int q = 0; q < options.queries; ++q) {
                        QString subject;
                        const QString query = QStringLiteral("What is the %1?").arg(world.statement(queries, &subject).section(QLatin1Char(','), 1).section(QStringLiteral(" is "), 0, 0).trimmed());
                        Memory::Reader reader{profile.agents.at(q % profile.agents.size()), profile.hats.at(q % profile.hats.size()), profile.libraryIds.at(q % profile.libraryIds.size()), {}};
                        Memory::SearchPolicy policy;
                        policy.limit = 16;
                        QVector<float> vector;
                        if (semantic) {
                            policy.embeddingModel = config.model;
                            policy.embeddingDimensions = config.dimensions;
                            policy.embeddingInputVersion = config.inputVersion;
                            vector = Mock::embed(query, config.dimensions);
                        }
                        QElapsedTimer one;
                        one.start();
                        (void)ContextSources::memories(database, query, reader, policy, vector);
                        samples.append(ms(one));
                    }
                    return samples;
                };
                const QList<double> keyword = measureRetrieval(false);
                const QList<double> semantic = measureRetrieval(true);
                QVariantMap keywordStats = distribution(keyword.mid(1));
                keywordStats.insert(QStringLiteral("firstMs"), keyword.value(0));
                QVariantMap semanticStats = distribution(semantic.mid(1));
                semanticStats.insert(QStringLiteral("firstMs"), semantic.value(0));
                result.insert(QStringLiteral("retrieval"), QVariantMap{{QStringLiteral("keyword"), keywordStats}, {QStringLiteral("semantic"), semanticStats}});

                // Context assembly with memories, Library evidence and 200
                // history messages, under the v3 defaults.
                const QVariantMap contextConfig = ContextCompilers::parseConfig(QStringLiteral("context-assembly"), 3, {{QStringLiteral("totalTokens"), 32000}, {QStringLiteral("responseTokenReserve"), 4000}});
                QList<double> assembly;
                for (int q = 0; q < std::min(options.queries, 100); ++q) {
                    const QString query = QStringLiteral("What did we decide about the granary schedule?");
                    QElapsedTimer one;
                    one.start();
                    Context::ContextRequest request;
                    request.chatId = chatId;
                    request.instructions = QStringLiteral("You are Archivist.");
                    request.currentRequest.id = QStringLiteral("current");
                    request.currentRequest.kind = Context::Kind::CurrentRequest;
                    request.currentRequest.trust = Context::Trust::UserIntent;
                    request.currentRequest.role = QStringLiteral("user");
                    request.currentRequest.content = query;
                    request.policy = Context::policyFromConfig(contextConfig);
                    Memory::Reader reader{profile.agents.first(), profile.hats.first(), profile.libraryIds.first(), chatId};
                    request.candidates = ContextSources::memories(database, query, reader, {}).candidates
                        + ContextSources::libraryEvidence(database, profile.libraryIds.first(), query, 8).candidates;
                    int order = 0;
                    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT id, role, content FROM messages WHERE chat_id = ? ORDER BY created_at DESC, rowid DESC LIMIT 200")).bind(1, chatId).all()) {
                        Context::ContextItem item;
                        item.id = row.value(QStringLiteral("id")).toString();
                        item.kind = Context::Kind::ConversationHistory;
                        item.trust = Context::Trust::UserIntent;
                        item.role = row.value(QStringLiteral("role")).toString();
                        item.content = row.value(QStringLiteral("content")).toString();
                        item.order = order++;
                        request.items.append(item);
                    }
                    (void)Context::assemble(request, Context::CharacterEstimator());
                    assembly.append(ms(one));
                }
                result.insert(QStringLiteral("assembly"), distribution(assembly));

                // Curation over a Library: duplicates and the memory review.
                // The first Library's memories share a template (many similar
                // notes, few duplicates); a fifth holds unrelated notes. Each
                // scan compares every current memory of the Library; it runs
                // five times, as repeated Memory view refreshes would.
                const auto scanDuplicates = [&](const QString &libraryId) {
                    QList<double> runs;
                    qint64 scored = 0;
                    int groups = 0;
                    const qint64 rssBefore = peakRss();
                    const double cpuBefore = cpuSeconds();
                    for (int run = 0; run < 5; ++run) {
                        QElapsedTimer one;
                        one.start();
                        groups = static_cast<int>(Memory::duplicates(database, libraryId, 0.8, 0, &scored).size());
                        runs.append(ms(one));
                    }
                    const int memories = database.prepare(QStringLiteral("SELECT COUNT(*) AS n FROM memories WHERE library_id = ? AND status = 'active' AND kind != 'episodic'"))
                                             .bind(1, libraryId)
                                             .one()
                                             ->value(QStringLiteral("n"))
                                             .toInt();
                    std::sort(runs.begin(), runs.end());
                    return QVariantMap{{QStringLiteral("ms"), runs.first()},
                                       {QStringLiteral("p50Ms"), runs.at(2)},
                                       {QStringLiteral("maxMs"), runs.last()},
                                       {QStringLiteral("cpuSecondsPerScan"), (cpuSeconds() - cpuBefore) / 5},
                                       {QStringLiteral("peakRssGrowthBytes"), peakRss() - rssBefore},
                                       {QStringLiteral("memories"), memories},
                                       {QStringLiteral("pairsScored"), scored},
                                       {QStringLiteral("allPairs"), qint64(memories) * (memories - 1) / 2},
                                       {QStringLiteral("groups"), groups}};
                };
                result.insert(QStringLiteral("duplicates"), scanDuplicates(profile.libraryIds.first()));
                {
                    const QString unrelatedRoot = QDir(profile.directory).filePath(QStringLiteral("unrelated"));
                    QDir().mkpath(unrelatedRoot);
                    const QString unrelated = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), unrelatedRoot}, {QStringLiteral("name"), QStringLiteral("perf-unrelated")}})
                                                  .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
                    for (int start = 0; start < scale / 4; start += 1000) {
                        database.transaction([&]() {
                            for (int i = start; i < std::min(scale / 4, start + 1000); ++i) {
                                Memory::NewMemory memory;
                                memory.agentId = profile.agents.at(i % profile.agents.size());
                                memory.hatId = profile.hats.at(i % profile.hats.size());
                                memory.libraryId = unrelated;
                                QStringList words;
                                for (int word = 0; word < 8; ++word) {
                                    words.append(QStringLiteral("term%1").arg(random.bounded(20000)));
                                }
                                memory.subject = words.first();
                                memory.content = words.join(QLatin1Char(' ')) + QLatin1Char('.');
                                (void)Memory::remember(database, memory);
                            }
                            return true;
                        });
                    }
                    result.insert(QStringLiteral("duplicatesUnrelated"), scanDuplicates(unrelated));
                }
                timer.restart();
                const int reviews = static_cast<int>(LibrarianAnalysis::reviewMemories(database, profile.libraryIds.first(), QDateTime::currentDateTimeUtc()).size());
                result.insert(QStringLiteral("review"), QVariantMap{{QStringLiteral("ms"), ms(timer)}, {QStringLiteral("findings"), reviews}});
                database.close();
            }

            // A restart: open, migrations (none to run), the memory upgrade.
            timer.restart();
            {
                CoreDatabase database;
                database.open(profile.databasePath);
                database.runMigrations();
                (void)Memory::upgrade(database);
                result.insert(QStringLiteral("startupMs"), ms(timer));
                database.close();
            }
            result.insert(QStringLiteral("databaseBytes"), databaseBytes(profile.databasePath));
            result.insert(QStringLiteral("peakRssBytes"), peakRss());
        } catch (const CoreError &coreError) {
            QDir(profile.directory).removeRecursively();
            return fail(coreError.message());
        }
        result.insert(QStringLiteral("databasePath"), options.keepProfiles ? profile.databasePath : QString());
        if (!options.keepProfiles && HarnessProfile::isDisposable(profile.directory)) {
            QDir(profile.directory).removeRecursively();
        }
        scales.append(result);
    }

    const QVariantMap record{{QStringLiteral("schema"), QStringLiteral("archivist.lab-perf-run")},
                             {QStringLiteral("runId"), runId},
                             {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                             {QStringLiteral("host"), QVariantMap{{QStringLiteral("os"), QSysInfo::prettyProductName()},
                                                                  {QStringLiteral("cpu"), QSysInfo::currentCpuArchitecture()},
                                                                  {QStringLiteral("threads"), QThread::idealThreadCount()}}},
                             {QStringLiteral("options"), QVariantMap{{QStringLiteral("queries"), options.queries},
                                                                     {QStringLiteral("conversationMessages"), options.conversationMessages},
                                                                     {QStringLiteral("libraryFiles"), options.libraryFiles},
                                                                     {QStringLiteral("dimensions"), options.dimensions}}},
                             {QStringLiteral("scales"), scales}};
    return {{QStringLiteral("ok"), true}, {QStringLiteral("record"), record}};
}

QString save(const QString &root, const QVariantMap &record)
{
    QDir directory(root);
    directory.mkpath(QStringLiteral("perf"));
    const QString path = directory.filePath(QStringLiteral("perf/%1.json").arg(record.value(QStringLiteral("runId")).toString()));
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject::fromVariantMap(record)).toJson(QJsonDocument::Indented));
    }
    return path;
}

namespace
{
double at(const QVariantMap &map, const QString &path)
{
    QVariant value = map;
    for (const QString &part : path.split(QLatin1Char('.'))) {
        value = value.toMap().value(part);
    }
    return value.toDouble();
}

struct Budget
{
    const char *path;
    const char *label;
    double at10k;  // ms (or bytes) allowed at 10,000 memories
    double at100k; // at 100,000
};

// From measurements on the sprint's 4-core cloud container, with about
// 1.7x headroom; see LAB.md, "Performance benchmark".
const Budget budgets[] = {
    {"retrieval.keyword.p95Ms", "keyword memory retrieval p95", 25, 120},
    {"retrieval.semantic.p95Ms", "semantic memory retrieval p95", 30, 200},
    {"assembly.p95Ms", "context assembly p95", 60, 150},
    {"conversationLoad.p95Ms", "loading a 2,000-message conversation p95", 25, 25},
    {"recall.p95Ms", "recall from other conversations p95", 15, 15},
    {"formation.perTurn.p95Ms", "memory formation per turn p95", 60, 200},
    {"index.incrementalMs", "indexing 100 new memories", 50, 400},
    {"duplicates.ms", "duplicate scan", 800, 1500},
    {"duplicatesUnrelated.ms", "duplicate scan, unrelated notes", 800, 1500},
    {"review.ms", "librarian memory review", 1500, 3000},
    {"startupMs", "restart (open + migrations + upgrade)", 300, 1500},
};
}

QStringList budgetBreaches(const QVariantMap &record)
{
    QStringList breaches;
    for (const QVariant &value : record.value(QStringLiteral("scales")).toList()) {
        const QVariantMap scale = value.toMap();
        const int memories = scale.value(QStringLiteral("memories")).toInt();
        if (memories < 10000) {
            continue;
        }
        for (const Budget &budget : budgets) {
            const double limit = memories >= 100000 ? budget.at100k : budget.at10k;
            const double measured = at(scale, QString::fromLatin1(budget.path));
            if (measured > limit) {
                breaches.append(QStringLiteral("%1 at %2 memories: %3 ms, budget %4 ms").arg(QString::fromLatin1(budget.label)).arg(memories).arg(measured).arg(limit));
            }
        }
    }
    return breaches;
}

QString describe(const QVariantMap &record)
{
    QString text = QStringLiteral("Performance %1 on %2 (%3 threads)\n\n")
                       .arg(record.value(QStringLiteral("runId")).toString(), record.value(QStringLiteral("host")).toMap().value(QStringLiteral("os")).toString())
                       .arg(record.value(QStringLiteral("host")).toMap().value(QStringLiteral("threads")).toInt());
    const QList<QPair<QString, QString>> rows{
        {QStringLiteral("insert per memory (ms)"), QStringLiteral("insert.perMemoryMs")},
        {QStringLiteral("index sources/s"), QStringLiteral("index.sourcesPerSecond")},
        {QStringLiteral("index +100 memories (ms)"), QStringLiteral("index.incrementalMs")},
        {QStringLiteral("keyword retrieval p50"), QStringLiteral("retrieval.keyword.p50Ms")},
        {QStringLiteral("keyword retrieval p95"), QStringLiteral("retrieval.keyword.p95Ms")},
        {QStringLiteral("keyword first (cold)"), QStringLiteral("retrieval.keyword.firstMs")},
        {QStringLiteral("semantic retrieval p50"), QStringLiteral("retrieval.semantic.p50Ms")},
        {QStringLiteral("semantic retrieval p95"), QStringLiteral("retrieval.semantic.p95Ms")},
        {QStringLiteral("assembly p50"), QStringLiteral("assembly.p50Ms")},
        {QStringLiteral("assembly p95"), QStringLiteral("assembly.p95Ms")},
        {QStringLiteral("conversation load p50"), QStringLiteral("conversationLoad.p50Ms")},
        {QStringLiteral("recall from other chats p50"), QStringLiteral("recall.p50Ms")},
        {QStringLiteral("recall from other chats p95"), QStringLiteral("recall.p95Ms")},
        {QStringLiteral("formation first pass"), QStringLiteral("formation.firstPassMs")},
        {QStringLiteral("formation per turn p95"), QStringLiteral("formation.perTurn.p95Ms")},
        {QStringLiteral("duplicate scan, similar"), QStringLiteral("duplicates.ms")},
        {QStringLiteral("  memories compared"), QStringLiteral("duplicates.memories")},
        {QStringLiteral("  pairs scored"), QStringLiteral("duplicates.pairsScored")},
        {QStringLiteral("  CPU s per scan"), QStringLiteral("duplicates.cpuSecondsPerScan")},
        {QStringLiteral("duplicate scan, unrelated"), QStringLiteral("duplicatesUnrelated.ms")},
        {QStringLiteral("  memories compared"), QStringLiteral("duplicatesUnrelated.memories")},
        {QStringLiteral("  pairs scored"), QStringLiteral("duplicatesUnrelated.pairsScored")},
        {QStringLiteral("librarian review"), QStringLiteral("review.ms")},
        {QStringLiteral("restart"), QStringLiteral("startupMs")},
        {QStringLiteral("database MB"), QStringLiteral("databaseBytes")},
        {QStringLiteral("peak RSS MB"), QStringLiteral("peakRssBytes")},
    };
    const QVariantList scales = record.value(QStringLiteral("scales")).toList();
    text += QStringLiteral("%1").arg(QStringLiteral("memories"), -28);
    for (const QVariant &scale : scales) {
        text += QStringLiteral("%1").arg(scale.toMap().value(QStringLiteral("memories")).toInt(), 12);
    }
    text += QLatin1Char('\n');
    for (const auto &[label, path] : rows) {
        text += QStringLiteral("%1").arg(label, -28);
        for (const QVariant &scale : scales) {
            double value = at(scale.toMap(), path);
            if (path.endsWith(QStringLiteral("Bytes"))) {
                value = value < 0 ? -1 : value / (1024.0 * 1024.0);
            }
            text += QStringLiteral("%1").arg(value, 12, 'f', path.endsWith(QStringLiteral("perMemoryMs")) ? 3 : 1);
        }
        text += QLatin1Char('\n');
    }
    const QStringList breaches = budgetBreaches(record);
    text += breaches.isEmpty() ? QStringLiteral("\nWithin budget.\n") : QStringLiteral("\nOver budget:\n  ") + breaches.join(QStringLiteral("\n  ")) + QLatin1Char('\n');
    return text;
}
}
