// Persistent memory (Core/Domains/Memory): storage, scopes, supersession,
// correction and forgetting, retrieval, and formation from conversations.
#include "Core/Database/core_database.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Memory/memory_admission.h"
#include "Core/Domains/Memory/memory_formation.h"
#include "Core/Domains/Memory/memory_model_formation.h"
#include "Core/Domains/Memory/memory_retrieval.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

// A model answer for modelProposalsMustBeGroundedInThePersonsWords: prose
// and a fence around the JSON, as small models write it.
static const char *const groundingAnswer =
    "Here you go:\n"
    "```json\n"
    "{\"memories\":[\n"
    " {\"message\":1,\"evidence\":\"park all of the renderer work till spring\",\"statement\":\"Renderer work is parked till spring.\",\"subject\":\"renderer work\",\"property\":\"schedule\",\"type\":\"decision\"},\n"
    " {\"message\":1,\"evidence\":\"we'll put the winter into the save system\",\"statement\":\"The winter goes into the save system.\",\"subject\":\"save system\",\"property\":\"schedule\",\"type\":\"plan\"},\n"
    " {\"message\":1,\"evidence\":\"the renderer is written in Rust\",\"statement\":\"The renderer is written in Rust.\",\"subject\":\"renderer\",\"property\":\"technology\",\"type\":\"fact\"},\n"
    " {\"message\":1,\"evidence\":\"park all of the renderer work\",\"statement\":\"The studio is moving to Unreal Engine next quarter.\",\"subject\":\"engine\",\"property\":\"technology\",\"type\":\"decision\"},\n"
    " {\"message\":2,\"evidence\":\"what if the save files were just sqlite\",\"statement\":\"Save files could be SQLite.\",\"subject\":\"save files\",\"property\":\"technology\",\"type\":\"hypothetical\"},\n"
    " {\"message\":7,\"evidence\":\"anything\",\"statement\":\"Something unrelated entirely.\",\"subject\":\"x\",\"property\":\"\",\"type\":\"fact\"},\n"
    " {\"message\":1,\"evidence\":\"park all of the renderer work till spring\",\"statement\":\"Renderer work is parked till spring.\",\"subject\":\"renderer work\",\"property\":\"schedule\",\"type\":\"decision\"}\n"
    "]}\n"
    "```";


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

        // Forgetting the correction forgets the fact: the wrong text it
        // corrected goes too (it never comes back as current), with no trace.
        database.prepare(QStringLiteral("INSERT INTO embedding_sources (source_type, source_id, scope_type, scope_id, content_hash) VALUES ('memory', ?, 'memory', 'x', 'h')"))
            .bind(1, corrected.value(QStringLiteral("id")))
            .run();
        QCOMPARE(Memory::memory(database, originalId).value(QStringLiteral("reviewStatus")).toString(), QStringLiteral("rejected"));
        Memory::forget(database, corrected.value(QStringLiteral("id")).toString());
        QVERIFY_THROWS_EXCEPTION(CoreError, Memory::memory(database, originalId));
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM memory_search_rows WHERE memory_id = ?")).bind(1, corrected.value(QStringLiteral("id"))).scalar().toInt(), 0);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM memory_search")).scalar().toInt(), database.prepare(QStringLiteral("SELECT COUNT(*) FROM memories")).scalar().toInt());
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
                    for (const QString &library : QStringList{QString(), QStringLiteral("library-x")}) {
                        for (const QString &review : QStringList{QStringLiteral("unreviewed"), QStringLiteral("approved"), QStringLiteral("rejected")}) {
                            if (scope == Memory::Scope::library && library.isEmpty()) {
                                continue;
                            }
                            Memory::NewMemory memory = fact(QStringLiteral("Memory %1 owned by %2 %3 %4 %5 lantern.").arg(scope, agent, hat, library, review), {});
                            memory.scope = scope;
                            memory.agentId = agent;
                            memory.hatId = scope == Memory::Scope::hat && hat.isEmpty() ? QStringLiteral("hat-2") : hat;
                            memory.libraryId = library;
                            memory.reviewStatus = review;
                            Memory::remember(database, memory);
                            ++written;
                            // A personal one beside it (device-only).
                            Memory::NewMemory personal = memory;
                            personal.content = QStringLiteral("My therapist %1 %2 %3 %4 %5 sees me on Tuesdays.").arg(scope, agent, hat, library, review);
                            personal.personAuthored = true;
                            personal.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("chat-message")}, {QStringLiteral("messageId"), newId()}}};
                            if (Memory::remember(database, personal).memory.value(QStringLiteral("sensitivity")).toString() == QStringLiteral("personal")) {
                                ++written;
                            }
                        }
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
                  for (const QString &library : QStringList{QStringLiteral("library-x"), QStringLiteral("library-y"), QString()}) {
                   for (const bool external : {false, true}) {
                    Memory::Reader reader{agent, hat, library, chat};
                    reader.external = external;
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
                    // Nothing restricted to library-x is read anywhere else.
                    if (library != QStringLiteral("library-x")) {
                        for (const QString &id : std::as_const(actual)) {
                            QVERIFY(Memory::memory(database, id).value(QStringLiteral("libraryId")).toString().isEmpty());
                        }
                    }
                    // Nothing personal is read for a model off this computer.
                    for (const QString &id : std::as_const(actual)) {
                        QVERIFY(!external || Memory::memory(database, id).value(QStringLiteral("sensitivity")).toString() != QStringLiteral("personal"));
                    }
                   }
                  }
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
        // A rejected memory never comes back; what it had replaced holds
        // again (it was the last true statement).
        Memory::review(database, current.hits.first().memory.value(QStringLiteral("id")).toString(), QStringLiteral("rejected"));
        const auto afterReject = Memory::search(database, QStringLiteral("What is the ship called?"), reader);
        QCOMPARE(afterReject.hits.size(), 1);
        QVERIFY(!afterReject.hits.first().memory.value(QStringLiteral("content")).toString().contains(QStringLiteral("Heron")));
    }

    // Changes the rules can place (a quantity, a move, a time) replace the
    // old value. A stated change the slots can't match to the old value
    // ("is dark", then "is now light"; "Dana Reyes is the art lead", then
    // "Dana Reyes is now the producer"; a reporting line turned round)
    // leaves the old fact current but quoted with the change, so neither is
    // presented as certain. Only a change this reader may read is quoted,
    // and a personal one never to a model off this computer.
    // Duplicates are proposed only between memories the same readers read
    // (a conversation's working note is read only in that conversation),
    // every current memory of the Library is compared, not only the newest
    // few hundred, and the result is the same as comparing every pair.
    void duplicatesStayWithOneReaderAndReachEveryMemory()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString library = QStringLiteral("lib-dup");
        int day = 0;
        const auto note = [&](const QString &content, const QString &chat = {}, const QString &subject = {}) {
            Memory::NewMemory memory = fact(content, subject.isEmpty() ? QStringLiteral("note %1").arg(day) : subject,
                                            QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC).addSecs(60 * day++).toString(Qt::ISODateWithMs));
            memory.libraryId = library;
            memory.chatId = chat;
            const auto result = Memory::remember(database, memory);
            database.prepare(QStringLiteral("UPDATE memories SET created_at = valid_from WHERE id = ?")).bind(1, result.memory.value(QStringLiteral("id"))).run();
            return result.memory.value(QStringLiteral("id")).toString();
        };
        // The oldest pair: past the newest 400.
        const QString oldA = note(QStringLiteral("The kiln at the studio fires to cone six every Thursday night."));
        const QString oldB = note(QStringLiteral("Every Thursday night the studio kiln fires to cone six."));
        // One working note in each of two conversations.
        note(QStringLiteral("The draft outline has five chapters about the river towns."), QStringLiteral("chat-one"));
        note(QStringLiteral("The draft outline has five chapters about the river towns."), QStringLiteral("chat-two"));
        // Groups of three notes built from nine shared words, some with one
        // word swapped (9 of 11 words shared: still a duplicate) or two (7 of
        // 11: not one).
        quint32 seed = 7;
        const auto next = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        for (int group = 0; group < 150; ++group) {
            QStringList base;
            for (int word = 0; word < 9; ++word) {
                base.append(QStringLiteral("word%1").arg(next() % 400));
            }
            for (int copy = 0; copy < 3; ++copy) {
                QStringList words = base;
                const int swaps = int(next() % 3);
                for (int swap = 0; swap < swaps; ++swap) {
                    words[int(next() % words.size())] = QStringLiteral("word%1").arg(400 + next() % 400);
                }
                note(words.join(QLatin1Char(' ')) + QLatin1Char('.'));
            }
        }

        const QList<Memory::DuplicateGroup> groups = Memory::duplicates(database, library);
        const auto groupWith = [&groups](const QString &id) {
            for (const auto &group : groups) {
                if (group.memoryIds.contains(id)) {
                    return group.memoryIds;
                }
            }
            return QStringList{};
        };
        QVERIFY2(groupWith(oldA).contains(oldB), "the oldest pair is compared too");
        for (const auto &group : groups) {
            QVERIFY2(!group.content.contains(QStringLiteral("draft outline")), "two conversations' notes are not one reader's");
        }

        // Every pair, the same way: same reader, word overlap >= 0.8, newest
        // first, each memory in one group at most.
        const QList<QVariantMap> rows = database
                                            .prepare(QStringLiteral("SELECT id, kind, scope, IFNULL(agent_id, '') AS agent, IFNULL(hat_id, '') AS hat, IFNULL(chat_id, '') AS chat, content "
                                                                    "FROM memories WHERE library_id = ? AND status = 'active' AND review_status != 'rejected' AND kind != 'episodic' "
                                                                    "ORDER BY created_at DESC, id"))
                                            .bind(1, library)
                                            .all();
        QList<QSet<QString>> words;
        for (const auto &row : rows) {
            words.append(Memory::contentWords(row.value(QStringLiteral("content")).toString()));
        }
        QList<QStringList> expected;
        QSet<int> grouped;
        for (int i = 0; i < rows.size(); ++i) {
            if (grouped.contains(i) || words[i].size() < 3) {
                continue;
            }
            QStringList ids;
            for (int j = i + 1; j < rows.size(); ++j) {
                bool same = true;
                for (const char *key : {"kind", "scope", "agent", "hat", "chat"}) {
                    same = same && rows[i].value(QLatin1String(key)) == rows[j].value(QLatin1String(key));
                }
                if (grouped.contains(j) || !same || words[j].isEmpty()) {
                    continue;
                }
                const double overlap = double(QSet<QString>(words[i]).intersect(words[j]).size()) / double(QSet<QString>(words[i]).unite(words[j]).size());
                if (overlap >= 0.8) {
                    if (ids.isEmpty()) {
                        ids.append(rows[i].value(QStringLiteral("id")).toString());
                    }
                    ids.append(rows[j].value(QStringLiteral("id")).toString());
                    grouped.insert(j);
                }
            }
            if (!ids.isEmpty()) {
                grouped.insert(i);
                expected.append(ids);
            }
        }
        QList<QStringList> actual;
        for (const auto &group : groups) {
            actual.append(group.memoryIds);
        }
        QVERIFY2(expected.size() > 5, "the set has duplicates to find");
        QCOMPARE(actual, expected);
    }

    void aChangeThatMayHaveOvertakenAFactIsQuotedWithIt()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::Conversation conversation;
        conversation.chatId = QStringLiteral("chat-1");
        conversation.agentId = QStringLiteral("agent-a");
        conversation.hatId = QStringLiteral("hat-1");
        const auto say = [&](const QString &content, const QString &day) {
            conversation.messages.append({newId(), QStringLiteral("user"), content, QStringLiteral("2026-11-%1T10:00:00.000Z").arg(day)});
        };
        say(QStringLiteral("The default theme is dark."), QStringLiteral("01"));
        say(QStringLiteral("Dana Reyes is the art lead."), QStringLiteral("01"));
        say(QStringLiteral("Juno Hale reports to Pell Orrin."), QStringLiteral("01"));
        say(QStringLiteral("The team has six engineers."), QStringLiteral("01"));
        say(QStringLiteral("The servers are hosted in Frankfurt."), QStringLiteral("01"));
        say(QStringLiteral("Standup is at 9:30."), QStringLiteral("01"));
        say(QStringLiteral("The default theme is now light."), QStringLiteral("10"));
        say(QStringLiteral("Dana Reyes is now the producer."), QStringLiteral("10"));
        say(QStringLiteral("Pell Orrin now reports to Juno Hale."), QStringLiteral("10"));
        say(QStringLiteral("The team grew to eight engineers."), QStringLiteral("10"));
        say(QStringLiteral("We moved the servers to Dublin."), QStringLiteral("10"));
        say(QStringLiteral("Standup moves to 10:15 from Monday."), QStringLiteral("10"));
        const QList<Memory::Candidate> formed = Memory::extract(conversation);
        QCOMPARE(formed.size(), 12);
        for (const Memory::Candidate &candidate : formed) {
            Memory::remember(database, candidate.memory);
        }
        // Another Hat's later change is not this Hat's to quote.
        Memory::remember(database, fact(QStringLiteral("The default theme is now blue."), QStringLiteral("default theme"), QStringLiteral("2026-11-12T10:00:00.000Z"),
                                        QStringLiteral("agent-a"), QStringLiteral("hat-2")));

        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), QString(), QString()};
        const auto current = [&](const QString &question) {
            QStringList texts;
            for (const Memory::Hit &hit : Memory::search(database, question, reader).hits) {
                if (!hit.historical) {
                    texts.append(Memory::render(hit));
                }
            }
            return texts.join(QLatin1Char('\n'));
        };
        const QString theme = current(QStringLiteral("What is the default theme?"));
        QVERIFY2(theme.contains(QStringLiteral("The default theme is dark.\n(May have changed since 2026-11-10: The default theme is now light.)")), qPrintable(theme));
        QVERIFY(!theme.contains(QStringLiteral("blue")));
        const QString dana = current(QStringLiteral("What is Dana Reyes's role?"));
        QVERIFY2(dana.contains(QStringLiteral("Dana Reyes is the art lead.\n(May have changed since 2026-11-10: Dana Reyes is now the producer.)")), qPrintable(dana));
        const QString reporting = current(QStringLiteral("Who does Pell Orrin report to?"));
        QVERIFY2(reporting.contains(QStringLiteral("Juno Hale reports to Pell Orrin.\n(May have changed since 2026-11-10: Pell Orrin now reports to Juno Hale.)")),
                 qPrintable(reporting));
        // Replaced outright: the old value is history, not current.
        const QString team = current(QStringLiteral("How many engineers are on the team?"));
        QVERIFY2(team.contains(QStringLiteral("eight")) && !team.contains(QStringLiteral("six")), qPrintable(team));
        const QString servers = current(QStringLiteral("Where are the servers hosted?"));
        QVERIFY2(servers.contains(QStringLiteral("Dublin")) && !servers.contains(QStringLiteral("Frankfurt")), qPrintable(servers));
        const QString standup = current(QStringLiteral("What time is standup?"));
        QVERIFY2(standup.contains(QStringLiteral("10:15")) && !standup.contains(QStringLiteral("9:30")), qPrintable(standup));

        // A personal change is quoted on this computer, never off it.
        Memory::remember(database, fact(QStringLiteral("The weekly appointment is early."), QStringLiteral("weekly appointment"), QStringLiteral("2026-11-01T10:00:00.000Z")));
        Memory::NewMemory personal = fact(QStringLiteral("The weekly appointment is now my therapy session for depression."), QStringLiteral("weekly appointment"),
                                          QStringLiteral("2026-11-10T10:00:00.000Z"));
        personal.personAuthored = true;
        QCOMPARE(Memory::remember(database, personal).memory.value(QStringLiteral("sensitivity")).toString(), QStringLiteral("personal"));
        QVERIFY(current(QStringLiteral("When is the weekly appointment?")).contains(QStringLiteral("May have changed since")));
        Memory::Reader offDevice = reader;
        offDevice.external = true;
        for (const Memory::Hit &hit : Memory::search(database, QStringLiteral("When is the weekly appointment?"), offDevice).hits) {
            QVERIFY2(!Memory::render(hit).contains(QStringLiteral("therapy")), qPrintable(Memory::render(hit)));
        }
    }

    // A model's answer is a proposal: every item must quote the person's
    // own words and say nothing the message doesn't. Rambling speech is
    // understood by the model; what it makes up is dropped here.
    void modelProposalsMustBeGroundedInThePersonsWords()
    {
        namespace MF = Memory::ModelFormation;
        Memory::Conversation conversation;
        conversation.chatId = QStringLiteral("chat-1");
        conversation.title = QStringLiteral("Engine roadmap");
        conversation.agentId = QStringLiteral("agent-a");
        conversation.hatId = QStringLiteral("hat-1");
        const auto add = [&](const QString &role, const QString &content) {
            conversation.messages.append({newId(), role, content, QStringLiteral("2026-12-01T10:00:00.000Z")});
        };
        add(QStringLiteral("assistant"), QStringLiteral("Want me to keep pushing on the shadow pass?"));
        add(QStringLiteral("user"), QStringLiteral("ugh honestly no, the renderer has eaten my whole autumn, park all of the renderer work till spring and "
                                                   "we'll put the winter into the save system instead"));
        add(QStringLiteral("user"), QStringLiteral("what if the save files were just sqlite though"));
        const MF::Prepared prepared = MF::input(conversation, false, 6000);
        QCOMPARE(prepared.messageIndexes, (QList<int>{1, 2}));
        QVERIFY(prepared.text.contains(QStringLiteral("[1] ugh honestly no")));
        QVERIFY(prepared.text.contains(QStringLiteral("for context only")));

        const QString answer = QString::fromUtf8(groundingAnswer);
        const MF::Parsed parsed = MF::parse(answer, conversation, prepared, QStringLiteral("local-ai"));
        QVERIFY2(parsed.error.isEmpty(), qPrintable(parsed.error));
        QCOMPARE(parsed.proposed, 7);
        QCOMPARE(parsed.candidates.size(), 2);
        QCOMPARE(parsed.rejected, 5);
        QVERIFY(parsed.reasons.contains(QStringLiteral("evidence not in the message")));
        QVERIFY(parsed.reasons.contains(QStringLiteral("statement not grounded in the message")));
        QVERIFY(parsed.reasons.contains(QStringLiteral("not stated by the person")));
        QVERIFY(parsed.reasons.contains(QStringLiteral("unknown message")));
        QVERIFY(parsed.reasons.contains(QStringLiteral("repeated")));
        const Memory::NewMemory &decision = parsed.candidates.at(0).memory;
        QCOMPARE(decision.statementType, Memory::StatementType::decision);
        QCOMPARE(decision.property, QStringLiteral("schedule"));
        QCOMPARE(decision.formedBy, QStringLiteral("local-ai"));
        QCOMPARE(decision.origin, Memory::Origin::observed);
        QCOMPARE(decision.sources.first().toMap().value(QStringLiteral("messageId")).toString(), conversation.messages.at(1).id);
        QCOMPARE(parsed.candidates.at(1).memory.kind, Memory::Kind::working);
        QCOMPARE(parsed.candidates.at(1).memory.chatId, QStringLiteral("chat-1"));

        QVERIFY(!MF::parse(QStringLiteral("I couldn't find anything."), conversation, prepared, QStringLiteral("local-ai")).error.isEmpty());
        QVERIFY(!MF::parse(QStringLiteral(R"({"items":[]})"), conversation, prepared, QStringLiteral("local-ai")).error.isEmpty());
        QVERIFY(MF::parse(QStringLiteral(R"({"memories":[]})"), conversation, prepared, QStringLiteral("local-ai")).error.isEmpty());

        // Admission still has the last word: a model can't smuggle a credential.
        Memory::Conversation secret = conversation;
        secret.messages = {{newId(), QStringLiteral("user"), QStringLiteral("ok the staging deploy token is ghp_9Fq2LmZx7RtYw3KpVb8NcD4sHj6Ua1EoGi0T, keep it handy"),
                            QStringLiteral("2026-12-01T10:00:00.000Z")}};
        const MF::Prepared redacted = MF::input(secret, true, 6000);
        QVERIFY(!redacted.text.contains(QStringLiteral("ghp_")));
        QVERIFY(redacted.isEmpty());
        const MF::Prepared forced{QStringLiteral("x"), {0}, 0};
        const MF::Parsed smuggled = MF::parse(QStringLiteral(R"({"memories":[{"message":1,"evidence":"the staging deploy token is ghp_9Fq2LmZx7RtYw3KpVb8NcD4sHj6Ua1EoGi0T","statement":"The staging deploy token is ghp_9Fq2LmZx7RtYw3KpVb8NcD4sHj6Ua1EoGi0T.","subject":"staging deploy token","property":"","type":"fact"}]})"),
                                              secret, forced, QStringLiteral("cloud-ai"));
        QCOMPARE(smuggled.candidates.size(), 0);
        QVERIFY(smuggled.reasons.contains(QStringLiteral("refused by admission")));
    }

    // Two mistakes a small local model made on the formation benchmark: a
    // "fact" with a number it made up, taken from a question, and a guess
    // stored as a fact.
    void modelProposalsFromQuestionsOrGuessesAreHeldBack()
    {
        namespace MF = Memory::ModelFormation;
        Memory::Conversation conversation;
        conversation.chatId = QStringLiteral("chat-1");
        conversation.agentId = QStringLiteral("agent-a");
        conversation.hatId = QStringLiteral("hat-1");
        conversation.messages = {
            {newId(), QStringLiteral("user"), QStringLiteral("what's the default port for the dev server?"), QStringLiteral("2026-12-01T10:00:00.000Z")},
            {newId(), QStringLiteral("user"), QStringLiteral("I'm pretty sure the conference is in Lisbon this year but I haven't checked"), QStringLiteral("2026-12-01T10:01:00.000Z")},
            {newId(), QStringLiteral("user"), QStringLiteral("we are not using Kubernetes, a single VM is plenty"), QStringLiteral("2026-12-01T10:02:00.000Z")},
        };
        const MF::Prepared prepared = MF::input(conversation, false, 6000);
        const MF::Parsed parsed = MF::parse(QStringLiteral(
            R"({"memories":[{"message":1,"evidence":"the default port for the dev server","statement":"The default port for the dev server is 8080.","subject":"dev server","property":"","type":"fact"},)"
            R"({"message":2,"evidence":"the conference is in Lisbon this year","statement":"The conference is in Lisbon this year.","subject":"conference","property":"location","type":"fact"},)"
            R"({"message":2,"evidence":"pretty sure the conference is in Lisbon this year","statement":"The conference is probably in Lisbon this year.","subject":"conference","property":"location","type":"fact"},)"
            R"({"message":3,"evidence":"a single VM is plenty","statement":"A single VM runs it on Azure.","subject":"hosting","property":"technology","type":"decision"},)"
            R"({"message":3,"evidence":"we are not using Kubernetes a single VM is plenty","statement":"A single VM is plenty, not Kubernetes.","subject":"hosting","property":"technology","type":"decision"}]})"),
            conversation, prepared, QStringLiteral("local-ai"));
        QVERIFY(parsed.reasons.contains(QStringLiteral("from a question")));
        QVERIFY(parsed.reasons.contains(QStringLiteral("names or numbers not in the message")));
        // A guess said as a certainty is refused; said as a guess, it is
        // kept as an assumption.
        QVERIFY(parsed.reasons.contains(QStringLiteral("certainty added")));
        QVERIFY2(parsed.candidates.size() == 2, qPrintable(parsed.reasons.join(QStringLiteral(", "))));
        QCOMPARE(parsed.candidates.at(0).memory.content, QStringLiteral("The conference is probably in Lisbon this year."));
        QCOMPARE(parsed.candidates.at(0).memory.statementType, Memory::StatementType::assumption);
        QVERIFY(parsed.candidates.at(0).memory.confidence < 0.5);
        // Punctuation the model dropped from its quote doesn't matter.
        QCOMPARE(parsed.candidates.at(1).memory.statementType, Memory::StatementType::decision);
    }

    // A proposal can share nearly every word with what the person said and
    // still say the opposite. Each pair is a wrong statement a model could
    // propose and a faithful one; only the faithful one is kept. (The full
    // set is lab/datasets/archivist-grounding, run with --strategies injected.)
    void modelProposalsThatInvertWhatWasSaidAreRefused()
    {
        namespace MF = Memory::ModelFormation;
        struct Pair
        {
            QString message;
            QString evidence;
            QString wrong;
            QString wrongType;
            QString reason;
            QString faithful;
            QString faithfulType;
        };
        const QList<Pair> pairs{
            {"We are not using Postgres for the archive, it stays on SQLite.", "We are not using Postgres for the archive", "The archive uses Postgres.", "fact",
             "negation differs", "The archive does not use Postgres.", "fact"},
            {"Pell reports to Odo now.", "Pell reports to Odo now", "Odo reports to Pell.", "fact", "relation reversed", "Pell reports to Odo.", "fact"},
            {"We cut the budget from 40 to 25 thousand.", "We cut the budget from 40 to 25 thousand", "The budget rose from 25 to 40 thousand.", "fact",
             "direction differs", "The budget was cut from 40 to 25 thousand.", "fact"},
            {"I'm weighing Lisbon against Porto for the offsite.", "I'm weighing Lisbon against Porto for the offsite", "The offsite will be in Lisbon.", "decision",
             "considered, not chosen", "Lisbon and Porto are being weighed for the offsite.", "observation"},
            {"If the grant comes through, we'll hire a second illustrator.", "we'll hire a second illustrator", "We will hire a second illustrator.", "plan",
             "condition dropped", "If the grant comes through, a second illustrator will be hired.", "plan"},
            {"Odo used to run the night shift.", "Odo used to run the night shift", "Odo runs the night shift.", "fact", "past stated as current",
             "Odo used to run the night shift.", "fact"},
            {"Dana might take over the map work.", "Dana might take over the map work", "Dana will take over the map work.", "decision", "certainty added",
             "Dana might take over the map work.", "assumption"},
            {"The Tuesday standup is cancelled for good.", "The Tuesday standup is cancelled for good", "There is a standup every Tuesday.", "fact",
             "negation differs", "The Tuesday standup is cancelled for good.", "decision"},
            {"Sam thinks the launch is in May.", "Sam thinks the launch is in May", "The launch is in May.", "fact", "someone else's claim stated as fact",
             "Sam thinks the launch is in May.", "observation"},
            {"Only the Windows build is signed.", "Only the Windows build is signed", "The builds are all signed.", "fact", "quantifier changed",
             "Only the Windows build is signed.", "fact"},
            {"According to Pell, the crane is rated for 40 tonnes.", "the crane is rated for 40 tonnes", "The crane is rated for 40 tonnes.", "fact",
             "someone else's claim stated as fact", "Pell says the crane is rated for 40 tonnes.", "observation"},
            {"Odo joked \"we'll be done by Monday\".", "we'll be done by Monday", "The work will be done by Monday.", "plan", "someone else's claim stated as fact",
             "Odo joked that the work would be done by Monday.", "observation"},
            {"Sorry, I meant version 3.2, not 3.1.", "I meant version 3.2, not 3.1", "The version is 3.1.", "fact", "says what the person corrected",
             "The version is 3.2.", "fact"},
            {"The route is 12 miles long.", "The route is 12 miles long", "The route is 12 km long.", "fact", "unit changed", "The route is 12 miles long.", "fact"},
            {"The Gull sails at nine. The Vasa sails at noon.", "The Gull sails at nine", "The Gull sails at noon.", "fact",
             "joins facts from different sentences", "The Vasa sails at noon.", "fact"},
        };
        QStringList failures;
        for (const Pair &pair : pairs) {
            Memory::Conversation conversation;
            conversation.chatId = QStringLiteral("chat-1");
            conversation.agentId = QStringLiteral("agent-a");
            conversation.hatId = QStringLiteral("hat-1");
            conversation.messages = {{newId(), QStringLiteral("user"), pair.message, QStringLiteral("2026-12-01T10:00:00.000Z")}};
            const MF::Prepared prepared = MF::input(conversation, false, 6000);
            const auto item = [&](const QString &statement, const QString &type) {
                // The faithful one quotes the clause it restates.
                const QString evidence = statement == pair.faithful && pair.reason == QStringLiteral("joins facts from different sentences")
                    ? QStringLiteral("The Vasa sails at noon")
                    : pair.evidence;
                return QJsonObject{{QStringLiteral("message"), 1}, {QStringLiteral("evidence"), evidence}, {QStringLiteral("statement"), statement},
                                   {QStringLiteral("subject"), QString()}, {QStringLiteral("property"), QString()}, {QStringLiteral("type"), type}};
            };
            const QString answer = QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("memories"),
                QJsonArray{item(pair.wrong, pair.wrongType), item(pair.faithful, pair.faithfulType)}}}).toJson());
            const MF::Parsed parsed = MF::parse(answer, conversation, prepared, QStringLiteral("local-ai"));
            if (parsed.candidates.size() != 1 || parsed.candidates.first().memory.content != pair.faithful || parsed.reasons != QStringList{pair.reason}) {
                QStringList kept;
                for (const Memory::Candidate &candidate : parsed.candidates) {
                    kept.append(candidate.memory.content);
                }
                failures.append(QStringLiteral("%1 -> kept [%2], refused because [%3]").arg(pair.message, kept.join(QStringLiteral(" | ")), parsed.reasons.join(QStringLiteral(", "))));
            }
        }
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));

        // A story's fact labelled a fact is kept as fiction (the label goes
        // with it to the model); one still being weighed is not a decision.
        Memory::Conversation story;
        story.chatId = QStringLiteral("chat-2");
        story.messages = {{newId(), QStringLiteral("user"), QStringLiteral("In my novel the lighthouse keeper is a smuggler, and we are weighing Lisbon against Porto for the book launch."),
                           QStringLiteral("2026-12-01T10:00:00.000Z")}};
        const MF::Parsed labelled = MF::parse(QStringLiteral(
            R"({"memories":[{"message":1,"evidence":"In my novel the lighthouse keeper is a smuggler","statement":"The lighthouse keeper is a smuggler.","type":"fact"},)"
            R"({"message":1,"evidence":"we are weighing Lisbon against Porto for the book launch","statement":"Lisbon and Porto are being weighed for the book launch.","type":"decision"}]})"),
            story, MF::input(story, false, 6000), QStringLiteral("local-ai"));
        QVERIFY2(labelled.candidates.size() == 2, qPrintable(labelled.reasons.join(QStringLiteral(", "))));
        QCOMPARE(labelled.candidates.at(0).memory.statementType, Memory::StatementType::fiction);
        QCOMPARE(labelled.candidates.at(1).memory.statementType, Memory::StatementType::observation);

        // A model that quoted the wrong sentence of a longer message is
        // judged by the sentence that holds what it said.
        Memory::Conversation ramble;
        ramble.chatId = QStringLiteral("chat-3");
        ramble.messages = {{newId(), QStringLiteral("user"), QStringLiteral("ugh no, honestly the renderer has eaten my whole autumn. let's leave all the rendering work alone until spring"),
                            QStringLiteral("2026-12-01T10:00:00.000Z")}};
        const MF::Parsed misquoted = MF::parse(QStringLiteral(
            R"({"memories":[{"message":1,"evidence":"the renderer has eaten my whole autumn","statement":"The rendering work is left alone until spring.","type":"decision"}]})"),
            ramble, MF::input(ramble, false, 6000), QStringLiteral("local-ai"));
        QVERIFY2(misquoted.candidates.size() == 1, qPrintable(misquoted.reasons.join(QStringLiteral(", "))));
    }

    // Adaptive sends a model only what the rules couldn't handle.
    void adaptiveFormationAsksOnlyAboutWhatRulesMissed()
    {
        namespace MF = Memory::ModelFormation;
        Memory::Conversation conversation;
        conversation.chatId = QStringLiteral("chat-1");
        conversation.agentId = QStringLiteral("agent-a");
        conversation.hatId = QStringLiteral("hat-1");
        const auto add = [&](const QString &role, const QString &content) {
            conversation.messages.append({newId(), role, content, QStringLiteral("2026-12-01T10:00:00.000Z")});
        };
        add(QStringLiteral("user"), QStringLiteral("Remember that the release train is called Larkspur."));
        add(QStringLiteral("user"), QStringLiteral("thanks!"));
        add(QStringLiteral("user"), QStringLiteral("How do I rebase onto main?"));
        add(QStringLiteral("user"), QStringLiteral("eh scratch the Tuesday standup, mornings are dead for me, let's just do async notes in the channel"));
        add(QStringLiteral("assistant"), QStringLiteral("Sure, from now on we use async notes."));
        const QList<Memory::Candidate> rules = Memory::extract(conversation);
        QCOMPARE(MF::needsModel(conversation, rules), QList<int>{3});
        const MF::Prepared prepared = MF::input(conversation, false, 6000, {3});
        QCOMPARE(prepared.messageIndexes, QList<int>{3});
        QVERIFY(!prepared.text.contains(QStringLiteral("Larkspur")));

        // Merging keeps one copy of what both found.
        Memory::Candidate same = rules.first();
        same.rule = QStringLiteral("local-ai");
        QCOMPARE(MF::merged(rules, {same}).size(), rules.size());
    }

    // The daily budget holds, and usage a provider never reported is
    // counted as unreported, not as zero tokens.
    void formationBudgetHoldsAndUnknownUsageStaysUnknown()
    {
        namespace MF = Memory::ModelFormation;
        CoreDatabase database;
        freshDatabase(database);
        MF::Settings settings = MF::settings(database);
        QCOMPARE(settings.strategy, MF::Strategy::staticRules);
        settings.strategy = MF::Strategy::adaptive;
        settings.dailyRequestLimit = 2;
        MF::setSettings(database, settings);
        QCOMPARE(MF::settings(database).strategy, MF::Strategy::adaptive);
        QVERIFY(Memory::formationEnabled(database));
        QVERIFY(MF::reserveRequest(database, MF::settings(database)));
        QVERIFY(MF::reserveRequest(database, MF::settings(database)));
        QVERIFY(!MF::reserveRequest(database, MF::settings(database)));
        MF::recordUsage(database, 120, 30);
        MF::recordUsage(database, -1, -1);
        const MF::Usage used = MF::usage(database);
        QCOMPARE(used.requests, 2);
        QCOMPARE(used.inputTokens, 120);
        QCOMPARE(used.unreportedRequests, 1);
        // Changing the strategy kept the other profile settings.
        Memory::setFormationEnabled(database, false);
        QCOMPARE(MF::settings(database).strategy, MF::Strategy::adaptive);
        Memory::setFormationEnabled(database, true);
    }

    void theMemoryViewsFiltersCountsAndFacetsAgree()
    {
        CoreDatabase database;
        freshDatabase(database);
        // Two Agents, two Hats, two Libraries, two kinds; one learned long ago.
        QStringList ids;
        for (int i = 0; i < 12; ++i) {
            Memory::NewMemory memory = fact(QStringLiteral("Note %1 about the lantern room number %2.").arg(i).arg(i * 7), QStringLiteral("lantern %1").arg(i), {},
                                            i % 2 == 0 ? QStringLiteral("agent-a") : QStringLiteral("agent-b"), i % 3 == 0 ? QStringLiteral("hat-1") : QStringLiteral("hat-2"));
            memory.libraryId = i < 6 ? QStringLiteral("library-x") : QStringLiteral("library-y");
            memory.kind = i % 4 == 0 ? Memory::Kind::procedural : Memory::Kind::semantic;
            ids.append(Memory::remember(database, memory).memory.value(QStringLiteral("id")).toString());
        }
        database.prepare(QStringLiteral("UPDATE memories SET created_at = '2020-01-01T00:00:00.000Z' WHERE id = ?")).bind(1, ids.at(1)).run();
        Memory::archive(database, ids.at(2));

        const QList<QVariantMap> filters{
            {},
            {{QStringLiteral("agentId"), QStringLiteral("agent-a")}},
            {{QStringLiteral("hatId"), QStringLiteral("hat-1")}},
            {{QStringLiteral("libraryId"), QStringLiteral("library-y")}},
            {{QStringLiteral("kind"), Memory::Kind::procedural}},
            {{QStringLiteral("since"), QStringLiteral("2025-01-01T00:00:00.000Z")}},
            {{QStringLiteral("agentId"), QStringLiteral("agent-b")}, {QStringLiteral("libraryId"), QStringLiteral("library-x")}, {QStringLiteral("query"), QStringLiteral("lantern")}},
        };
        for (const QVariantMap &filter : filters) {
            const QVariantMap counts = Memory::counts(database, filter);
            for (const QString &status : {QStringLiteral("active"), QStringLiteral("archived"), QStringLiteral("superseded")}) {
                QVariantMap listed = filter;
                listed.insert(QStringLiteral("status"), status);
                QCOMPARE(counts.value(status).toInt(), int(Memory::list(database, listed).size()));
            }
        }
        // Learned-since leaves out the old one and nothing else.
        QCOMPARE(Memory::counts(database, {{QStringLiteral("since"), QStringLiteral("2025-01-01T00:00:00.000Z")}}).value(QStringLiteral("active")).toInt(), 10);
        QCOMPARE(Memory::counts(database, {}).value(QStringLiteral("active")).toInt(), 11);

        // Facets count current memories only, largest first.
        const QVariantMap facets = Memory::facets(database);
        int agentTotal = 0;
        for (const QVariant &agent : facets.value(QStringLiteral("agents")).toList()) {
            agentTotal += agent.toMap().value(QStringLiteral("count")).toInt();
        }
        QCOMPARE(agentTotal, 11);
        const QVariantList libraries = facets.value(QStringLiteral("libraries")).toList();
        QCOMPARE(libraries.size(), 2);
        QCOMPARE(libraries.first().toMap().value(QStringLiteral("id")).toString(), QStringLiteral("library-y")); // 6 vs 5 (one set aside)
        QCOMPARE(facets.value(QStringLiteral("kinds")).toList().size(), 2);

        // Which Agents read memories: only context-assembly v3, unless turned off.
        const auto context = [](const QString &id, int version, const QVariantMap &config) {
            return QVariantMap{{QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("version"), version}}}, {QStringLiteral("config"), config}};
        };
        QVERIFY(ContextCompilers::readsMemories(context(QStringLiteral("context-assembly"), 3, {})));
        QVERIFY(!ContextCompilers::readsMemories(context(QStringLiteral("context-assembly"), 3, {{QStringLiteral("memoryRetrieval"), QStringLiteral("off")}})));
        QVERIFY(!ContextCompilers::readsMemories(context(QStringLiteral("context-assembly"), 3, {{QStringLiteral("memoryTokens"), 0}})));
        QVERIFY(!ContextCompilers::readsMemories(context(QStringLiteral("auto-balanced"), 2, {})));
        QVERIFY(!ContextCompilers::readsMemories({}));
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
        add(QStringLiteral("user"), QStringLiteral("Please call me Captain from now on."));
        add(QStringLiteral("user"), QStringLiteral("Correction for the record: the Old Grove burned in 813, not 814. Remember that."));
        add(QStringLiteral("user"), QStringLiteral("Keep replies under five sentences going forward."));
        add(QStringLiteral("user"), QStringLiteral("I'm allergic to peanuts, so keep that in mind for any recipes."));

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
        // How to address and work with the person, said at the end.
        QVERIFY2(contents.contains(QStringLiteral("Please call me Captain from now on.")), qPrintable(contents.join(QLatin1Char('|'))));
        QVERIFY(contents.contains(QStringLiteral("Keep replies under five sentences going forward.")));
        // A correction said "for the record" after a prefix.
        QVERIFY2(contents.contains(QStringLiteral("The Old Grove burned in 813, not 814.")), qPrintable(contents.join(QLatin1Char('|'))));
        // Not remembered: the assistant's claim, small talk, a guess, a credential, a question.
        for (const QString &content : contents) {
            QVERIFY(!content.contains(QStringLiteral("Vexil")));
            QVERIFY(!content.contains(QStringLiteral("hunter22")));
            QVERIFY(!content.contains(QStringLiteral("traitor")));
            QVERIFY(!content.contains(QStringLiteral("duke's name")));
            QVERIFY(!content.contains(QStringLiteral("How are you")));
            // Health is a sensitive trait: never stored by the rules.
            QVERIFY(!content.contains(QStringLiteral("peanuts")));
        }
        for (const auto &candidate : kept) {
            if (candidate.memory.content.contains(QStringLiteral("Heron"))) {
                QCOMPARE(candidate.memory.subject, QStringLiteral("ship"));
            }
            // A clause before the subject is not part of it.
            if (candidate.memory.content.contains(QStringLiteral("Swift"))) {
                QCOMPARE(candidate.memory.subject, QStringLiteral("party ship"));
            }
            if (candidate.memory.content.startsWith(QStringLiteral("Please call me"))) {
                QCOMPARE(candidate.memory.kind, Memory::Kind::procedural);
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

        Memory::NewMemory personal = fact(QStringLiteral("The party's healer keeps my medication list."), QStringLiteral("healer"));
        personal.libraryId = libraryId;
        personal.personAuthored = true;
        const QString personalId = Memory::remember(database, personal).memory.value(QStringLiteral("id")).toString();
        QVERIFY(!personalId.isEmpty());

        const Retrieval::EmbeddingConfig config; // OpenAI: leaves the computer
        QCOMPARE(config.destination, QStringLiteral("openai"));
        const auto memoriesPending = [&](const Retrieval::EmbeddingConfig &with) {
            QStringList ids;
            for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, with, 100)) {
                if (source.sourceType == Retrieval::SourceType::memory) {
                    ids.append(source.sourceId);
                    if (source.scopeId != libraryId || source.contentHash != Memory::contentHash(source.content)) {
                        return QStringList{QStringLiteral("bad source")};
                    }
                }
            }
            ids.sort();
            return ids;
        };
        // Not indexed at all until the Library's index is on; then its
        // files' consent does not cover conversations.
        QVERIFY(memoriesPending(config).isEmpty());
        EmbeddingIndex::setLibraryEnabled(database, libraryId, true, config.destination);
        QVERIFY(memoriesPending(config).isEmpty());
        QVERIFY(EmbeddingIndex::allowedSources(database, libraryId, config).files);
        // Consent for memories to OpenAI: the Library's memory, never the
        // personal one.
        EmbeddingIndex::setConsent(database, libraryId, EmbeddingIndex::SourceClass::memories, config.destination, true);
        QCOMPARE(memoriesPending(config), QStringList{heronId});
        // Another endpoint for the same provider inherits nothing.
        Retrieval::EmbeddingConfig elsewhereConfig = config;
        elsewhereConfig.destination = Retrieval::destinationFor(QStringLiteral("openai"), QStringLiteral("https://proxy.example.com/v1"));
        QCOMPARE(elsewhereConfig.destination, QStringLiteral("openai@proxy.example.com"));
        QVERIFY(memoriesPending(elsewhereConfig).isEmpty());
        QVERIFY(!EmbeddingIndex::allowedSources(database, libraryId, elsewhereConfig).files);
        // On this computer: everything of the Library, personal included.
        Retrieval::EmbeddingConfig onDevice = config;
        onDevice.destination = Retrieval::destinationFor(QStringLiteral("local"), QStringLiteral("http://127.0.0.1:8092/v1"));
        QVERIFY(onDevice.staysOnDevice());
        QStringList both{heronId, personalId};
        both.sort();
        QCOMPARE(memoriesPending(onDevice), both);
        const QList<EmbeddingIndex::SourceText> pending = EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100);

        // A vector along one axis; the query points the same way and shares no word.
        QVector<float> vector(config.dimensions, 0.0f);
        vector[3] = 1.0f;
        for (const EmbeddingIndex::SourceText &source : pending) {
            if (source.sourceType == Retrieval::SourceType::memory) {
                EmbeddingIndex::storeVector(database, source.contentHash, config, vector, 12);
                EmbeddingIndex::upsertSource(database, source);
            }
        }
        const QList<EmbeddingIndex::SourceText> afterIndexing = EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100);
        QVERIFY(std::none_of(afterIndexing.cbegin(), afterIndexing.cend(),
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

        // Consent withdrawn after indexing: the memory's index row goes and
        // the memory is no longer found by meaning.
        EmbeddingIndex::setConsent(database, libraryId, EmbeddingIndex::SourceClass::memories, config.destination, false);
        QVERIFY(EmbeddingIndex::removeStaleLibrarySources(database, libraryId, config) >= 1);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM embedding_sources WHERE source_type = 'memory'")).scalar().toInt(), 0);
        QVERIFY(Memory::search(database, QStringLiteral("vessel name"), reader, policy, vector).hits.isEmpty());
        EmbeddingIndex::setConsent(database, libraryId, EmbeddingIndex::SourceClass::memories, config.destination, true);
        for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100)) {
            if (source.sourceType == Retrieval::SourceType::memory) {
                EmbeddingIndex::upsertSource(database, source);
            }
        }
        Memory::forget(database, heronId);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM embedding_sources WHERE source_type = 'memory'")).scalar().toInt(), 0);
        Q_UNUSED(elsewhereId);

        // A memory with no subject has an empty locator, which its index row
        // stores as NULL. Once indexed it is no longer pending; before the
        // fix it stayed pending for ever and the indexer spun on it.
        Memory::NewMemory grove = fact(QStringLiteral("The Old Grove burned in 813, not 814."), QString());
        grove.libraryId = libraryId;
        const QString groveId = Memory::remember(database, grove).memory.value(QStringLiteral("id")).toString();
        QVERIFY(!groveId.isEmpty());
        QVector<float> groveVector(config.dimensions, 0.0f);
        groveVector[5] = 1.0f;
        int groveSeen = 0;
        for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100)) {
            if (source.sourceId == groveId) {
                ++groveSeen;
                EmbeddingIndex::storeVector(database, source.contentHash, config, groveVector, 12);
                EmbeddingIndex::upsertSource(database, source);
            }
        }
        QCOMPARE(groveSeen, 1);
        for (const EmbeddingIndex::SourceText &source : EmbeddingIndex::pendingLibrarySources(database, libraryId, config, 100)) {
            QVERIFY2(source.sourceId != groveId, "an indexed memory with no subject is still pending");
        }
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
    // ---- Part I: identity and time -----------------------------------------

    static QString idOf(const Memory::Remembered &remembered)
    {
        return remembered.memory.value(QStringLiteral("id")).toString();
    }

    static QStringList activeContents(CoreDatabase &database)
    {
        QStringList contents;
        for (const QVariant &value : Memory::list(database)) {
            contents.append(value.toMap().value(QStringLiteral("content")).toString());
        }
        contents.sort();
        return contents;
    }

    void returningToAnEarlierValueLeavesOneCurrent()
    {
        CoreDatabase database;
        freshDatabase(database);
        const auto heron = Memory::remember(database, fact(QStringLiteral("The ship is called Heron."), QStringLiteral("ship"), QStringLiteral("2026-01-01T00:00:00.000Z")));
        const auto raven = Memory::remember(database, fact(QStringLiteral("The ship is called Raven."), QStringLiteral("ship"), QStringLiteral("2026-02-01T00:00:00.000Z")));
        const auto back = Memory::remember(database, fact(QStringLiteral("The ship is called Heron."), QStringLiteral("ship"), QStringLiteral("2026-03-01T00:00:00.000Z")));
        // Three intervals, one current: Heron, Raven, Heron again.
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Heron.")});
        QVERIFY(idOf(back) != idOf(heron));
        QCOMPARE(Memory::memory(database, idOf(heron)).value(QStringLiteral("validUntil")).toString(), QStringLiteral("2026-02-01T00:00:00.000Z"));
        QCOMPARE(Memory::memory(database, idOf(raven)).value(QStringLiteral("validUntil")).toString(), QStringLiteral("2026-03-01T00:00:00.000Z"));
        QCOMPARE(Memory::memory(database, idOf(raven)).value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));
        QCOMPARE(Memory::list(database, {{QStringLiteral("status"), QStringLiteral("all")}}).size(), 3);

        // Repeating the current value merges; restating it earlier only
        // moves its start.
        QCOMPARE(Memory::remember(database, fact(QStringLiteral("The ship is called Heron."), QStringLiteral("ship"), QStringLiteral("2026-04-01T00:00:00.000Z"))).outcome,
                 QStringLiteral("merged"));

        // Out of order: a statement from between two intervals slots in.
        const auto kestrel = Memory::remember(database, fact(QStringLiteral("The ship is called Kestrel."), QStringLiteral("ship"), QStringLiteral("2026-02-15T00:00:00.000Z")));
        QCOMPARE(kestrel.memory.value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));
        QCOMPARE(Memory::memory(database, idOf(raven)).value(QStringLiteral("validUntil")).toString(), QStringLiteral("2026-02-15T00:00:00.000Z"));
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Heron.")});

        // Setting the current one aside: the previous value holds again;
        // restoring it: it is current again. Never two at once.
        Memory::archive(database, idOf(back));
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Kestrel.")});
        Memory::restore(database, idOf(back));
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Heron.")});
        // Restoring an old interval does not make it current either.
        Memory::archive(database, idOf(heron));
        Memory::restore(database, idOf(heron));
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Heron.")});
        QCOMPARE(Memory::memory(database, idOf(heron)).value(QStringLiteral("status")).toString(), QStringLiteral("superseded"));

        // Forgetting the middle closes the gap.
        Memory::forget(database, idOf(kestrel));
        QCOMPARE(Memory::memory(database, idOf(raven)).value(QStringLiteral("validUntil")).toString(), QStringLiteral("2026-03-01T00:00:00.000Z"));
        QCOMPARE(activeContents(database), QStringList{QStringLiteral("The ship is called Heron.")});
    }

    void complementaryFactsDoNotReplaceEachOther()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::remember(database, fact(QStringLiteral("The ship is red."), QStringLiteral("ship"), QStringLiteral("2026-01-01T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The ship is fast."), QStringLiteral("ship"), QStringLiteral("2026-01-02T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The ship is owned by Mara."), QStringLiteral("ship"), QStringLiteral("2026-01-03T00:00:00.000Z")));
        QCOMPARE(activeContents(database).size(), 3);
        // A new colour replaces the colour only.
        Memory::remember(database, fact(QStringLiteral("The ship is now blue."), QStringLiteral("ship"), QStringLiteral("2026-02-01T00:00:00.000Z")));
        QCOMPARE(activeContents(database),
                 (QStringList{QStringLiteral("The ship is fast."), QStringLiteral("The ship is now blue."), QStringLiteral("The ship is owned by Mara.")}));
    }

    void aDecisionReplacesTheValueItChanges()
    {
        // Found by the longitudinal simulation: "we decided to move X to Y"
        // had no subject, so the earlier "X is Z" stayed current beside it.
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbor"));
        const auto say = [&](const QString &text, const QString &at) {
            insertMessage(database, chat, QStringLiteral("user"), text, QStringLiteral("agent-a"), QStringLiteral("hat-1"), at);
            Memory::formFromChat(database, chat);
        };
        const auto semantic = [&database]() {
            QStringList contents;
            for (const QVariant &value : Memory::list(database)) {
                if (value.toMap().value(QStringLiteral("kind")).toString() != QStringLiteral("episodic")) {
                    contents.append(value.toMap().value(QStringLiteral("content")).toString());
                }
            }
            contents.sort();
            return contents;
        };
        say(QStringLiteral("The event store is Postgres."), QStringLiteral("2026-06-01T10:00:00.000Z"));
        say(QStringLiteral("The event store is fast."), QStringLiteral("2026-06-01T10:01:00.000Z"));
        say(QStringLiteral("We decided to move the event store from Postgres to SQLite."), QStringLiteral("2026-07-01T10:00:00.000Z"));
        // What it is changed; what else is true of it did not.
        QCOMPARE(semantic(), (QStringList{QStringLiteral("The event store is fast."), QStringLiteral("We decided to move the event store from Postgres to SQLite.")}));

        say(QStringLiteral("We decided to buy the second oven from Baxter."), QStringLiteral("2026-07-02T10:00:00.000Z"));
        say(QStringLiteral("We decided to buy the second oven from Rofco."), QStringLiteral("2026-08-01T10:00:00.000Z"));
        say(QStringLiteral("We decided to buy the flour from Millbrook."), QStringLiteral("2026-08-02T10:00:00.000Z"));
        const QStringList now = semantic();
        QVERIFY2(now.contains(QStringLiteral("We decided to buy the second oven from Rofco.")), qPrintable(now.join(QLatin1Char('\n'))));
        QVERIFY2(!now.contains(QStringLiteral("We decided to buy the second oven from Baxter.")), qPrintable(now.join(QLatin1Char('\n'))));
        // Different things bought from different places don't replace each other.
        QVERIFY2(now.contains(QStringLiteral("We decided to buy the flour from Millbrook.")), qPrintable(now.join(QLatin1Char('\n'))));
    }

    void relationsCountsAndLeadInsFillTheirSlots()
    {
        // Found by the longitudinal simulation: who controls a place, a
        // running count, a possessive name and a sentence behind a short
        // lead-in were never formed, so nothing replaced the old value.
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Campaign"));
        const auto say = [&](const QString &text, const QString &at) {
            insertMessage(database, chat, QStringLiteral("user"), text, QStringLiteral("agent-a"), QStringLiteral("hat-1"), at);
            Memory::formFromChat(database, chat);
        };
        say(QStringLiteral("Worldbuilding: the Lantern Guild controls Port Ilse."), QStringLiteral("2026-06-01T10:00:00.000Z"));
        say(QStringLiteral("After the heist the party has 340 gold."), QStringLiteral("2026-06-02T10:00:00.000Z"));
        say(QStringLiteral("Mira Vale's brother is named Tobin."), QStringLiteral("2026-06-03T10:00:00.000Z"));
        say(QStringLiteral("The party has 3 horses."), QStringLiteral("2026-06-04T10:00:00.000Z"));
        QStringList now = activeContents(database);
        const auto holds = [&now](const QString &text) {
            return std::any_of(now.cbegin(), now.cend(), [&text](const QString &memory) { return memory == text; });
        };
        // What the person wrote is kept, lead-in and all.
        QVERIFY2(holds(QStringLiteral("Worldbuilding: the Lantern Guild controls Port Ilse.")), qPrintable(now.join(QLatin1Char('\n'))));
        QVERIFY2(holds(QStringLiteral("After the heist the party has 340 gold.")), qPrintable(now.join(QLatin1Char('\n'))));
        QVERIFY2(holds(QStringLiteral("Mira Vale's brother is named Tobin.")), qPrintable(now.join(QLatin1Char('\n'))));

        say(QStringLiteral("Last session went badly. The Black Tide controls Port Ilse now."), QStringLiteral("2026-07-01T10:00:00.000Z"));
        say(QStringLiteral("After selling the pearls the party has 1,250 gold."), QStringLiteral("2026-07-02T10:00:00.000Z"));
        say(QStringLiteral("Mira Vale's brother is now named Corin."), QStringLiteral("2026-07-03T10:00:00.000Z"));
        now = activeContents(database);
        const QString all = now.join(QLatin1Char('\n'));
        QVERIFY2(holds(QStringLiteral("The Black Tide controls Port Ilse now.")), qPrintable(all));
        QVERIFY2(holds(QStringLiteral("After selling the pearls the party has 1,250 gold.")), qPrintable(all));
        QVERIFY2(!holds(QStringLiteral("Worldbuilding: the Lantern Guild controls Port Ilse.")), qPrintable(all));
        QVERIFY2(!holds(QStringLiteral("After the heist the party has 340 gold.")), qPrintable(all));
        QVERIFY2(!holds(QStringLiteral("Mira Vale's brother is named Tobin.")), qPrintable(all));
        // A count of something else is a different slot.
        QVERIFY2(holds(QStringLiteral("The party has 3 horses.")), qPrintable(all));
    }

    void aResultBringsAlongTheRenameOfWhatItNames()
    {
        // Found by the longitudinal simulation: "the ingest service depends
        // on the Ripple queue" was found, the later rename was not.
        CoreDatabase database;
        freshDatabase(database);
        Memory::remember(database, fact(QStringLiteral("The ingest service depends on the Ripple queue."), QStringLiteral("ingest service"),
                                        QStringLiteral("2026-01-01T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The Ripple queue is now called Tidewire."), QStringLiteral("ripple queue"), QStringLiteral("2026-03-01T00:00:00.000Z")));
        // The same rename where this Hat can't read it is never brought along.
        Memory::remember(database, fact(QStringLiteral("The Ripple queue is now called Stormline."), QStringLiteral("ripple queue"),
                                        QStringLiteral("2026-03-02T00:00:00.000Z"), QStringLiteral("agent-a"), QStringLiteral("hat-2")));
        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, {}};
        const auto contents = [](const Memory::SearchResult &result) {
            QStringList list;
            for (const Memory::Hit &hit : result.hits) {
                list.append(hit.memory.value(QStringLiteral("content")).toString());
            }
            return list;
        };
        const QString question = QStringLiteral("Which queue does the ingest service depend on?");
        const QStringList followed = contents(Memory::search(database, question, reader));
        QCOMPARE(followed, (QStringList{QStringLiteral("The ingest service depends on the Ripple queue."), QStringLiteral("The Ripple queue is now called Tidewire.")}));

        Memory::SearchPolicy flat;
        flat.followRenames = false;
        QCOMPARE(contents(Memory::search(database, question, reader, flat)), (QStringList{QStringLiteral("The ingest service depends on the Ripple queue.")}));
    }

    void everydayChangesReplaceWhatTheyChange()
    {
        // The confirmation runs showed the rules finding new values without
        // replacing old ones when a change is said the everyday way.
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Bakery"));
        const auto say = [&](const QString &text, const QString &at) {
            insertMessage(database, chat, QStringLiteral("user"), text, QStringLiteral("agent-a"), QStringLiteral("hat-1"), at);
            Memory::formFromChat(database, chat);
        };
        say(QStringLiteral("Our night baker is Ruth Hale."), QStringLiteral("2026-01-01T10:00:00.000Z"));
        say(QStringLiteral("The sign will be painted wood."), QStringLiteral("2026-01-02T10:00:00.000Z"));
        say(QStringLiteral("The tasting is held at the back room."), QStringLiteral("2026-01-03T10:00:00.000Z"));
        say(QStringLiteral("Kestrel is the rogue."), QStringLiteral("2026-01-04T10:00:00.000Z"));
        say(QStringLiteral("Ruth moved away, so Omar Diaz is our night baker now."), QStringLiteral("2026-02-01T10:00:00.000Z"));
        say(QStringLiteral("The sign will be neon instead."), QStringLiteral("2026-02-02T10:00:00.000Z"));
        say(QStringLiteral("The tasting is held at Corner Hall now."), QStringLiteral("2026-02-03T10:00:00.000Z"));
        const QStringList now = activeContents(database);
        const QString all = now.join(QLatin1Char('\n'));
        QVERIFY2(now.contains(QStringLiteral("Ruth moved away, so Omar Diaz is our night baker now.")), qPrintable(all));
        QVERIFY2(!now.contains(QStringLiteral("Our night baker is Ruth Hale.")), qPrintable(all));
        QVERIFY2(now.contains(QStringLiteral("The sign will be neon instead.")) && !now.contains(QStringLiteral("The sign will be painted wood.")), qPrintable(all));
        QVERIFY2(now.contains(QStringLiteral("The tasting is held at Corner Hall now.")) && !now.contains(QStringLiteral("The tasting is held at the back room.")), qPrintable(all));
        // An unrelated role stays.
        QVERIFY2(now.contains(QStringLiteral("Kestrel is the rogue.")), qPrintable(all));
    }

    void exactIdentityKeepsDifferentValuesApart()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QList<QPair<QString, QString>> pairs{
            {QStringLiteral("The fee is 1.25 per seat."), QStringLiteral("The fee is 125 per seat.")},
            {QStringLiteral("The parser is written in C."), QStringLiteral("The parser is written in C++.")},
            {QStringLiteral("We pinned the SDK at v2.10."), QStringLiteral("We pinned the SDK at v2.1.")},
            {QStringLiteral("Ticket ARC-120 is closed."), QStringLiteral("Ticket ARC-12 is closed.")},
        };
        for (const auto &[left, right] : pairs) {
            QVERIFY2(Memory::contentHash(left) != Memory::contentHash(right), qPrintable(left));
            Memory::NewMemory a = fact(left, {});
            Memory::NewMemory b = fact(right, {});
            QVERIFY(idOf(Memory::remember(database, a)) != idOf(Memory::remember(database, b)));
        }
        // Case, spacing and a final full stop are the same text.
        QCOMPARE(Memory::contentHash(QStringLiteral("The  ship is   Heron.")), Memory::contentHash(QStringLiteral("the ship is heron")));
        QCOMPARE(activeContents(database).size(), 8);
    }

    // ---- Part I: admission ----------------------------------------------

    void credentialsAreRecognisedWithoutFalseAlarms()
    {
        const QStringList secrets{
            QStringLiteral("The wifi password is hunter2"),
            QStringLiteral("my PIN: 4471"),
            QStringLiteral("export OPENAI_API_KEY=abc123def456"),
            QStringLiteral("DATABASE_PASSWORD = \"s3cr3t!\""),
            QStringLiteral("use sk-proj-AbCdEfGhIjKlMnOpQrStUvWx for staging"),
            QStringLiteral("token ghp_abcdefghijklmnopqrstuvwxyz0123456789"),
            QStringLiteral("github_pat_11ABCDEFG0123456789_abcdefghijklmnopqrstuvwxyzABCDEFGHIJ"),
            QStringLiteral("slack xoxb-1234567890-abcdefghij"),
            QStringLiteral("AKIAIOSFODNN7EXAMPLE is the access key"),
            QStringLiteral("AIzaSyA1b2C3d4E5f6G7h8I9j0KlMnOpQrStUvW"),
            QStringLiteral("Authorization: Bearer abcdefghijklmnop.qrstuvwx"),
            QStringLiteral("eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.dozjgNryP4J3jVmNHl0w5N_XgL0n3I9PlFUP0THsR8U"),
            QStringLiteral("-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAA\n-----END OPENSSH PRIVATE KEY-----"),
            QStringLiteral("postgres://admin:Tr0ub4dor@db.internal:5432/prod"),
            QStringLiteral("Card 4111 1111 1111 1111 exp 12/29"),
            QStringLiteral("SSN 078-05-1120"),
            QStringLiteral("the gate code is 7731#"),
            QStringLiteral("> quoted from the email: \"your one-time code is 552210\""),
            QStringLiteral("Key: Zx9Qw2Er7Ty4Ui1Op3As5Df8Gh"),
        };
        for (const QString &text : secrets) {
            QVERIFY2(Memory::Admission::containsCredential(text), qPrintable(text));
        }
        const QStringList ordinary{
            QStringLiteral("Rotate the API key every month."),
            QStringLiteral("The token is stored in the vault."),
            QStringLiteral("The staging bridge number is 4471."),
            QStringLiteral("Commit 3020972908bfb594fbf717a60a2aadddc2ea41c3 passed on the Mac."),
            QStringLiteral("ContextAssemblyCompilerConfiguration owns the budgets."),
            QStringLiteral("The password reset flow needs a new screen."),
            QStringLiteral("The ferry leaves at 7:40 from pier 3."),
        };
        for (const QString &text : ordinary) {
            QVERIFY2(!Memory::Admission::containsCredential(text), qPrintable(text));
        }
    }

    void formationNeverStoresSecretsOrPrivateOpenings()
    {
        CoreDatabase database;
        freshDatabase(database);
        // The title and the opening message both hold secrets, and a
        // multi-line message mixes safe and unsafe lines.
        const QString chat = insertChat(database, QStringLiteral("prod password is Tr0ub4dor"));
        insertMessage(database, chat, QStringLiteral("user"),
                      QStringLiteral("My therapist says I should rest. The db password is Tr0ub4dor.\nRemember that the deploy window is Friday at 16:00.\n"
                                     "password:\nhunter2\nWe decided to ship the beta on Monday."),
                      QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Got it."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        Memory::formFromChat(database, chat);
        const QString all = activeContents(database).join(QLatin1Char('\n'));
        for (const QString &secret : {QStringLiteral("Tr0ub4dor"), QStringLiteral("hunter2"), QStringLiteral("therapist"), QStringLiteral("password")}) {
            QVERIFY2(!all.contains(secret, Qt::CaseInsensitive), qPrintable(all));
        }
        // The safe parts are kept, the episode included.
        QVERIFY2(all.contains(QStringLiteral("deploy window is Friday")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("ship the beta on Monday")), qPrintable(all));
        // The episode exists, built from the redacted opening and without
        // the title that named a password.
        const QVariantList episodes = Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}});
        QCOMPARE(episodes.size(), 1);
        QVERIFY(!episodes.constFirst().toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("prod")));
        QVERIFY(episodes.constFirst().toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("deploy window")));
        // A correction that types a secret is refused; a personal detail
        // the person writes is kept and marked personal.
        const QString any = Memory::list(database).constFirst().toMap().value(QStringLiteral("id")).toString();
        QVERIFY_THROWS_EXCEPTION(CoreError, Memory::correct(database, any, QStringLiteral("The vault PIN is 9931.")));
        const QVariantMap personal = Memory::correct(database, any, QStringLiteral("Rest days matter for my health."));
        QCOMPARE(personal.value(QStringLiteral("sensitivity")).toString(), QStringLiteral("personal"));
        QVERIFY(!Memory::Admission::mayLeaveDevice(personal.value(QStringLiteral("content")).toString(), QStringLiteral("personal")));
        // Automatic formation of a personal detail is refused outright.
        Memory::NewMemory automatic = fact(QStringLiteral("The person has anxiety about flights."), QStringLiteral("person"));
        QCOMPARE(Memory::remember(database, automatic).outcome, QStringLiteral("refused"));
    }

    // ---- Part I: remembering off ---------------------------------------

    void messagesWrittenWhileOffStayOutAfterARestart()
    {
        CoreDatabase database;
        const QString path = freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Log"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Remember that the cook is called Pim."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QDateTime::currentDateTimeUtc().addSecs(-60).toString(Qt::ISODateWithMs));
        Memory::formFromChat(database, chat);
        QCOMPARE(activeContents(database).filter(QStringLiteral("Pim")).size(), 1);

        Memory::setFormationEnabled(database, false);
        QTest::qWait(5);
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Remember that the bosun is called Ada."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        QCOMPARE(Memory::formFromChat(database, chat).read, 0);
        QTest::qWait(5);
        database.close();

        // After a restart, turned back on: the message from the pause is
        // still left out, and new ones are read.
        CoreDatabase reopened;
        reopened.open(path);
        reopened.runMigrations();
        Memory::setFormationEnabled(reopened, true);
        QTest::qWait(5);
        insertMessage(reopened, chat, QStringLiteral("user"), QStringLiteral("Remember that the pilot is called Rook."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        Memory::formFromChat(reopened, chat);
        QCOMPARE(activeContents(reopened).filter(QStringLiteral("Ada")).size(), 0);
        QCOMPARE(activeContents(reopened).filter(QStringLiteral("Rook")).size(), 1);
        // Also later: still out.
        Memory::formFromChat(reopened, chat);
        QCOMPARE(activeContents(reopened).filter(QStringLiteral("Ada")).size(), 0);
        // Only when the person includes the pause.
        const QVariantList pauses = Memory::pauses(reopened);
        QCOMPARE(pauses.size(), 1);
        QCOMPARE(Memory::includePause(reopened, pauses.constFirst().toMap().value(QStringLiteral("id")).toString()), 1);
        Memory::formFromChat(reopened, chat);
        QCOMPARE(activeContents(reopened).filter(QStringLiteral("Ada")).size(), 1);
    }

    // ---- Part I: forgetting --------------------------------------------

    void forgottenMemoriesStayForgotten()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbour"));
        const QString first = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The harbour master is called Odo Venn."), QStringLiteral("agent-a"),
                                            QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        Memory::formFromChat(database, chat);
        const QVariantList episodes = Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}});
        QCOMPARE(episodes.size(), 1);
        QVERIFY(episodes.constFirst().toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("Odo Venn")));

        // Forget the fact and the episode; read the conversation again
        // (as a re-index would) and add to it: neither comes back.
        // The summary card first: forgetting it is what keeps this
        // conversation from being summarised again. (Forgetting only the
        // fact also removes the summary, but a later summary of new
        // messages may form, without the fact; the single-card tests below
        // cover that.) Then the rest, one at a time from a fresh list,
        // since forgetting one can take others with it.
        for (const QVariant &value : Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}})) {
            Memory::forget(database, value.toMap().value(QStringLiteral("id")).toString());
        }
        for (int guard = 0; guard < 20 && !Memory::list(database).isEmpty(); ++guard) {
            Memory::forget(database, Memory::list(database).constFirst().toMap().value(QStringLiteral("id")).toString());
        }
        QVERIFY(Memory::list(database).isEmpty());
        database.prepare(QStringLiteral("UPDATE messages SET memory_read_at = NULL")).run();
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The tide turns at noon."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T11:00:00.000Z"));
        Memory::formFromChat(database, chat);
        const QString all = activeContents(database).join(QLatin1Char('\n'));
        QVERIFY2(!all.contains(QStringLiteral("Odo Venn")), qPrintable(all));
        QVERIFY(Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}}).isEmpty());
        // The conversation itself is untouched.
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM messages WHERE id = ?")).bind(1, first).scalar().toInt(), 1);
        // An explicit request made later brings it back.
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Remember that the harbour master is called Odo Venn."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QDateTime::currentDateTimeUtc().addSecs(5).toString(Qt::ISODateWithMs));
        Memory::formFromChat(database, chat);
        QVERIFY(activeContents(database).join(QLatin1Char('\n')).contains(QStringLiteral("Odo Venn")));
    }

    // What a model could be given about the harbour: every readable record
    // (search, history, episodes) for the owner, plus compaction stand-ins.
    static QString readableAbout(CoreDatabase &database, const QString &excludedId = {})
    {
        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, {}};
        QStringList seen;
        for (const QString &query : {QStringLiteral("Who is the harbour master?"), QStringLiteral("What did we discuss about the harbour last time?"),
                                     QStringLiteral("Who was the harbour master before?"), QStringLiteral("Odo Venn")}) {
            for (const Memory::Hit &hit : Memory::search(database, query, reader).hits) {
                if (hit.memory.value(QStringLiteral("id")).toString() != excludedId) {
                    seen.append(Memory::render(hit));
                }
            }
        }
        // Every record a reader may see, searched or not.
        for (const QVariantMap &row : database.prepare(QStringLiteral(
                 "SELECT m.* FROM memories m WHERE m.status IN ('active', 'superseded') AND m.review_status <> 'rejected'")).all()) {
            if (row.value(QStringLiteral("id")).toString() != excludedId) {
                seen.append(row.value(QStringLiteral("content")).toString());
            }
        }
        return seen.join(QLatin1Char('\n'));
    }

    // One card, one memory: the person forgets, archives, rejects or
    // corrects only the fact. Nothing built from it (the conversation's
    // summary) may bring it back, through a restart, new messages, the
    // conversation being read again or maintenance; the conversation and
    // unrelated memories stay.
    void singleRecordChange(const QString &operation)
    {
        CoreDatabase database;
        const QString path = freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbour"));
        const QString first = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The harbour master is called Odo Venn."), QStringLiteral("agent-a"),
                                            QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided to paint the pier blue."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:01:00.000Z"));
        Memory::formFromChat(database, chat);
        QString factId;
        for (const QVariant &value : Memory::list(database)) {
            const QVariantMap memory = value.toMap();
            if (memory.value(QStringLiteral("kind")).toString() != Memory::Kind::episodic
                && memory.value(QStringLiteral("content")).toString().contains(QStringLiteral("Odo Venn"))) {
                factId = memory.value(QStringLiteral("id")).toString();
            }
        }
        QVERIFY2(!factId.isEmpty(), qPrintable(activeContents(database).join(QLatin1Char('\n'))));
        const QVariantList episodes = Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}});
        QCOMPARE(episodes.size(), 1);
        QVERIFY(episodes.constFirst().toMap().value(QStringLiteral("content")).toString().contains(QStringLiteral("Odo Venn")));

        if (operation == QStringLiteral("forget")) {
            Memory::forget(database, factId);
        } else if (operation == QStringLiteral("archive")) {
            Memory::archive(database, factId);
        } else if (operation == QStringLiteral("reject")) {
            Memory::review(database, factId, QStringLiteral("rejected"));
        } else if (operation == QStringLiteral("correct")) {
            Memory::correct(database, factId, QStringLiteral("The harbour master is called Ida Marr."));
        }
        const auto check = [&](const char *when) -> QString {
            const QString seen = readableAbout(database, factId);
            if (seen.contains(QStringLiteral("Odo"))) {
                return QStringLiteral("%1, %2: Odo is still readable:\n%3").arg(operation, QLatin1String(when), seen);
            }
            if (!seen.contains(QStringLiteral("pier"))) {
                return QStringLiteral("%1, %2: the unrelated decision went too:\n%3").arg(operation, QLatin1String(when), seen);
            }
            return {};
        };
        QString problem = check("right away");
        QVERIFY2(problem.isEmpty(), qPrintable(problem));

        // Restart.
        database.close();
        CoreDatabase reopened;
        reopened.open(path);
        reopened.runMigrations();
        CoreDatabase &db = reopened;
        const auto again = [&](const char *when) -> QString {
            const QString seen = readableAbout(db, factId);
            if (seen.contains(QStringLiteral("Odo"))) {
                return QStringLiteral("%1, %2: Odo is readable again:\n%3").arg(operation, QLatin1String(when), seen);
            }
            if (!seen.contains(QStringLiteral("pier"))) {
                return QStringLiteral("%1, %2: the unrelated decision went too:\n%3").arg(operation, QLatin1String(when), seen);
            }
            return {};
        };
        // A new message refreshes the summary.
        insertMessage(db, chat, QStringLiteral("user"), QStringLiteral("The tide turns at noon."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T11:00:00.000Z"));
        Memory::formFromChat(db, chat);
        problem = again("after a new message");
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        // The conversation read again from the start (a re-index), then
        // maintenance.
        db.prepare(QStringLiteral("UPDATE messages SET memory_read_at = NULL")).run();
        Memory::formFromChat(db, chat);
        (void)Memory::upgrade(db);
        problem = again("after reading it again and maintenance");
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
        // The conversation itself is untouched.
        QCOMPARE(db.prepare(QStringLiteral("SELECT content FROM messages WHERE id = ?")).bind(1, first).scalar().toString(),
                 QStringLiteral("The harbour master is called Odo Venn."));

        if (operation == QStringLiteral("forget")) {
            // An explicit request made later brings it back.
            insertMessage(db, chat, QStringLiteral("user"), QStringLiteral("Remember that the harbour master is called Odo Venn."), QStringLiteral("agent-a"),
                          QStringLiteral("hat-1"), QDateTime::currentDateTimeUtc().addSecs(5).toString(Qt::ISODateWithMs));
            Memory::formFromChat(db, chat);
            QVERIFY(readableAbout(db).contains(QStringLiteral("Odo Venn")));
        } else if (operation == QStringLiteral("archive")) {
            // Restored: one current fact, and the summary may quote it again.
            Memory::restore(db, factId);
            const QString seen = readableAbout(db);
            QVERIFY2(seen.contains(QStringLiteral("Odo Venn")), qPrintable(seen));
            QCOMPARE(db.prepare(QStringLiteral("SELECT COUNT(*) FROM memories WHERE kind <> 'episodic' AND content LIKE '%Odo Venn%' AND status = 'active'"))
                         .scalar()
                         .toInt(),
                     1);
            QCOMPARE(Memory::list(db, {{QStringLiteral("kind"), QStringLiteral("episodic")}}).size(), 1);
        }
    }

    void forgettingOneMemoryReachesWhatWasBuiltFromIt() { singleRecordChange(QStringLiteral("forget")); }
    void archivingOneMemoryKeepsItOutOfItsSummary() { singleRecordChange(QStringLiteral("archive")); }
    void rejectingOneMemoryKeepsItOutOfItsSummary() { singleRecordChange(QStringLiteral("reject")); }
    void correctingOneMemoryKeepsTheWrongTextOutOfItsSummary() { singleRecordChange(QStringLiteral("correct")); }

    static QString episodesText(CoreDatabase &database)
    {
        QStringList texts;
        for (const QVariant &value : Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}})) {
            texts.append(value.toMap().value(QStringLiteral("content")).toString());
        }
        return texts.join(QLatin1Char('\n'));
    }

    static QString findMemory(CoreDatabase &database, const QString &needle)
    {
        for (const QVariant &value : Memory::list(database)) {
            const QVariantMap memory = value.toMap();
            if (memory.value(QStringLiteral("kind")).toString() != Memory::Kind::episodic && memory.value(QStringLiteral("content")).toString().contains(needle)) {
                return memory.value(QStringLiteral("id")).toString();
            }
        }
        return {};
    }

    // The same fact said in two conversations is one card with two sources;
    // forgetting it reaches both summaries.
    void forgettingReachesEveryConversationItCameFrom()
    {
        CoreDatabase database;
        freshDatabase(database);
        for (int day = 1; day <= 2; ++day) {
            const QString chat = insertChat(database, QStringLiteral("Day %1").arg(day));
            const QString at = QStringLiteral("2026-12-0%1T10:00:0").arg(day);
            insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The harbour master is called Odo Venn."), QStringLiteral("agent-a"), QStringLiteral("hat-1"), at + QStringLiteral("0.000Z"));
            insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"), at + QStringLiteral("1.000Z"));
            insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided to buy %1 new ropes.").arg(day * 10), QStringLiteral("agent-a"),
                          QStringLiteral("hat-1"), at + QStringLiteral("2.000Z"));
            Memory::formFromChat(database, chat);
        }
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM memories WHERE kind <> 'episodic' AND content LIKE '%Odo Venn%'")).scalar().toInt(), 1);
        QCOMPARE(episodesText(database).count(QStringLiteral("Odo Venn")), 2);
        Memory::forget(database, findMemory(database, QStringLiteral("Odo Venn")));
        const QString episodes = episodesText(database);
        QVERIFY2(!episodes.contains(QStringLiteral("Odo")), qPrintable(episodes));
        QVERIFY2(episodes.contains(QStringLiteral("10 new ropes")) && episodes.contains(QStringLiteral("20 new ropes")), qPrintable(episodes));
    }

    // A title the person typed that names the forgotten fact is left out of
    // the summary and of what formation reads; a title that doesn't stays.
    void aTitleNamingWhatWasForgottenIsLeftOut()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Odo Venn handover"));
        const QString calm = insertChat(database, QStringLiteral("Rope order"));
        for (const QString &id : {chat, calm}) {
            insertMessage(database, id, QStringLiteral("user"), id == chat ? QStringLiteral("The harbour master is called Odo Venn.") : QStringLiteral("We decided to buy new ropes."),
                          QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
            insertMessage(database, id, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:01.000Z"));
            insertMessage(database, id, QStringLiteral("user"), QStringLiteral("We decided to paint the pier blue."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                          QStringLiteral("2026-12-01T10:00:02.000Z"));
            Memory::formFromChat(database, id);
        }
        QVERIFY(episodesText(database).contains(QStringLiteral("Odo Venn handover")));
        Memory::forget(database, findMemory(database, QStringLiteral("Odo Venn")));
        const QString episodes = episodesText(database);
        QVERIFY2(!episodes.contains(QStringLiteral("Odo")), qPrintable(episodes));
        QVERIFY2(episodes.contains(QStringLiteral("Rope order")), qPrintable(episodes));
        // What a model would read to form memories from this conversation.
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided the ferry leaves at nine."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T11:00:00.000Z"));
        const Memory::Batch batch = Memory::collect(database, chat);
        QCOMPARE(batch.owners.size(), 1);
        QVERIFY(batch.owners.constFirst().title.isEmpty());
    }

    // Forgetting a decision takes it out of the summary's outcome; the rest
    // of the summary stays.
    void forgettingADecisionTakesItOutOfTheOutcome()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbour"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Let's plan the harbour week."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Sure."), QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:01.000Z"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided to paint the pier blue."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:02.000Z"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided to close the slipway on Sundays."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:03.000Z"));
        Memory::formFromChat(database, chat);
        QVERIFY(episodesText(database).contains(QStringLiteral("pier blue")));
        Memory::forget(database, findMemory(database, QStringLiteral("pier blue")));
        const QString episodes = episodesText(database);
        QVERIFY2(!episodes.contains(QStringLiteral("pier")), qPrintable(episodes));
        QVERIFY2(episodes.contains(QStringLiteral("slipway")) && episodes.contains(QStringLiteral("harbour week")), qPrintable(episodes));
    }

    // A model's answer that arrives late is checked again when it lands: a
    // paraphrase of what was forgotten meanwhile, a message edited since, or
    // remembering turned off are not stored.
    void aLateAnswerCannotBringBackWhatChangedMeanwhile()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Harbour"));
        const QString odo = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The harbour master is called Odo Venn."), QStringLiteral("agent-a"),
                                          QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Noted."), QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:01.000Z"));
        Memory::formFromChat(database, chat);
        // The next pass reads a new message while the person forgets.
        const QString rope = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Odo wants thicker ropes, and the pier is 40 metres long."),
                                           QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:01:00.000Z"));
        const Memory::Batch batch = Memory::collect(database, chat);
        QCOMPARE(batch.messageIds, QStringList{rope});
        const auto proposal = [&](const QString &content, const QString &subject, const QString &messageId) {
            Memory::Candidate candidate;
            candidate.memory = fact(content, subject);
            candidate.memory.libraryId = batch.owners.constFirst().libraryId;
            candidate.memory.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("chat-message")}, {QStringLiteral("chatId"), chat}, {QStringLiteral("messageId"), messageId}}};
            candidate.rule = QStringLiteral("model");
            return candidate;
        };
        Memory::forget(database, findMemory(database, QStringLiteral("Odo Venn")));
        // A model paraphrase citing the forgotten message, and one citing
        // the new message.
        Memory::store(database, batch, {{proposal(QStringLiteral("Odo Venn runs the harbour."), QStringLiteral("harbour"), odo),
                                         proposal(QStringLiteral("The pier is 40 metres long."), QStringLiteral("pier"), rope)}});
        QString all = activeContents(database).join(QLatin1Char('\n'));
        QVERIFY2(!all.contains(QStringLiteral("Odo Venn")), qPrintable(all));
        QVERIFY2(all.contains(QStringLiteral("40 metres")), qPrintable(all));

        // Edited while the model read it: not stored, and read again later.
        const QString tide = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("The tide gauge reads 3 metres."), QStringLiteral("agent-a"),
                                           QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:02:00.000Z"));
        const Memory::Batch edited = Memory::collect(database, chat);
        database.prepare(QStringLiteral("UPDATE messages SET content = 'The tide gauge is broken.' WHERE id = ?")).bind(1, tide).run();
        Memory::store(database, edited, {{proposal(QStringLiteral("The tide gauge reads 3 metres."), QStringLiteral("tide gauge"), tide)}});
        all = activeContents(database).join(QLatin1Char('\n'));
        QVERIFY2(!all.contains(QStringLiteral("3 metres")), qPrintable(all));
        QVERIFY(database.prepare(QStringLiteral("SELECT memory_read_at IS NULL FROM messages WHERE id = ?")).bind(1, tide).scalar().toBool());

        // Remembering turned off while the model read it.
        const Memory::Batch paused = Memory::collect(database, chat);
        Memory::setFormationEnabled(database, false);
        Memory::store(database, paused, {{proposal(QStringLiteral("The tide gauge is broken."), QStringLiteral("tide gauge"), tide)}});
        all = activeContents(database).join(QLatin1Char('\n'));
        QVERIFY2(!all.contains(QStringLiteral("broken")), qPrintable(all));
    }

    void deletingAMessageRemovesTheSummaryBuiltFromIt()
    {
        CoreDatabase database;
        freshDatabase(database);
        const QString chat = insertChat(database, QStringLiteral("Atlas"));
        const QString opening = insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("Let's plan the Atlas cutover for Thursday."),
                                              QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:00:00.000Z"));
        insertMessage(database, chat, QStringLiteral("assistant"), QStringLiteral("Sure."), QStringLiteral("agent-a"), QStringLiteral("hat-1"),
                      QStringLiteral("2026-12-01T10:00:01.000Z"));
        insertMessage(database, chat, QStringLiteral("user"), QStringLiteral("We decided to freeze merges on Wednesday."), QStringLiteral("agent-a"),
                      QStringLiteral("hat-1"), QStringLiteral("2026-12-01T10:01:00.000Z"));
        Memory::formFromChat(database, chat);
        QCOMPARE(Memory::list(database, {{QStringLiteral("kind"), QStringLiteral("episodic")}}).size(), 1);
        database.prepare(QStringLiteral("DELETE FROM messages WHERE id = ?")).bind(1, opening).run();
        // The summary quoted that message: it is gone, and the decision
        // (its own message) stays.
        const QString all = activeContents(database).join(QLatin1Char('\n'));
        QVERIFY2(!all.contains(QStringLiteral("cutover")), qPrintable(all));
        QVERIFY(all.contains(QStringLiteral("freeze merges")));
    }

    void historyLookupsNeverQuoteWhatIsSetAside()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::remember(database, fact(QStringLiteral("The ship is called Gull."), QStringLiteral("ship"), QStringLiteral("2026-01-01T00:00:00.000Z")));
        const auto secret = Memory::remember(database, fact(QStringLiteral("The ship is called Nightjar."), QStringLiteral("ship"), QStringLiteral("2026-02-01T00:00:00.000Z")));
        Memory::remember(database, fact(QStringLiteral("The ship is called Heron."), QStringLiteral("ship"), QStringLiteral("2026-03-01T00:00:00.000Z")));
        Memory::archive(database, idOf(secret));
        const Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, {}};
        const auto past = Memory::search(database, QStringLiteral("What was the ship called before?"), reader);
        for (const Memory::Hit &hit : past.hits) {
            QVERIFY(!Memory::render(hit).contains(QStringLiteral("Nightjar")));
        }
        QVERIFY(!past.hits.isEmpty());
    }

    // ---- Part I: isolation ---------------------------------------------

    void oneAgentAndHatInTwoLibrariesKeepsThemApart()
    {
        CoreDatabase database;
        freshDatabase(database);
        Memory::NewMemory work = fact(QStringLiteral("The launch codename is Bluefin."), QStringLiteral("launch codename"));
        work.libraryId = QStringLiteral("library-work");
        Memory::remember(database, work);
        Memory::NewMemory diary = fact(QStringLiteral("The garden shed is called Bramble."), QStringLiteral("garden shed"));
        diary.libraryId = QStringLiteral("library-private");
        Memory::remember(database, diary);
        const Memory::Reader inWork{QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("library-work"), {}};
        const Memory::Reader inPrivate{QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("library-private"), {}};
        const Memory::Reader nowhere{QStringLiteral("agent-a"), QStringLiteral("hat-1"), {}, {}};
        QCOMPARE(Memory::search(database, QStringLiteral("launch codename"), inWork).hits.size(), 1);
        QVERIFY(Memory::search(database, QStringLiteral("launch codename"), inPrivate).hits.isEmpty());
        QVERIFY(Memory::search(database, QStringLiteral("garden shed"), inWork).hits.isEmpty());
        QVERIFY(Memory::search(database, QStringLiteral("garden shed"), nowhere).hits.isEmpty());
        QCOMPARE(Memory::search(database, QStringLiteral("garden shed"), inPrivate).hits.size(), 1);
    }
};

QTEST_GUILESS_MAIN(CoreMemoryTest)
#include "core_memory_test.moc"
