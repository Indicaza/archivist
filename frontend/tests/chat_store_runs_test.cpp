// M1 9d: ChatStore against the real core and AI runtime, with a local fake
// provider streaming deterministic replies. Each case checks that a run
// settles once, that replies land only in their own chat, and that a
// cancelled run stays cancelled.
#include "App/Domains/Chat/chat_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"
#include "support/fake_openai.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace CoreValues;

namespace
{
QJsonObject sseEvent(const QString &type, QJsonObject fields = {})
{
    fields.insert(QStringLiteral("type"), type);
    return fields;
}

// A reply streamed as one delta per word.
QByteArray reply(const QString &responseId, const QStringList &words)
{
    QList<QJsonObject> events{sseEvent(QStringLiteral("response.created"),
                                       {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}})};
    for (const QString &word : words) {
        events.append(sseEvent(QStringLiteral("response.output_text.delta"), {{QStringLiteral("delta"), word}}));
    }
    events.append(sseEvent(QStringLiteral("response.completed"),
                           {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}));
    return FakeOpenAI::sse(events);
}

QByteArray toolCall(const QString &name, const QString &arguments)
{
    return FakeOpenAI::sse({
        sseEvent(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), QStringLiteral("resp_tool")}}}}),
        sseEvent(QStringLiteral("response.output_item.done"), {{QStringLiteral("item"), QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function_call")},
            {QStringLiteral("call_id"), QStringLiteral("call_") + name},
            {QStringLiteral("name"), name},
            {QStringLiteral("arguments"), arguments},
        }}}),
        sseEvent(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), QStringLiteral("resp_tool")}}}}),
    });
}

QStringList words(int count)
{
    QStringList list;
    for (int index = 0; index < count; ++index) {
        list.append(index == 0 ? QStringLiteral("w0") : QStringLiteral(" w%1").arg(index));
    }
    return list;
}
}

class ChatStoreRunsTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    QString m_chatA;
    QString m_chatB;
    std::unique_ptr<FakeOpenAI> m_openai;
    std::unique_ptr<CoreRuntime> m_core;
    std::unique_ptr<AIRuntime> m_ai;

    // Counts the times `responding` went from true to false.
    struct Settles
    {
        int count = 0;
        bool last = false;
        void watch(ChatStore &store)
        {
            last = store.responding();
            QObject::connect(&store, &ChatStore::respondingChanged, &store, [this, &store]() {
                if (last && !store.responding()) {
                    ++count;
                }
                last = store.responding();
            });
        }
    };

    void open(ChatStore &store, const QString &chatId)
    {
        store.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!store.chats().isEmpty(), 10000);
        store.selectChat(chatId);
        QTRY_COMPARE_WITH_TIMEOUT(store.selectedChatId(), chatId, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingMessages(), 10000);
    }

    static QVariantList assistantMessages(const QVariantList &messages)
    {
        QVariantList result;
        for (const QVariant &value : messages) {
            if (value.toMap().value(QStringLiteral("role")).toString() == QStringLiteral("assistant")) {
                result.append(value);
            }
        }
        return result;
    }

    QVariantList storedMessages(const QString &chatId)
    {
        CoreDatabase database;
        database.open(m_databasePath);
        return ChatRepository::messages(database, chatId);
    }

    QString runStatus(const QString &chatId)
    {
        CoreDatabase database;
        database.open(m_databasePath);
        return database.prepare(QStringLiteral("SELECT status FROM ai_runs WHERE chat_id = ? ORDER BY rowid DESC LIMIT 1"))
            .bind(1, chatId)
            .scalar()
            .toString();
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("chat-store-runs-test"));
    }

    void init()
    {
        QVERIFY(m_directory.isValid());
        const QString root = m_directory.filePath(newId());
        QDir().mkpath(root);
        QFile file(QDir(root).filePath(QStringLiteral("notes.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Nothing to see.\n");
        file.close();

        m_databasePath = m_directory.filePath(newId() + QStringLiteral(".db"));
        QFile::remove(ModelCatalogCache::cachePathForDatabase(m_databasePath));
        {
            CoreDatabase database;
            database.open(m_databasePath);
            database.runMigrations();
            const QString libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), root}})
                                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            LibraryFiles::scan(database, libraryId);
            m_chatA = ChatRepository::createChat(database, {{QStringLiteral("libraryId"), libraryId}, {QStringLiteral("title"), QStringLiteral("A")}})
                          .value(QStringLiteral("id")).toString();
            m_chatB = ChatRepository::createChat(database, {{QStringLiteral("libraryId"), libraryId}, {QStringLiteral("title"), QStringLiteral("B")}})
                          .value(QStringLiteral("id")).toString();
        }

        m_openai = std::make_unique<FakeOpenAI>();
        QVERIFY(m_openai->server.isListening());
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", m_openai->baseUrl().toUtf8());

        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
        m_ai = std::make_unique<AIRuntime>();
        QVERIFY(m_ai->start(m_databasePath));
    }

    void cleanup()
    {
        m_ai.reset();
        m_core.reset();
        m_openai.reset();
        qunsetenv("OPENAI_BASE_URL");
        qunsetenv("OPENAI_API_KEY");
    }

    // Every run event arrives twice: the reply is not doubled and the run
    // settles once.
    void duplicateEventsSettleOnce()
    {
        m_openai->responses.append(reply(QStringLiteral("resp_dup"), words(6)));
        bool echoing = false;
        int echoed = 0;
        connect(m_ai.get(), &AIRuntime::runEvent, this, [&](const QVariantMap &event) {
            if (echoing) {
                return;
            }
            echoing = true;
            ++echoed;
            emit m_ai->runEvent(event);
            echoing = false;
        });

        ChatStore store;
        open(store, m_chatA);
        Settles settles;
        settles.watch(store);
        // While it streams, the live text is always a prefix of the reply:
        // a duplicated delta would show a word twice.
        const QString expected = words(6).join(QString());
        QStringList streamed;
        connect(&store, &ChatStore::activeRunContentChanged, this, [&]() {
            if (!store.activeRunContent().isEmpty()) {
                streamed.append(store.activeRunContent());
            }
        });

        store.sendMessage(QStringLiteral("hello"));
        QTRY_VERIFY_WITH_TIMEOUT(settles.count >= 1, 15000);
        QTest::qWait(200);

        QVERIFY(echoed > 6);
        QVERIFY(!streamed.isEmpty());
        for (const QString &text : std::as_const(streamed)) {
            QVERIFY2(expected.startsWith(text), qPrintable(text));
        }
        QCOMPARE(settles.count, 1);
        QVERIFY(store.activeRunId().isEmpty());
        const QVariantList replies = assistantMessages(store.messages());
        QCOMPARE(replies.size(), 1);
        QCOMPARE(replies.first().toMap().value(QStringLiteral("content")).toString(), words(6).join(QString()));
        QCOMPARE(replies.first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
        QVERIFY(store.errorMessage().isEmpty());
    }

    // A Library chosen (here: removed) while a reply streams waits for the
    // reply to end, shows as pending meanwhile, then applies. It used to be
    // dropped without a word.
    void aSourceChangeDuringAReplyAppliesAfterIt()
    {
        m_openai->gapMs = 40;
        m_openai->responses.append(reply(QStringLiteral("resp_wait"), words(8)));

        ChatStore store;
        open(store, m_chatA);
        QVERIFY(!store.selectedChat().value(QStringLiteral("libraryId")).toString().isEmpty());
        store.sendMessage(QStringLiteral("first"));
        QTRY_VERIFY_WITH_TIMEOUT(store.responding() && !store.activeRunContent().isEmpty(), 15000);

        store.updateChat(m_chatA, {{QStringLiteral("contextLibraryId"), QString()}});
        QVERIFY(store.pendingChatUpdates().contains(m_chatA));
        QVERIFY(!store.selectedChat().value(QStringLiteral("libraryId")).toString().isEmpty());

        QTRY_VERIFY_WITH_TIMEOUT(!store.responding(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(store.pendingChatUpdates().isEmpty() && !store.mutating(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(store.selectedChat().value(QStringLiteral("libraryId")).toString().isEmpty(), 10000);
        CoreDatabase database;
        database.open(m_databasePath);
        QVERIFY(ChatRepository::chatById(database, m_chatA)->value(QStringLiteral("libraryId")).toString().isEmpty());
    }

    // A reply started elsewhere (another window, Home's composer) for a
    // chat this store isn't showing changes nothing here, and is there when
    // the chat is opened.
    void aBackgroundReplyUpdatesOnlyItsChat()
    {
        m_openai->gapMs = 40;
        m_openai->responses.append(reply(QStringLiteral("resp_fg"), words(8)));
        m_openai->responses.append(reply(QStringLiteral("resp_bg"), words(12)));

        ChatStore store;
        open(store, m_chatA);
        store.sendMessage(QStringLiteral("first"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.activeRunContent().isEmpty(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.responding(), 15000);

        store.selectChat(m_chatB);
        QTRY_COMPARE_WITH_TIMEOUT(store.selectedChatId(), m_chatB, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingMessages(), 10000);

        ChatStore elsewhere;
        open(elsewhere, m_chatA);
        int bChanges = 0;
        bool bResponding = false;
        connect(&store, &ChatStore::messagesChanged, this, [&]() { ++bChanges; });
        connect(&store, &ChatStore::respondingChanged, this, [&]() { bResponding = bResponding || store.responding(); });
        elsewhere.sendMessage(QStringLiteral("second, from elsewhere"));
        QTRY_VERIFY_WITH_TIMEOUT(!elsewhere.activeRunContent().isEmpty(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!elsewhere.responding(), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(runStatus(m_chatA), QStringLiteral("completed"), 15000);
        QTest::qWait(200);

        QCOMPARE(store.selectedChatId(), m_chatB);
        QVERIFY(store.messages().isEmpty());
        QCOMPARE(bChanges, 0);
        QVERIFY(!bResponding);
        QVERIFY(storedMessages(m_chatB).isEmpty());

        store.selectChat(m_chatA);
        QTRY_COMPARE_WITH_TIMEOUT(store.selectedChatId(), m_chatA, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingMessages(), 10000);
        const QVariantList replies = assistantMessages(store.messages());
        QCOMPARE(replies.size(), 2);
        QCOMPARE(replies.first().toMap().value(QStringLiteral("content")).toString(), words(8).join(QString()));
        QCOMPARE(replies.last().toMap().value(QStringLiteral("content")).toString(), words(12).join(QString()));
        QVERIFY(!store.responding());
    }

    // Opening another chat while a reply streams opens it at once: the store
    // stops following the reply, which goes on in Core and never touches the
    // other chat. Opening the first chat again while the reply is still
    // going picks it up live, and it settles once with its whole text. The
    // store used to refuse the switch until the reply ended, minutes with a
    // local model.
    void switchingAwayMidReplyLetsItFinish()
    {
        m_openai->gapMs = 60;
        m_openai->responses.append(reply(QStringLiteral("resp_away"), words(50)));

        ChatStore store;
        open(store, m_chatA);
        store.sendMessage(QStringLiteral("take your time"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.activeRunContent().isEmpty(), 15000);

        store.selectChat(m_chatB);
        QTRY_COMPARE_WITH_TIMEOUT(store.selectedChatId(), m_chatB, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingMessages(), 10000);
        QVERIFY(!store.responding());
        QVERIFY(store.activeRunId().isEmpty());
        QVERIFY(store.activeRunContent().isEmpty());
        QVERIFY(store.messages().isEmpty());
        QCOMPARE(runStatus(m_chatA), QStringLiteral("running"));

        Settles settles;
        settles.watch(store);
        store.selectChat(m_chatA);
        QTRY_COMPARE_WITH_TIMEOUT(store.selectedChatId(), m_chatA, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(store.responding(), 10000);
        QVERIFY(runStatus(m_chatA) == QStringLiteral("running"));
        QTRY_COMPARE_WITH_TIMEOUT(runStatus(m_chatA), QStringLiteral("completed"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.responding(), 10000);
        QTest::qWait(200);

        QCOMPARE(settles.count, 1);
        const QVariantList replies = assistantMessages(store.messages());
        QCOMPARE(replies.size(), 1);
        QCOMPARE(replies.first().toMap().value(QStringLiteral("content")).toString(), words(50).join(QString()));
        QCOMPARE(replies.first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
        QVERIFY(storedMessages(m_chatB).isEmpty());
        QVERIFY(store.errorMessage().isEmpty());
    }

    // New chat while a reply streams opens the new chat at once; the reply
    // finishes in its own chat.
    void aNewChatDuringAReplyOpensAtOnce()
    {
        m_openai->gapMs = 60;
        m_openai->responses.append(reply(QStringLiteral("resp_new"), words(30)));

        ChatStore store;
        open(store, m_chatA);
        store.sendMessage(QStringLiteral("keep going"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.activeRunContent().isEmpty(), 15000);

        store.createChat(QString(), QString());
        QTRY_VERIFY_WITH_TIMEOUT(!store.selectedChatId().isEmpty() && store.selectedChatId() != m_chatA, 10000);
        const QString created = store.selectedChatId();
        QVERIFY(!store.responding());
        QVERIFY(store.messages().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(runStatus(m_chatA), QStringLiteral("completed"), 15000);
        QTest::qWait(200);
        QCOMPARE(store.selectedChatId(), created);
        QVERIFY(store.messages().isEmpty());
        QVERIFY(storedMessages(created).isEmpty());
        const QVariantList replies = assistantMessages(storedMessages(m_chatA));
        QCOMPARE(replies.size(), 1);
        QCOMPARE(replies.first().toMap().value(QStringLiteral("content")).toString(), words(30).join(QString()));
    }

    // Cancel mid-reply: the run settles cancelled, and late events for it
    // change nothing.
    void cancellationStaysSettled()
    {
        m_openai->gapMs = 60;
        m_openai->responses.append(reply(QStringLiteral("resp_cancel"), words(40)));

        ChatStore store;
        open(store, m_chatA);
        Settles settles;
        settles.watch(store);
        store.sendMessage(QStringLiteral("go on for a while"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.activeRunContent().isEmpty(), 15000);
        const QString runId = store.activeRunId();
        QVERIFY(!runId.isEmpty());

        store.cancelActiveRun();
        QTRY_VERIFY_WITH_TIMEOUT(settles.count == 1, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(runStatus(m_chatA), QStringLiteral("cancelled"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!assistantMessages(store.messages()).isEmpty(), 10000);
        const QVariantMap settled = assistantMessages(store.messages()).last().toMap();
        QCOMPARE(settled.value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));

        // Late events for the cancelled run, as a slow provider might send.
        emit m_ai->runEvent({{QStringLiteral("runId"), runId}, {QStringLiteral("sequence"), 100000},
                             {QStringLiteral("eventType"), QStringLiteral("model.delta")},
                             {QStringLiteral("payload"), QVariantMap{{QStringLiteral("delta"), QStringLiteral("LATE")}}}});
        emit m_ai->runEvent({{QStringLiteral("runId"), runId}, {QStringLiteral("sequence"), 100001},
                             {QStringLiteral("eventType"), QStringLiteral("run.completed")}, {QStringLiteral("payload"), QVariantMap{}}});
        QTest::qWait(400);

        QCOMPARE(settles.count, 1);
        QVERIFY(!store.responding());
        QVERIFY(!store.cancellingRun());
        const QVariantMap after = assistantMessages(store.messages()).last().toMap();
        QCOMPARE(after.value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));
        QVERIFY(!after.value(QStringLiteral("content")).toString().contains(QStringLiteral("LATE")));
        QCOMPARE(runStatus(m_chatA), QStringLiteral("cancelled"));
    }

    // A store that opens a chat while its run is still going (the app was
    // reloaded, or a second window) picks the run up and settles it once.
    void aNewStoreResumesARunningReply()
    {
        m_openai->gapMs = 40;
        m_openai->responses.append(reply(QStringLiteral("resp_resume"), words(15)));

        auto first = std::make_unique<ChatStore>();
        open(*first, m_chatA);
        first->sendMessage(QStringLiteral("resume me"));
        QTRY_VERIFY_WITH_TIMEOUT(!first->activeRunContent().isEmpty(), 15000);
        first.reset();
        QCOMPARE(runStatus(m_chatA), QStringLiteral("running"));

        ChatStore second;
        Settles settles;
        open(second, m_chatA);
        settles.watch(second);
        QTRY_VERIFY_WITH_TIMEOUT(second.responding() || runStatus(m_chatA) != QStringLiteral("running"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(runStatus(m_chatA), QStringLiteral("completed"), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!second.responding(), 10000);
        QTest::qWait(200);

        QVERIFY(settles.count <= 1);
        const QVariantList replies = assistantMessages(second.messages());
        QCOMPARE(replies.size(), 1);
        QCOMPARE(replies.first().toMap().value(QStringLiteral("content")).toString(), words(15).join(QString()));
        QCOMPARE(replies.first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
    }

    // A reply that proposes a file: the proposal reaches the message, and
    // approve and undo each settle once and leave the store idle.
    void proposalStateFollowsApproveAndUndo()
    {
        m_openai->responses.append(toolCall(QStringLiteral("create_file"), QStringLiteral(R"({"path":"plan.md","content":"Green lights.\n"})")));
        m_openai->responses.append(reply(QStringLiteral("resp_after"), {QStringLiteral("Proposed.")}));

        ChatStore store;
        open(store, m_chatA);
        store.sendMessage(QStringLiteral("Create a file called plan.md"));
        QTRY_VERIFY_WITH_TIMEOUT(!store.responding() && !assistantMessages(store.messages()).isEmpty(), 15000);

        auto proposal = [&]() {
            return assistantMessages(store.messages()).last().toMap().value(QStringLiteral("editProposal")).toMap();
        };
        QTRY_VERIFY_WITH_TIMEOUT(!proposal().value(QStringLiteral("id")).toString().isEmpty(), 10000);
        const QString proposalId = proposal().value(QStringLiteral("id")).toString();
        const QString pending = proposal().value(QStringLiteral("status")).toString();
        QCOMPARE(pending, QStringLiteral("proposed"));

        CoreDatabase database;
        database.open(m_databasePath);
        const QString root = database.prepare(QStringLiteral("SELECT root_path FROM libraries LIMIT 1")).scalar().toString();
        const QString planPath = QDir(root).filePath(QStringLiteral("plan.md"));
        QVERIFY(!QFile::exists(planPath));

        int mutationStarts = 0;
        connect(&store, &ChatStore::mutatingEditProposalChanged, this, [&]() {
            if (store.mutatingEditProposal()) {
                ++mutationStarts;
            }
        });

        store.approveEditProposal(proposalId);
        store.approveEditProposal(proposalId); // a double click
        QVERIFY(store.mutatingEditProposal());
        QCOMPARE(store.mutatingEditProposalId(), proposalId);
        QTRY_VERIFY_WITH_TIMEOUT(!store.mutatingEditProposal(), 15000);
        QCOMPARE(mutationStarts, 1);
        QVERIFY2(store.errorMessage().isEmpty(), qPrintable(store.errorMessage()));
        QTRY_VERIFY_WITH_TIMEOUT(proposal().value(QStringLiteral("status")).toString() != pending, 10000);
        const QString applied = proposal().value(QStringLiteral("status")).toString();
        QCOMPARE(applied, QStringLiteral("completed"));
        QVERIFY(QFile::exists(planPath));

        // A fresh store (a reload) shows the same state.
        {
            ChatStore reloaded;
            open(reloaded, m_chatA);
            QTRY_COMPARE_WITH_TIMEOUT(
                assistantMessages(reloaded.messages()).last().toMap().value(QStringLiteral("editProposal")).toMap().value(QStringLiteral("status")).toString(),
                applied, 10000);
        }

        store.undoEditProposal(proposalId);
        QTRY_VERIFY_WITH_TIMEOUT(!store.mutatingEditProposal(), 15000);
        QCOMPARE(mutationStarts, 2);
        QTRY_VERIFY_WITH_TIMEOUT(proposal().value(QStringLiteral("status")).toString() != applied, 10000);
        QCOMPARE(proposal().value(QStringLiteral("status")).toString(), QStringLiteral("undone"));
        QVERIFY(!QFile::exists(planPath));
        QVERIFY(!store.responding());
    }
};

QTEST_GUILESS_MAIN(ChatStoreRunsTest)
#include "chat_store_runs_test.moc"
