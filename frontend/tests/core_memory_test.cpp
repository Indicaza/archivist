// Persistent memory (Core/Domains/Memory): storage, scopes, supersession,
// correction and forgetting, retrieval, and formation from conversations.
#include "Core/Database/core_database.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_retrieval.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class CoreMemoryTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    int m_counter = 0;

    QString freshDatabase(CoreDatabase &database)
    {
        const QString path = m_directory.filePath(QStringLiteral("memory-%1.db").arg(++m_counter));
        database.open(path);
        database.runMigrations();
        return path;
    }

    static Memory::NewMemory fact(const QString &content, const QString &subject, const QString &validFrom = {}, const QString &agent = QStringLiteral("agent-a"),
                                  const QString &hat = QStringLiteral("hat-1"))
    {
        Memory::NewMemory memory;
        memory.kind = Memory::Kind::semantic;
        memory.scope = Memory::Scope::agent;
        memory.agentId = agent;
        memory.hatId = hat;
        memory.subject = subject;
        memory.content = content;
        memory.validFrom = validFrom;
        memory.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("chat-message")}, {QStringLiteral("messageId"), newId()}}};
        return memory;
    }

    static QString insertChat(CoreDatabase &database, const QString &title)
    {
        const QString id = newId();
        database.prepare(QStringLiteral("INSERT INTO chats (id, title, type) VALUES (?, ?, 'standard')")).bindAll({id, title}).run();
        return id;
    }

    static QString insertMessage(CoreDatabase &database, const QString &chatId, const QString &role, const QString &content, const QString &agent,
                                 const QString &hat, const QString &createdAt)
    {
        const QString id = newId();
        database.prepare(QStringLiteral("INSERT INTO messages (id, chat_id, role, content, agent_id, hat_id, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)"))
            .bindAll({id, chatId, role, content, agent, hat, createdAt})
            .run();
        return id;
    }

