#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Chats/chat_actions.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Collections/collection_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class CoreChatsTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_libraryId;
    QString m_root;

    template<typename Work>
    QString errorFrom(Work &&work)
    {
        try {
            work();
        } catch (const CoreError &error) {
            return error.message();
        }

        return {};
    }

    QString newChat(const QString &title = {})
    {
        QVariantMap input{{QStringLiteral("libraryId"), m_libraryId}};

        if (!title.isEmpty()) {
            input.insert(QStringLiteral("title"), title);
        }

        return ChatRepository::createChat(m_database, input).value(QStringLiteral("id")).toString();
    }

    void message(const QString &chatId, const QString &content)
    {
        ChatRepository::createMessage(m_database, chatId, {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), content}});
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(newId());
        QDir().mkpath(m_root);
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), m_root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
    }

    void cleanup()
    {
        m_database.close();
    }

    // Conversation search finds a chat by the words in its messages, not
    // only its title: every word, as a prefix, one result per chat, newest
    // first, and never an archived chat.
    void conversationSearchMatchesMessageWords()
    {
        const QString harbour = newChat(QStringLiteral("Harbour"));
        const QString garden = newChat(QStringLiteral("Garden"));
        const QString archived = newChat(QStringLiteral("Old"));
        message(harbour, QStringLiteral("The harbour lights are green on Tuesdays."));
        message(harbour, QStringLiteral("Harbour lights again, brighter now."));
        message(garden, QStringLiteral("Plant the tulips where the lights reach."));
        message(archived, QStringLiteral("The harbour lights were red once."));
        ChatRepository::archiveChat(m_database, archived);

        QVariantList results = ChatRepository::searchMessages(m_database, QStringLiteral("harb light"));
        QCOMPARE(results.size(), 1);
        const QVariantMap hit = results.first().toMap();
        QCOMPARE(hit.value(QStringLiteral("chatId")).toString(), harbour);
        QCOMPARE(hit.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        QVERIFY2(hit.value(QStringLiteral("excerpt")).toString().contains(QStringLiteral("[lights]")), qPrintable(hit.value(QStringLiteral("excerpt")).toString()));

        results = ChatRepository::searchMessages(m_database, QStringLiteral("lights"));
        QCOMPARE(results.size(), 2);
        QCOMPARE(results.first().toMap().value(QStringLiteral("chatId")).toString(), garden);

        QVERIFY(ChatRepository::searchMessages(m_database, QStringLiteral("tulips harbour")).isEmpty());
        QVERIFY(ChatRepository::searchMessages(m_database, QStringLiteral("  \"*() ")).isEmpty());
        QCOMPARE(ChatRepository::searchMessages(m_database, QStringLiteral("lights"), 1).size(), 1);
    }

    void createsListsAndSelects()
    {
        const QVariantMap chat = ChatRepository::createChat(
            m_database, {{QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("title"), QStringLiteral("  Plans  ")}}
        );
        QCOMPARE(chat.value(QStringLiteral("title")).toString(), QStringLiteral("Plans"));
        QCOMPARE(chat.value(QStringLiteral("agentId")).toString(), AgentDefaults::defaultAgentId);
        QCOMPARE(chat.value(QStringLiteral("agentIds")).toList(), (QVariantList{AgentDefaults::defaultAgentId}));
        QVERIFY(chat.value(QStringLiteral("archivedAt")).isNull());
        QCOMPARE(ChatRepository::selectedChatId(m_database).toString(), chat.value(QStringLiteral("id")).toString());

        const QString untitled = newChat();
        QCOMPARE(ChatRepository::chatById(m_database, untitled)->value(QStringLiteral("title")).toString(), QStringLiteral("New Chat"));
        QCOMPARE(ChatRepository::activeChats(m_database).size(), 2);

        QCOMPARE(
            errorFrom([&]() { ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("title"), QStringLiteral("  ")}}); }),
            QStringLiteral("Invalid Chat data.")
        );
        QCOMPARE(
            errorFrom([&]() { ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), newId()}}); }),
            QStringLiteral("Library not found.")
        );
        QCOMPARE(
            errorFrom([&]() { ChatRepository::selectChat(m_database, newId()); }),
            QStringLiteral("Chat not found.")
        );
        QVERIFY(ChatRepository::selectChat(m_database, {}).isNull());
    }

    // A first conversation needs no folder (onboarding: "Start a
    // conversation"). An absent or null library both mean none; anything
    // else must still be a real library.
    void aConversationNeedsNoFolder()
    {
        const QVariantMap chat = ChatRepository::createChat(m_database, {{QStringLiteral("title"), QStringLiteral("Hello")}});
        QVERIFY(chat.value(QStringLiteral("libraryId")).isNull());
        QCOMPARE(ChatRepository::selectedChatId(m_database).toString(), chat.value(QStringLiteral("id")).toString());
        const QVariantMap viaNull = ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), QVariant::fromValue(nullptr)}});
        QVERIFY(viaNull.value(QStringLiteral("libraryId")).isNull());
        const QString message = ChatRepository::createMessage(
            m_database, chat.value(QStringLiteral("id")).toString(), {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("Hi")}}
        ).value(QStringLiteral("id")).toString();
        QVERIFY(!message.isEmpty());
        QCOMPARE(
            errorFrom([&]() { ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), QStringLiteral("not-a-uuid")}}); }),
            QStringLiteral("Invalid Chat data.")
        );
    }

    void membershipAndContextAreIndependent()
    {
        const QString id = ChatRepository::createChat(m_database, {}).value(QStringLiteral("id")).toString();
        const QString project = newId();
        m_database.prepare(QStringLiteral("INSERT INTO collections (id, name, position) VALUES (?, 'Test', 0)")).bind(1, project).run();
        const auto update = [&](const QString &key, const QString &value) {
            return ChatRepository::updateChat(m_database, id, {{key, value}}).value(QStringLiteral("libraryId")).toString();
        };
        QVERIFY(update(QStringLiteral("projectId"), project).isEmpty());
        QCOMPARE(update(QStringLiteral("contextLibraryId"), m_libraryId), m_libraryId);
        QVERIFY(!errorFrom([&]() { update(QStringLiteral("projectId"), newId()); }).isEmpty());
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT collection_id FROM collection_items WHERE item_id = ?")).bind(1, id).scalar().toString(), project);
        QCOMPARE(update(QStringLiteral("projectId"), {}), m_libraryId);
        QVERIFY(update(QStringLiteral("contextLibraryId"), {}).isEmpty());
    }

    // An unnamed chat takes a short name from its first message, once; a
    // name a person gave is never replaced.
    void firstMessageNamesTheChat()
    {
        QCOMPARE(ChatRepository::titleFromMessage(QStringLiteral("  ## Plan the spring garden\n\nwith notes")), QStringLiteral("Plan the spring garden"));
        const QString longTitle = ChatRepository::titleFromMessage(QStringLiteral("Could you look over these notes and tell me which beds get the most sun in April?"));
        QVERIFY(longTitle.endsWith(QStringLiteral("\u2026")));
        QVERIFY(longTitle.size() <= 49);
        QVERIFY(ChatRepository::titleFromMessage(QStringLiteral("```\n")).isEmpty());
        QCOMPARE(ChatRepository::titleFromMessage(QStringLiteral("Here are my garden notes. What should I plant where?")), QStringLiteral("Here are my garden notes"));
        QCOMPARE(ChatRepository::titleFromMessage(QStringLiteral("Hi. Can you help me plan a trip?")), QStringLiteral("Hi. Can you help me plan a trip?"));

        const QString chat = ChatRepository::createChat(m_database, {}).value(QStringLiteral("id")).toString();
        ChatRepository::insertMessage(m_database, chat, QStringLiteral("user"), QStringLiteral("Plan the garden"), QStringLiteral("complete"));
        QCOMPARE(ChatRepository::nameFromFirstMessage(m_database, chat, QStringLiteral("Plan the garden")), QStringLiteral("Plan the garden"));
        QCOMPARE(ChatRepository::chatById(m_database, chat)->value(QStringLiteral("title")).toString(), QStringLiteral("Plan the garden"));
        // Named now: a later message changes nothing.
        QVERIFY(ChatRepository::nameFromFirstMessage(m_database, chat, QStringLiteral("Something else")).isEmpty());

        const QString named = ChatRepository::createChat(m_database, {{QStringLiteral("title"), QStringLiteral("Harbour")}}).value(QStringLiteral("id")).toString();
        ChatRepository::insertMessage(m_database, named, QStringLiteral("user"), QStringLiteral("Hello"), QStringLiteral("complete"));
        QVERIFY(ChatRepository::nameFromFirstMessage(m_database, named, QStringLiteral("Hello")).isEmpty());
        QCOMPARE(ChatRepository::chatById(m_database, named)->value(QStringLiteral("title")).toString(), QStringLiteral("Harbour"));
    }

    // Organizing from a conversation: proposing changes nothing, applying
    // uses the sidebar's own operations, a changed target fails closed.
    void chatActionsChangeNothingUntilApplied()
    {
        const QString chat = ChatRepository::createChat(m_database, {{QStringLiteral("title"), QStringLiteral("Harbour")}}).value(QStringLiteral("id")).toString();
        const auto library = [&]() { return ChatRepository::chatById(m_database, chat)->value(QStringLiteral("libraryId")).toString(); };
        const auto projectCount = [&]() { return m_database.prepare(QStringLiteral("SELECT count(*) FROM collections")).scalar().toInt(); };

        // The overview: names and ids, never paths.
        const QVariantMap overview = ChatActions::overview(m_database, chat, QString());
        QVERIFY(overview.value(QStringLiteral("chat")).toMap().value(QStringLiteral("project")).isNull());
        QCOMPARE(overview.value(QStringLiteral("libraries")).toList().size(), 1);
        QVERIFY(!QString::fromUtf8(QJsonDocument::fromVariant(overview).toJson()).contains(m_root));

        // create_project with the Library and a move: one proposal, nothing changed.
        const QVariantMap create = ChatActions::propose(m_database, chat, {}, QStringLiteral("create_project"),
            {{QStringLiteral("name"), QStringLiteral("Lighthouse")}, {QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("moveChat"), true}});
        QCOMPARE(create.value(QStringLiteral("status")).toString(), QStringLiteral("pending"));
        QVERIFY(create.value(QStringLiteral("summary")).toString().contains(QStringLiteral("Lighthouse")));
        QCOMPARE(projectCount(), 0);
        const QVariantMap applied = ChatActions::apply(m_database, create.value(QStringLiteral("id")).toString());
        const QString project = applied.value(QStringLiteral("projectId")).toString();
        QCOMPARE(projectCount(), 1);
        QCOMPARE(ChatActions::overview(m_database, chat, {}).value(QStringLiteral("chat")).toMap().value(QStringLiteral("project")).toMap().value(QStringLiteral("id")).toString(), project);
        // A project's Library is not the chat's: membership grants nothing.
        QVERIFY(library().isEmpty());
        QVERIFY(!errorFrom([&]() { ChatActions::apply(m_database, create.value(QStringLiteral("id")).toString()); }).isEmpty());

        // Same name again, or moving where it already is: refused at once.
        QVERIFY(!errorFrom([&]() { ChatActions::propose(m_database, chat, {}, QStringLiteral("create_project"), {{QStringLiteral("name"), QStringLiteral("lighthouse")}}); }).isEmpty());
        QVERIFY(!errorFrom([&]() { ChatActions::propose(m_database, chat, {}, QStringLiteral("move_chat"), {{QStringLiteral("projectId"), project}}); }).isEmpty());

        // link_library only when applied; declining leaves it alone.
        const QString link = ChatActions::propose(m_database, chat, {}, QStringLiteral("link_library"), {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
        QVERIFY(library().isEmpty());
        QCOMPARE(ChatActions::decline(m_database, link).value(QStringLiteral("status")).toString(), QStringLiteral("declined"));
        QVERIFY(library().isEmpty());
        const QString link2 = ChatActions::propose(m_database, chat, {}, QStringLiteral("link_library"), {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
        ChatActions::apply(m_database, link2);
        QCOMPARE(library(), m_libraryId);

        // Stale: the project was archived before the move was applied.
        const QString other = CollectionRepository::createCollection(m_database, {{QStringLiteral("name"), QStringLiteral("Archive me")}}).value(QStringLiteral("id")).toString();
        const QString move = ChatActions::propose(m_database, chat, {}, QStringLiteral("move_chat"), {{QStringLiteral("projectId"), other}}).value(QStringLiteral("id")).toString();
        CollectionRepository::archiveCollection(m_database, other);
        QVERIFY(ChatActions::apply(m_database, move).value(QStringLiteral("stale")).toBool());
        QCOMPARE(ChatActions::forChat(m_database, chat).last().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("stale"));
        QCOMPARE(ChatActions::overview(m_database, chat, {}).value(QStringLiteral("chat")).toMap().value(QStringLiteral("project")).toMap().value(QStringLiteral("id")).toString(), project);

        // start_chat: a new related conversation in the project, with the Library.
        const QString start = ChatActions::propose(m_database, chat, {}, QStringLiteral("start_chat"),
            {{QStringLiteral("title"), QStringLiteral("Lamp maintenance")}, {QStringLiteral("projectId"), project}, {QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
        const QString created = ChatActions::apply(m_database, start).value(QStringLiteral("createdChatId")).toString();
        QCOMPARE(ChatRepository::chatById(m_database, created)->value(QStringLiteral("title")).toString(), QStringLiteral("Lamp maintenance"));
        QCOMPARE(ChatRepository::chatById(m_database, created)->value(QStringLiteral("libraryId")).toString(), m_libraryId);
        QCOMPARE(ChatActions::overview(m_database, created, {}).value(QStringLiteral("chat")).toMap().value(QStringLiteral("project")).toMap().value(QStringLiteral("id")).toString(), project);
        QCOMPARE(ChatActions::overview(m_database, chat, QStringLiteral("lamp")).value(QStringLiteral("chats")).toList().size(), 1);

        // unlink: future turns stop using it; history stays.
        message(chat, QStringLiteral("Keep this."));
        ChatActions::apply(m_database, ChatActions::propose(m_database, chat, {}, QStringLiteral("unlink_library"), {}).value(QStringLiteral("id")).toString());
        QVERIFY(library().isEmpty());
        QCOMPARE(ChatRepository::messages(m_database, chat).size(), 1);
        QVERIFY(!errorFrom([&]() { ChatActions::propose(m_database, chat, {}, QStringLiteral("unlink_library"), {}); }).isEmpty());
    }

    void archivesRestoresAndDeletes()
    {
        const QString older = newChat(QStringLiteral("Older"));
        QTest::qWait(5);
        const QString newer = newChat(QStringLiteral("Newer"));

        const QVariantMap archived = ChatRepository::archiveChat(m_database, newer);
        QVERIFY(!archived.value(QStringLiteral("chat")).toMap().value(QStringLiteral("archivedAt")).isNull());
        QCOMPARE(archived.value(QStringLiteral("selectedChatId")).toString(), older);
        QCOMPARE(ChatRepository::archivedChats(m_database).size(), 1);
        QCOMPARE(errorFrom([&]() { ChatRepository::archiveChat(m_database, newer); }), QStringLiteral("Chat is already archived."));
        QCOMPARE(
            errorFrom([&]() { (void)ChatRepository::messages(m_database, newer); }),
            QStringLiteral("This chat is archived. Restore it before continuing the conversation.")
        );

        QVERIFY(ChatRepository::restoreChat(m_database, newer).value(QStringLiteral("archivedAt")).isNull());
        QCOMPARE(errorFrom([&]() { ChatRepository::restoreChat(m_database, newer); }), QStringLiteral("Chat is already active."));

        // The foreign key clears the selection on delete, so Node also returned null here.
        QVERIFY(ChatRepository::deleteChat(m_database, older).isNull());
        QVERIFY(ChatRepository::deleteChat(m_database, newer).isNull());
        QCOMPARE(errorFrom([&]() { ChatRepository::deleteChat(m_database, newer); }), QStringLiteral("Chat not found."));
    }

    void updatesTitleAndAgents()
    {
        const QString chatId = newChat();
        const QString agentId = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Helper")}})
                                    .value(QStringLiteral("id")).toString();

        QCOMPARE(errorFrom([&]() { ChatRepository::updateChat(m_database, chatId, {}); }), QStringLiteral("Invalid Chat data."));

        QVariantMap chat = ChatRepository::updateChat(m_database, chatId, {{QStringLiteral("agentId"), agentId}});
        QCOMPARE(chat.value(QStringLiteral("agentId")).toString(), agentId);
        QCOMPARE(chat.value(QStringLiteral("agentIds")).toList(), (QVariantList{AgentDefaults::defaultAgentId, agentId}));

        QCOMPARE(
            errorFrom([&]() { ChatRepository::detachAgent(m_database, chatId, agentId); }),
            QStringLiteral("Select another active Agent before detaching this one.")
        );
        chat = ChatRepository::detachAgent(m_database, chatId, AgentDefaults::defaultAgentId);
        QCOMPARE(chat.value(QStringLiteral("agentIds")).toList(), (QVariantList{agentId}));
        QCOMPARE(
            errorFrom([&]() { ChatRepository::detachAgent(m_database, chatId, AgentDefaults::defaultAgentId); }),
            QStringLiteral("This Agent is not attached to the Chat.")
        );

        chat = ChatRepository::attachAgent(m_database, chatId, AgentDefaults::defaultAgentId);
        QCOMPARE(chat.value(QStringLiteral("agentIds")).toList(), (QVariantList{agentId, AgentDefaults::defaultAgentId}));

        chat = ChatRepository::updateChat(m_database, chatId, {{QStringLiteral("title"), QStringLiteral(" Renamed ")}});
        QCOMPARE(chat.value(QStringLiteral("title")).toString(), QStringLiteral("Renamed"));
        QCOMPARE(chat.value(QStringLiteral("agentId")).toString(), agentId);
    }

    // M1 7b (G1): deleting a Chat's active Agent hands the Chat to the
    // default Agent and keeps the rest of its roster.
    void deletingTheActiveAgentKeepsTheRoster()
    {
        const QString chatId = newChat();
        const auto create = [&](const QString &name) {
            return AgentRepository::createAgent(m_database, {{QStringLiteral("name"), name}}).value(QStringLiteral("id")).toString();
        };
        const QString kept = create(QStringLiteral("Kept"));
        const QString deleted = create(QStringLiteral("Deleted"));
        ChatRepository::attachAgent(m_database, chatId, kept);
        ChatRepository::attachAgent(m_database, chatId, deleted);
        ChatRepository::updateChat(m_database, chatId, {{QStringLiteral("agentId"), deleted}});

        QCOMPARE(AgentRepository::deleteAgent(m_database, deleted), 1);

        const QVariantMap chat = ChatRepository::requireActiveChat(m_database, chatId);
        QCOMPARE(chat.value(QStringLiteral("agentId")).toString(), AgentDefaults::defaultAgentId);
        QCOMPARE(chat.value(QStringLiteral("agentIds")).toList(), (QVariantList{AgentDefaults::defaultAgentId, kept}));

        // The Agent still in the roster stays attached, so it can't be archived.
        QCOMPARE(
            errorFrom([&]() { AgentRepository::archiveAgent(m_database, kept); }),
            QStringLiteral("This Agent is attached to one or more Chats. Detach it before archiving.")
        );
    }

    void pagesMessages()
    {
        const QString chatId = newChat();

        for (int index = 1; index <= 5; ++index) {
            message(chatId, QStringLiteral(" m%1 ").arg(index));
        }

        QCOMPARE(ChatRepository::messages(m_database, chatId).size(), 5);
        QCOMPARE(ChatRepository::messages(m_database, chatId).first().toMap().value(QStringLiteral("content")).toString(), QStringLiteral("m1"));

        const QVariantMap first = ChatRepository::messagePage(m_database, chatId, 2);
        const QVariantList firstMessages = first.value(QStringLiteral("messages")).toList();
        QCOMPARE(firstMessages.size(), 2);
        QCOMPARE(firstMessages.at(0).toMap().value(QStringLiteral("content")).toString(), QStringLiteral("m4"));
        QCOMPARE(firstMessages.at(1).toMap().value(QStringLiteral("content")).toString(), QStringLiteral("m5"));
        QVariantMap pagination = first.value(QStringLiteral("pagination")).toMap();
        QVERIFY(pagination.value(QStringLiteral("hasMore")).toBool());
        QCOMPARE(pagination.value(QStringLiteral("nextBeforeMessageId")), firstMessages.at(0).toMap().value(QStringLiteral("id")));

        const QVariantMap last = ChatRepository::messagePage(
            m_database, chatId, 3, pagination.value(QStringLiteral("nextBeforeMessageId")).toString()
        );
        QCOMPARE(last.value(QStringLiteral("messages")).toList().size(), 3);
        pagination = last.value(QStringLiteral("pagination")).toMap();
        QVERIFY(!pagination.value(QStringLiteral("hasMore")).toBool());
        QVERIFY(pagination.value(QStringLiteral("nextBeforeMessageId")).isNull());

        QCOMPARE(errorFrom([&]() { (void)ChatRepository::messagePage(m_database, chatId, 251); }), QStringLiteral("Invalid message page query."));
        QCOMPARE(
            errorFrom([&]() { (void)ChatRepository::messagePage(m_database, chatId, 2, newId()); }),
            QStringLiteral("Message cursor not found for this Chat.")
        );
        QCOMPARE(
            errorFrom([&]() { ChatRepository::createMessage(m_database, chatId, {{QStringLiteral("role"), QStringLiteral("tool")}, {QStringLiteral("content"), QStringLiteral("x")}}); }),
            QStringLiteral("Invalid message data.")
        );
    }

    void managesAttachments()
    {
        const QString chatId = newChat();

        for (int index = 0; index < 9; ++index) {
            QFile file(QDir(m_root).filePath(QStringLiteral("f%1.md").arg(index)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("x");
        }

        (void)LibraryFiles::scan(m_database, m_libraryId);
        auto fileId = [&](int index) {
            return LibraryFileRepository::fileByRelativePath(m_database, m_libraryId, QStringLiteral("f%1.md").arg(index))
                ->value(QStringLiteral("id")).toString();
        };

        const QVariantMap attachment = ChatRepository::createAttachment(m_database, chatId, m_libraryId, fileId(0));
        QCOMPARE(attachment.value(QStringLiteral("fileName")).toString(), QStringLiteral("f0.md"));
        QCOMPARE(attachment.value(QStringLiteral("fileStatus")).toString(), QStringLiteral("available"));
        QCOMPARE(
            ChatRepository::createAttachment(m_database, chatId, m_libraryId, fileId(0)).value(QStringLiteral("id")),
            attachment.value(QStringLiteral("id"))
        );

        for (int index = 1; index < 8; ++index) {
            (void)ChatRepository::createAttachment(m_database, chatId, m_libraryId, fileId(index));
        }

        QCOMPARE(ChatRepository::attachments(m_database, chatId).size(), 8);
        QCOMPARE(
            errorFrom([&]() { ChatRepository::createAttachment(m_database, chatId, m_libraryId, fileId(8)); }),
            QStringLiteral("A Chat can have at most 8 attached files.")
        );

        ChatRepository::deleteAttachment(m_database, chatId, attachment.value(QStringLiteral("id")).toString());
        QCOMPARE(ChatRepository::attachments(m_database, chatId).size(), 7);
        QCOMPARE(
            errorFrom([&]() { ChatRepository::deleteAttachment(m_database, chatId, attachment.value(QStringLiteral("id")).toString()); }),
            QStringLiteral("Chat attachment not found.")
        );
    }

    void readsContextRuns()
    {
        const QString chatId = newChat();
        message(chatId, QStringLiteral("hi"));
        const QVariantList messages = ChatRepository::messages(m_database, chatId);
        const QString userId = messages.first().toMap().value(QStringLiteral("id")).toString();
        const QString assistantId = ChatRepository::createMessage(
            m_database, chatId, {{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QStringLiteral("hello")}}
        ).value(QStringLiteral("id")).toString();

        QCOMPARE(
            errorFrom([&]() { (void)ChatRepository::contextRun(m_database, chatId, assistantId); }),
            QStringLiteral("No stored context is available for this response.")
        );

        m_database
            .prepare(QStringLiteral(
                "INSERT INTO context_runs (id, chat_id, user_message_id, assistant_message_id, provider, model, agent_id, snapshot_json) "
                "VALUES (?, ?, ?, ?, 'openai', 'gpt-test', ?, ?)"
            ))
            .bind(1, newId())
            .bind(2, chatId)
            .bind(3, userId)
            .bind(4, assistantId)
            .bind(5, AgentDefaults::defaultAgentId)
            .bind(6, QStringLiteral(R"({"compiler":{"id":"recent-history","version":1},"manifest":{"tokens":3},"warnings":[],"sources":[{"kind":"message"}]})"))
            .run();

        const QVariantMap run = ChatRepository::contextRun(m_database, chatId, assistantId);
        QCOMPARE(run.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-test"));
        QCOMPARE(run.value(QStringLiteral("compiler")).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("recent-history"));
        QCOMPARE(run.value(QStringLiteral("sources")).toList().size(), 1);
        QCOMPARE(run.value(QStringLiteral("userMessageId")).toString(), userId);
    }
};

QTEST_GUILESS_MAIN(CoreChatsTest)
#include "core_chats_test.moc"