private slots:
    void migrationCreatesTheStore()
    {
        CoreDatabase database;
        freshDatabase(database);
        QVERIFY(database.tableExists(QStringLiteral("memories")));
        QVERIFY(database.tableExists(QStringLiteral("memory_search")));
        QVERIFY(database.tableExists(QStringLiteral("knowledge_aliases")));
        QCOMPARE(database.userVersion(), CoreDatabase::latestBundledVersion());
    }

    void rememberingTheSameThingTwiceMerges()
    {
        CoreDatabase database;
        freshDatabase(database);
        const auto first = Memory::remember(database, fact(QStringLiteral("The release train is called Larkspur."), QStringLiteral("release train")));
        const auto second = Memory::remember(database, fact(QStringLiteral("the release train is called larkspur"), QStringLiteral("release train")));
        QCOMPARE(first.outcome, QStringLiteral("created"));
        QCOMPARE(second.outcome, QStringLiteral("merged"));
        QCOMPARE(second.memory.value(QStringLiteral("id")), first.memory.value(QStringLiteral("id")));
        QCOMPARE(second.memory.value(QStringLiteral("sources")).toList().size(), 2);
        // Repetition never raises confidence.
        QCOMPARE(second.memory.value(QStringLiteral("confidence")).toDouble(), first.memory.value(QStringLiteral("confidence")).toDouble());
        QCOMPARE(Memory::list(database).size(), 1);
    }

    void aNewerFactSupersedesTheOlderOne()
    {
        CoreDatabase database;
        freshDatabase(database);
        const auto old = Memory::remember(database, fact(QStringLiteral("The ship is called the Gull."), QStringLiteral("the ship"), QStringLiteral("2026-01-01T00:00:00.000Z")));
        const auto renamed = Memory::remember(database, fact(QStringLiteral("The ship is now called the Heron."), QStringLiteral("ship"), QStringLiteral("2026-03-01T00:00:00.000Z")));
        QCOMPARE(renamed.outcome, QStringLiteral("superseded"));
        const QVariantMap before = Memory::memory(database, old.memory.value(QStringLiteral("id")).toString());
        QCOMPARE(before.value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));
        QCOMPARE(before.value(QStringLiteral("supersededBy")), renamed.memory.value(QStringLiteral("id")));
        QCOMPARE(before.value(QStringLiteral("validUntil")).toString(), QStringLiteral("2026-03-01T00:00:00.000Z"));
        // Seeded out of order: an older statement arriving later is history at once.
        const auto late = Memory::remember(database, fact(QStringLiteral("The ship was first called the Tern."), QStringLiteral("ship"), QStringLiteral("2025-06-01T00:00:00.000Z")));
        QCOMPARE(late.memory.value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));
        QCOMPARE(Memory::memory(database, renamed.memory.value(QStringLiteral("id")).toString()).value(QStringLiteral("status")).toString(), QStringLiteral("active"));
        // Another scope is another fact.
        const auto other = Memory::remember(database, fact(QStringLiteral("The ship is called the Wren."), QStringLiteral("ship"), {}, QStringLiteral("agent-b")));
        QCOMPARE(other.outcome, QStringLiteral("created"));
        QCOMPARE(Memory::memory(database, renamed.memory.value(QStringLiteral("id")).toString()).value(QStringLiteral("status")).toString(), QStringLiteral("active"));
    }

    void correctionKeepsHistoryAndForgettingRestores()
    {
        CoreDatabase database;
        freshDatabase(database);
        const auto original = Memory::remember(database, fact(QStringLiteral("Mara's sword is named Dawnbreak."), QStringLiteral("mara sword")));
        const QString originalId = original.memory.value(QStringLiteral("id")).toString();
        const QVariantMap corrected = Memory::correct(database, originalId, QStringLiteral("Mara's sword is named Duskbreak."));
        QCOMPARE(corrected.value(QStringLiteral("origin")).toString(), QStringLiteral("person"));
        QCOMPARE(corrected.value(QStringLiteral("reviewStatus")).toString(), QStringLiteral("approved"));
        QCOMPARE(corrected.value(QStringLiteral("revision")).toInt(), 2);
        QCOMPARE(corrected.value(QStringLiteral("previousId")).toString(), originalId);
        const QVariantList chain = Memory::history(database, corrected.value(QStringLiteral("id")).toString());
        QCOMPARE(chain.size(), 2);
        QCOMPARE(chain.first().toMap().value(QStringLiteral("id")).toString(), originalId);

        // Forgetting the correction brings the original back and leaves no trace.
        database.prepare(QStringLiteral("INSERT INTO embedding_sources (source_type, source_id, scope_type, scope_id, content_hash) VALUES ('memory', ?, 'memory', 'x', 'h')"))
            .bind(1, corrected.value(QStringLiteral("id")))
            .run();
        Memory::forget(database, corrected.value(QStringLiteral("id")).toString());
        QCOMPARE(Memory::memory(database, originalId).value(QStringLiteral("status")).toString(), QStringLiteral("active"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM memory_search WHERE memory_id = ?")).bind(1, corrected.value(QStringLiteral("id"))).scalar().toInt(), 0);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM embedding_sources WHERE source_type = 'memory'")).scalar().toInt(), 0);
        QVERIFY_THROWS_EXCEPTION(CoreError, Memory::memory(database, corrected.value(QStringLiteral("id")).toString()));
    }

    void forgettingASourceMessagePropagates()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::NewMemory one = fact(QStringLiteral("The vault uses key family K7."), QStringLiteral("vault key family"));
        const QString messageId = one.sources.first().toMap().value(QStringLiteral("messageId")).toString();
        const auto stored = Memory::remember(database, one);
        // A second memory citing that message and another keeps the other.
        Memory::NewMemory two = fact(QStringLiteral("The sorter writes to the vault."), QStringLiteral("sorter"));
        two.sources.append(QVariantMap{{QStringLiteral("type"), QStringLiteral("chat-message")}, {QStringLiteral("messageId"), messageId}});
        const auto kept = Memory::remember(database, two);
        QCOMPARE(Memory::forgetDerivedFrom(database, {messageId}), 1);
        QVERIFY_THROWS_EXCEPTION(CoreError, Memory::memory(database, stored.memory.value(QStringLiteral("id")).toString()));
        QCOMPARE(Memory::memory(database, kept.memory.value(QStringLiteral("id")).toString()).value(QStringLiteral("sources")).toList().size(), 1);
    }

    void deletingMessagesAndChatsForgetsWhatTheyFormed()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbour"));
        const QString message = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Remember that the harbour master is Odo Venn."),
                                              QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        Memory::formFromChat(database, chat);
        QCOMPARE(Memory::list(database).size(), 2);
        // A correction is the person's own: it survives its conversation.
        QString factId;
        for (const QVariant &value : Memory::list(database)) {
            if (value.toMap().value(QStringLiteral("kind")).toString() == Memory::Kind::semantic) {
                factId = value.toMap().value(QStringLiteral("id")).toString();
            }
        }
        const QVariantMap corrected = Memory::correct(database, factId, QStringLiteral("The harbour master is Ada Venn."));
        database.prepare(QStringLiteral("DELETE FROM messages WHERE id = ?")).bind(1, message).run();
        QVERIFY_THROWS_EXCEPTION(CoreError, Memory::memory(database, factId));
        QCOMPARE(Memory::memory(database, corrected.value(QStringLiteral("id")).toString()).value(QStringLiteral("status")).toString(), QStringLiteral("active"));
        database.prepare(QStringLiteral("DELETE FROM chats WHERE id = ?")).bind(1, chat).run();
        const QVariantList left = Memory::list(database, {{QStringLiteral("status"), QStringLiteral("all")}});
        QCOMPARE(left.size(), 1);
        QCOMPARE(left.first().toMap().value(QStringLiteral("id")), corrected.value(QStringLiteral("id")));
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM memory_search")).scalar().toInt(), 1);
    }

    void scopeRuleAndSqlAgree()
    {
        CoreDatabase database;
        freshDatabase(database);
        // Every combination of scope, owner and status against every reader.
        const QStringList agents{QStringLiteral("agent-a"), QStringLiteral("agent-b")};
        const QStringList hats{QStringLiteral("hat-1"), QStringLiteral("hat-2")};
        int written = 0;
        for (const QString &scope : Memory::scopes()) {
            for (const QString &agent : agents) {
                for (const QString &hat : QStringList{QString(), QStringLiteral("hat-1")}) {
                    for (const QString &review : QStringList{QStringLiteral("unreviewed"), QStringLiteral("approved"), QStringLiteral("rejected")}) {
                        Memory::NewMemory memory = fact(QStringLiteral("Memory %1 owned by %2 %3 %4 lantern.").arg(scope, agent, hat, review), {});
                        memory.scope = scope;
                        memory.agentId = agent;
                        memory.hatId = scope == Memory::Scope::hat && hat.isEmpty() ? QStringLiteral("hat-2") : hat;
                        memory.libraryId = QStringLiteral("library-x");
                        memory.reviewStatus = review;
                        Memory::remember(database, memory);
                        ++written;
                    }
                }
            }
        }
        // Working memory of one chat.
        Memory::NewMemory working = fact(QStringLiteral("The plan is to repaint the lantern room."), QStringLiteral("plan"));
        working.kind = Memory::Kind::working;
        working.chatId = QStringLiteral("chat-1");
        Memory::remember(database, working);

        const QVariantList all = Memory::list(database, {{QStringLiteral("status"), QStringLiteral("all")}, {QStringLiteral("limit"), 1000}});
        QCOMPARE(all.size(), written + 1);
        for (const QString &agent : agents) {
            for (const QString &hat : QStringList{QStringLiteral("hat-1"), QStringLiteral("hat-2"), QString()}) {
                for (const QString &chat : QStringList{QStringLiteral("chat-1"), QStringLiteral("chat-2")}) {
                    const Memory::Reader reader{agent, hat, QStringLiteral("library-x"), chat};
                    QSet<QString> expected;
                    for (const QVariant &value : all) {
                        if (Memory::readable(value.toMap(), reader)) {
                            expected.insert(value.toMap().value(QStringLiteral("id")).toString());
                        }
                    }
                    auto statement = database.prepare(QStringLiteral("SELECT m.id FROM memories m WHERE %1").arg(Memory::readableSql()));
                    Memory::bindReader(statement, reader);
                    QSet<QString> actual;
                    for (const QVariantMap &row : statement.all()) {
                        actual.insert(row.value(QStringLiteral("id")).toString());
                    }
                    QCOMPARE(actual, expected);
                }
            }
        }
        // Spot checks of the rule itself.
        const Memory::Reader agentA{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, QStringLiteral("chat-2")};
        QVERIFY(!Memory::readable({{QStringLiteral("scope"), QStringLiteral("agent")}, {QStringLiteral("agentId"), QStringLiteral("agent-b")}}, agentA));
        QVERIFY(!Memory::readable({{QStringLiteral("scope"), QStringLiteral("agent")}, {QStringLiteral("agentId"), QStringLiteral("agent-a")}, {QStringLiteral("hatId"), QStringLiteral("hat-2")}}, agentA));
        QVERIFY(!Memory::readable({{QStringLiteral("scope"), QStringLiteral("shared")}, {QStringLiteral("reviewStatus"), QStringLiteral("unreviewed")}}, agentA));
        QVERIFY(!Memory::readable({{QStringLiteral("scope"), QStringLiteral("agent")}, {QStringLiteral("agentId"), QStringLiteral("agent-a")}, {QStringLiteral("chatId"), QStringLiteral("chat-1")}}, agentA));
        QVERIFY(Memory::readable({{QStringLiteral("scope"), QStringLiteral("user")}}, agentA));
    }

    void searchRanksAndRespectsHistory()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::remember(database, fact(QStringLiteral("The ship is called the Gull."), QStringLiteral("ship"), QStringLiteral("2026-01-01T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The ship is now called the Heron."), QStringLiteral("ship"), QStringLiteral("2026-03-01T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The harbour master is Odo Venn."), QStringLiteral("harbour master")));
        Memory::remember(database, fact(QStringLiteral("Another Agent's ship is the Kestrel."), QStringLiteral("ship"), {}, QStringLiteral("agent-b")));
        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, {}};

        const auto current = Memory::search(database, QStringLiteral("What is the ship called?"), reader);
        QCOMPARE(current.hits.size(), 1);
        QVERIFY(current.hits.first().memory.value(QStringLiteral("content")).toString().contains(QStringLiteral("Heron")));

        const auto past = Memory::search(database, QStringLiteral("What was the ship called before?"), reader);
        QCOMPARE(past.hits.size(), 2);
        QVERIFY(past.hits.first().memory.value(QStringLiteral("content")).toString().contains(QStringLiteral("Heron")));
        QVERIFY(past.hits.last().historical);
        QVERIFY(Memory::render(past.hits.last()).contains(QStringLiteral("superseded on 2026-03-01 by: The ship is now called the Heron.")));

        // Another Hat reads nothing of agent-a's Hat 1 memories.
        QVERIFY(Memory::search(database, QStringLiteral("ship"), {QStringLiteral("agent-a"), QStringLiteral("hat-2"), {}, {}}).hits.isEmpty());
        // Unrelated requests find nothing.
        QVERIFY(Memory::search(database, QStringLiteral("What colour is the sky on Mars?"), reader).hits.isEmpty());
        // Rejected memories never come back.
        Memory::review(database, current.hits.first().memory.value(QStringLiteral("id")).toString(), QStringLiteral("rejected"));
        QVERIFY(Memory::search(database, QStringLiteral("What is the ship called?"), reader).hits.isEmpty());
    }

    void extractionKeepsWhatMatters()
    {
        Memory::Conversation conversation;
        conversation.chatId = QStringLiteral("chat-1");
        conversation.title = QStringLiteral("Campaign notes");
        conversation.agentId = QStringLiteral("agent-a");
        conversation.hatId = QStringLiteral("hat-1");
        const auto add = [&](const QString &role, const QString &content) {
            conversation.messages.append({newId(), role, content, QStringLiteral("2026-12-01T10:00:00.000Z")});
        };
        add(QStringLiteral("user"), QStringLiteral("Hi there! How are you today?"));
        add(QStringLiteral("assistant"), QStringLiteral("The dragon's name is Vexil, I believe."));
        add(QStringLiteral("user"), QStringLiteral("Remember that the party's ship is called the Gull. Also, the tavern is run by Odo."));
        add(QStringLiteral("user"), QStringLiteral("From now on, always summarize each session in three bullets."));
        add(QStringLiteral("user"), QStringLiteral("We decided to skip the swamp arc."));
        add(QStringLiteral("user"), QStringLiteral("Maybe the duke is a traitor."));
        add(QStringLiteral("user"), QStringLiteral("The vault password is hunter22."));
        add(QStringLiteral("user"), QStringLiteral("What is the duke's name?"));
        add(QStringLiteral("user"), QStringLiteral("The ship was renamed to the Heron."));
        add(QStringLiteral("user"), QStringLiteral("The plan is to finish chapter two first."));
        add(QStringLiteral("user"), QStringLiteral("Big news from tonight: after the refit, the party's ship is now called the Swift."));

        const QList<Memory::Candidate> kept = Memory::extract(conversation);
        QStringList contents;
        QStringList rules;
        for (const auto &candidate : kept) {
            contents.append(candidate.memory.content);
            rules.append(candidate.rule);
        }
        QVERIFY2(contents.contains(QStringLiteral("The party's ship is called the Gull.")), qPrintable(contents.join(QLatin1Char('|'))));
        QVERIFY(contents.contains(QStringLiteral("From now on, always summarize each session in three bullets.")));
        QVERIFY(contents.contains(QStringLiteral("We decided to skip the swamp arc.")));
        QVERIFY(contents.contains(QStringLiteral("The ship was renamed to the Heron.")));
        QVERIFY(contents.contains(QStringLiteral("The plan is to finish chapter two first.")));
        // Not remembered: the assistant's claim, small talk, a guess, a credential, a question.
        for (const QString &content : contents) {
            QVERIFY(!content.contains(QStringLiteral("Vexil")));
            QVERIFY(!content.contains(QStringLiteral("hunter22")));
            QVERIFY(!content.contains(QStringLiteral("traitor")));
            QVERIFY(!content.contains(QStringLiteral("duke's name")));
            QVERIFY(!content.contains(QStringLiteral("How are you")));
        }
        for (const auto &candidate : kept) {
            if (candidate.memory.content.contains(QStringLiteral("Heron"))) {
                QCOMPARE(candidate.memory.subject, QStringLiteral("ship"));
            }
            // A clause before the subject is not part of it.
            if (candidate.memory.content.contains(QStringLiteral("Swift"))) {
                QCOMPARE(candidate.memory.subject, QStringLiteral("party ship"));
            }
            if (candidate.memory.content.startsWith(QStringLiteral("From now on"))) {
                QCOMPARE(candidate.memory.kind, Memory::Kind::procedural);
            }
            if (candidate.memory.content.startsWith(QStringLiteral("The plan"))) {
                QCOMPARE(candidate.memory.kind, Memory::Kind::working);
                QCOMPARE(candidate.memory.chatId, QStringLiteral("chat-1"));
            }
            QCOMPARE(candidate.memory.origin, Memory::Origin::person);
        }
    }

    void formationIsIncrementalScopedAndOptional()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Ship log"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("For the record, the party's ship is called the Gull."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        // A message no run owned reaches no memory.
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The secret cove is called Saltmouth."), {}, {}, QStringLiteral("2026-12-01T10:00:02.000Z"));

        Memory::FormationResult first = Memory::formFromChat(database, chat);
        QCOMPARE(first.read, 2);
        QCOMPARE(first.created, 1);
        const QVariantList memories = Memory::list(database);
        QCOMPARE(memories.size(), 2); // the fact and the episode
        for (const QVariant &value : memories) {
            QCOMPARE(value.toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("agent-a"));
            QCOMPARE(value.toMap().value(QStringLiteral("hatId")).toString(), QStringLiteral("hat-1"));
            QVERIFY(!value.toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("Saltmouth")));
        }
        // Nothing new: nothing read, nothing written.
        QCOMPARE(Memory::formFromChat(database, chat).read, 0);
        QCOMPARE(Memory::list(database).size(), 2);

        // The renamed ship supersedes; the episode is refreshed, not duplicated.
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The party's ship is now called the Heron."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QStringLiteral("2026-12-02T10:00:00.000Z"));
        const Memory::FormationResult second = Memory::formFromChat(database, chat);
        QCOMPARE(second.superseded, 1);
        const QVariantList active = Memory::list(database);
        QCOMPARE(active.size(), 2);
        bool heron = false;
        for (const QVariant &value : active) {
            heron = heron || value.toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("Heron"));
        }
        QVERIFY(heron);

        // Turned off: nothing is read or formed.
        Memory::setFormationEnabled(database, false);
        QVERIFY(!Memory::formationEnabled(database));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Remember that the cook is called Pim."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QStringLiteral("2026-12-03T10:00:00.000Z"));
        QCOMPARE(Memory::formFromChat(database, chat).read, 0);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM messages WHERE memory_read_at IS NULL AND IFNULL(agent_id, '') <> ''")).scalar().toInt(), 1);
    }

    void credentialsAreNeverRemembered()
    {
        QVERIFY(Memory::looksLikeCredential(QStringLiteral("The deploy passphrase is Tamarind.")));
        QVERIFY(Memory::looksLikeCredential(QStringLiteral("My key is sk-abcdefghijklmnopqrstuvwxyz")));
        QVERIFY(!Memory::looksLikeCredential(QStringLiteral("The staging bridge number is 4471.")));
    }
    // Memories formed in a Library's conversations ride along with its
    // semantic index: they are embedded like Wiki records, found by meaning,
    // and their vectors' source rows go when they are forgotten.
    void memoriesAreEmbeddedWithTheirLibrary()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString libraryId = newId();
        database.prepare(QStringLiteral("INSERT INTO libraries (id, name, root_path) VALUES (?, 'Ember', ?)"))
            .bindAll({libraryId, m_directory.filePath(QStringLiteral("ember-%1").arg(m_counter))})
            .run();
        Memory::NewMemory heron = fact(QStringLiteral("After the refit the party's ship is called the Heron."), QStringLiteral("party ship"));
        heron.libraryId = libraryId;
        const QString heronId = Memory::remember(database, heron).memory.value(QStringLiteral("id")).toString();
        Memory::NewMemory elsewhere = fact(QStringLiteral("The bakery opens at seven."), QStringLiteral("opening time"));
        const QString elsewhereId = Memory::remember(database, elsewhere).memory.value(QStringLiteral("id")).toString();

        const Retrieval::EmbeddingConfig config;
        const QList<EmbeddingIndex::SourceText> pending = EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100);
        QStringList memoryIds;
        for (const EmbeddingIndex::SourceText &source : pending) {
            if (source.sourceType == Retrieval::SourceType::memory) {
                memoryIds.append(source.sourceId);
                QCOMPARE(source.scopeId, libraryId);
                QCOMPARE(source.contentHash, Memory::contentHash(source.content));
            }
        }
        // Only the memory formed in this Library.
        QCOMPARE(memoryIds, QStringList{heronId});

        // A vector along one axis; the query points the same way and shares no word.
        QVector<float> vector(config.dimensions, 0.0f);
        vector[3] = 1.0f;
        for (const EmbeddingIndex::SourceText &source : pending) {
            if (source.sourceType == Retrieval::SourceType::memory) {
                EmbeddingIndex::storeVector(database, source.contentHash, config, vector, 12);
                EmbeddingIndex::upsertSource(database, source);
            }
        }
        QVERIFY(EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100).isEmpty()
                || std::none_of(EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100).cbegin(),
                                EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100).cend(),
                                [](const EmbeddingIndex::SourceText &source) { return source.sourceType == Retrieval::SourceType::memory; }));

        Memory::SearchPolicy policy;
        policy.embeddingModel = config.model;
        policy.embeddingDimensions = config.dimensions;
        policy.embeddingInputVersion = config.inputVersion;
        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), libraryId, QString()};
        const Memory::SearchResult found = Memory::search(database, QStringLiteral("vessel name"), reader, policy, vector);
        QVERIFY(!found.hits.isEmpty());
        QCOMPARE(found.hits.first().memory.value(QStringLiteral("id")).toString(), heronId);
        QVERIFY(Memory::search(database, QStringLiteral("vessel name"), reader).hits.isEmpty()); // no shared words without the vector

        Memory::forget(database, heronId);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM embedding_sources WHERE source_type = 'memory'")).scalar().toInt(), 0);
        Q_UNUSED(elsewhereId);
    }

    void aLocalEmbeddingModelHasItsOwnIdentity()
    {
        const Retrieval::EmbeddingConfig openai = Retrieval::currentEmbeddingConfig();
        QCOMPARE(openai.provider, QStringLiteral("openai"));
        qputenv("ARCHIVIST_EMBEDDING_PROVIDER", "local");
        const Retrieval::EmbeddingConfig local = Retrieval::currentEmbeddingConfig();
        QCOMPARE(local.provider, QStringLiteral("local"));
        QCOMPARE(local.model, QStringLiteral("nomic-embed-text-v1.5"));
        QCOMPARE(local.dimensions, 768);
        QVERIFY(!(local == openai)); // switching re-indexes
        qputenv("ARCHIVIST_EMBEDDING_DIMENSIONS", "384");
        qputenv("ARCHIVIST_EMBEDDING_MODEL", "all-minilm");
        QCOMPARE(Retrieval::currentEmbeddingConfig().dimensions, 384);
        QCOMPARE(Retrieval::currentEmbeddingConfig().model, QStringLiteral("all-minilm"));
        qunsetenv("ARCHIVIST_EMBEDDING_PROVIDER");
        qunsetenv("ARCHIVIST_EMBEDDING_DIMENSIONS");
        qunsetenv("ARCHIVIST_EMBEDDING_MODEL");
    }
};

QTEST_GUILESS_MAIN(CoreMemoryTest)
#include "core_memory_test.moc"
