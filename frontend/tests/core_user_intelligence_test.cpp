// Hats and learned user intelligence (Core/Domains/UserIntelligence): the
// schema and its migration, the context contract, and what actually reaches
// the provider. The runtime cases inspect the requests a scripted provider
// received, never only database rows or UI state.
#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/Agents/agent_behavior.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_prompt.h"
#include "Core/Domains/UserIntelligence/user_context.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/Domains/UserIntelligence/user_learning.h"
#include "Core/Domains/UserIntelligence/user_observations.h"
#include "Core/Support/core_values.h"
#include "Core/Support/secret_store.h"
#include "Core/core_error.h"
#include "support/fake_openai.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class CoreUserIntelligenceTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;

    static QJsonObject event(const QString &type, QJsonObject fields = {})
    {
        fields.insert(QStringLiteral("type"), type);
        return fields;
    }
    static QByteArray textTurn(const QString &responseId, const QString &text)
    {
        return FakeOpenAI::sse({
            event(QStringLiteral("response.created"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
            event(QStringLiteral("response.output_text.delta"), {{QStringLiteral("delta"), text}}),
            event(QStringLiteral("response.completed"), {{QStringLiteral("response"), QJsonObject{{QStringLiteral("id"), responseId}}}}),
        });
    }

    CoreResult call(const std::function<void(AIRuntime::Callback)> &start)
    {
        CoreResult result;
        bool done = false;
        start([&](const CoreResult &value) {
            result = value;
            done = true;
        });
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(done, 10000); }();
        return result;
    }

    // One reply, start to end.
    bool runTurn(AIRuntime &runtime, const QString &chatId, const QString &message)
    {
        bool finished = false;
        bool completed = false;
        const auto connection = connect(&runtime, &AIRuntime::runEvent, this, [&](const QVariantMap &value) {
            const QString type = value.value(QStringLiteral("eventType")).toString();
            if (type == QStringLiteral("run.completed") || type == QStringLiteral("run.failed")) {
                finished = true;
                completed = type == QStringLiteral("run.completed");
            }
        });
        const CoreResult started = call([&](AIRuntime::Callback done) { runtime.startChatRun(chatId, message, this, done); });
        if (started.ok) {
            [&]() { QTRY_VERIFY_WITH_TIMEOUT(finished, 15000); }();
        }
        disconnect(connection);
        return started.ok && completed;
    }

    static QString inputText(const QJsonObject &request)
    {
        QStringList parts;
        for (const QJsonValue &value : request.value(QStringLiteral("input")).toArray()) {
            parts << value.toObject().value(QStringLiteral("role")).toString() + QStringLiteral(": ")
                    + value.toObject().value(QStringLiteral("content")).toString();
        }
        return parts.join(QLatin1Char('\n'));
    }

    QString newChat(CoreDatabase &database, const QVariantMap &extra = {})
    {
        QVariantMap input{{QStringLiteral("title"), QStringLiteral("Talk")}};
        for (auto it = extra.cbegin(); it != extra.cend(); ++it) {
            input.insert(it.key(), it.value());
        }
        return ChatRepository::createChat(database, input).value(QStringLiteral("id")).toString();
    }

    QStringList recalledChats(CoreDatabase &database, const QString &query, const QString &fromChat, const QString &hatId)
    {
        QStringList chats;
        for (const QVariant &candidate : ContextCompilers::searchChatMessages(database, query, 10, Memory::Reader{AgentDefaults::defaultAgentId, hatId, QString(), fromChat}, true)
                                             .value(QStringLiteral("candidates")).toList()) {
            chats << candidate.toMap().value(QStringLiteral("metadata")).toMap().value(QStringLiteral("chatId")).toString();
        }
        return chats;
    }

    // The default Agent on Context Assembly v3, recalling across its chats.
    void useContextAssembly(const QVariantMap &extra = {})
    {
        CoreDatabase database;
        database.open(m_databasePath);
        QVariantMap config{{QStringLiteral("totalTokens"), 32000}, {QStringLiteral("responseTokenReserve"), 4000}, {QStringLiteral("recallScope"), QStringLiteral("all-chats")}};
        config.insert(extra);
        AgentRepository::updateAgent(database, AgentDefaults::defaultAgentId, {
            {QStringLiteral("context"), QVariantMap{
                {QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("context-assembly")}, {QStringLiteral("version"), 3}}},
                {QStringLiteral("config"), config},
            }},
        });
    }

    static QStringList hatsOfMessages(CoreDatabase &database, const QString &chatId)
    {
        QStringList hats;
        for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT COALESCE(hat_id, '') AS hat FROM messages WHERE chat_id = ? ORDER BY created_at, rowid")).bind(1, chatId).all()) {
            hats << row.value(QStringLiteral("hat")).toString();
        }
        return hats;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-user-intelligence-test"));
        QCOMPARE(SecretStore::locationName(), QStringLiteral("test profile settings"));
        QVERIFY(qEnvironmentVariableIsEmpty("OPENAI_API_KEY"));
    }

    void init()
    {
        QVERIFY(m_directory.isValid());
        m_databasePath = m_directory.filePath(newId() + QStringLiteral(".db"));
        QFile::remove(ModelCatalogCache::cachePathForDatabase(m_databasePath));
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
    }

    // ---- schema ----

    void upgradeGivesEveryoneOneDefaultHatAndKeepsTheirChats()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QVariantList hats = UserHats::hats(database);
        QCOMPARE(hats.size(), 1);
        const QVariantMap everyday = hats.first().toMap();
        QVERIFY(everyday.value(QStringLiteral("isDefault")).toBool());
        QVERIFY(isUuid(everyday.value(QStringLiteral("id")).toString()));
        QCOMPARE(UserHats::activeHatId(database), everyday.value(QStringLiteral("id")).toString());
        // Learning is opt-in.
        QVERIFY(!UserHats::profile(database).value(QStringLiteral("settings")).toMap().value(QStringLiteral("learningEnabled")).toBool());
        QVERIFY(!UserHats::learningEnabled(database, everyday.value(QStringLiteral("id")).toString()));
        // New conversations land in the active Hat.
        const QString chatId = newChat(database);
        QCOMPARE(UserHats::chatHatId(database, chatId), everyday.value(QStringLiteral("id")).toString());
    }

    void aHatKeepsItsIdentityThroughEveryChange()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QVariantMap architect = UserHats::createHat(database, {
            {QStringLiteral("name"), QStringLiteral("Software architect")},
            {QStringLiteral("communication"), QStringLiteral("Terse. Diagrams over prose.")},
        });
        const QString id = architect.value(QStringLiteral("id")).toString();
        const QVariantMap renamed = UserHats::updateHat(database, id, {
            {QStringLiteral("name"), QStringLiteral("Systems architect")},
            {QStringLiteral("settings"), QVariantMap{{QStringLiteral("shareWithDelegates"), true}}},
        });
        QCOMPARE(renamed.value(QStringLiteral("id")).toString(), id);
        QCOMPARE(renamed.value(QStringLiteral("communication")).toString(), QStringLiteral("Terse. Diagrams over prose."));
        QVERIFY(renamed.value(QStringLiteral("settings")).toMap().value(QStringLiteral("shareWithDelegates")).toBool());
        QVERIFY(renamed.value(QStringLiteral("settings")).toMap().value(QStringLiteral("learning")).toBool());

        const QVariantMap copy = UserHats::duplicateHat(database, id);
        QVERIFY(copy.value(QStringLiteral("id")).toString() != id);
        QCOMPARE(copy.value(QStringLiteral("name")).toString(), QStringLiteral("Systems architect copy"));

        bool refused = false;
        try {
            UserHats::updateHat(database, id, {{QStringLiteral("name"), QStringLiteral("  ")}});
        } catch (const CoreError &) {
            refused = true;
        }
        QVERIFY(refused);
    }

    void archivingAndDeletingNeverMoveConversations()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString everyday = UserHats::defaultHatId(database);
        const QString writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
        UserHats::setActiveHat(database, writer);
        const QString chatId = newChat(database);
        QCOMPARE(UserHats::chatHatId(database, chatId), writer);

        // Archiving: the chat keeps it; the menu falls back to the default.
        UserHats::archiveHat(database, writer);
        QCOMPARE(UserHats::activeHatId(database), everyday);
        QCOMPARE(UserHats::chatHatId(database, chatId), writer);
        QCOMPARE(UserHats::hats(database, true).size(), 1);
        bool refused = false;
        try {
            UserHats::setActiveHat(database, writer);
        } catch (const CoreError &) {
            refused = true;
        }
        QVERIFY(refused);
        UserHats::restoreHat(database, writer);
        UserHats::setActiveHat(database, writer);

        UserObservations::addObservation(database, {{QStringLiteral("hatId"), writer}, {QStringLiteral("content"), QStringLiteral("Likes second person.")}});
        UserHats::deleteHat(database, writer);
        QCOMPARE(UserHats::activeHatId(database), everyday);
        // Kept, without a Hat, and a later reply won't bind it to another.
        QCOMPARE(UserHats::chatHatId(database, chatId), QStringLiteral("none"));
        QCOMPARE(UserHats::bindChatToActiveHat(database, chatId), QStringLiteral("none"));
        QCOMPARE(UserObservations::observations(database, {}, true).size(), 0);

        for (const auto &operation : {std::function<void()>([&] { UserHats::deleteHat(database, everyday); }),
                                      std::function<void()>([&] { UserHats::archiveHat(database, everyday); })}) {
            bool blocked = false;
            try {
                operation();
            } catch (const CoreError &) {
                blocked = true;
            }
            QVERIFY(blocked);
        }
    }

    void aConversationCanChangeItsHatAndAHatCanHaveAPicture()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString everyday = UserHats::defaultHatId(database);
        const QString chatId = newChat(database);
        QCOMPARE(UserHats::chatHatId(database, chatId), everyday);
        const QString writer = UserHats::createHat(database, {
            {QStringLiteral("name"), QStringLiteral("Creative writer")},
            {QStringLiteral("image"), QStringLiteral("0b6f6a6e-1111-4c2a-9a55-000000000001.png")},
        }).value(QStringLiteral("id")).toString();
        QCOMPARE(UserHats::requireHat(database, writer).value(QStringLiteral("image")).toString(),
                 QStringLiteral("0b6f6a6e-1111-4c2a-9a55-000000000001.png"));

        // Worn from inside the conversation: its next replies use it.
        UserHats::setChatHat(database, chatId, writer);
        QCOMPARE(UserHats::chatHatId(database, chatId), writer);
        QCOMPARE(UserHats::bindChatToActiveHat(database, chatId), writer);

        // A picture is a bare file name, never a path.
        for (const QString &bad : {QStringLiteral("../secret.png"), QStringLiteral("/etc/passwd"), QStringLiteral("a.exe")}) {
            bool refused = false;
            try {
                UserHats::updateHat(database, writer, {{QStringLiteral("image"), bad}});
            } catch (const CoreError &) {
                refused = true;
            }
            QVERIFY2(refused, qPrintable(bad));
        }
        QCOMPARE(UserHats::updateHat(database, writer, {{QStringLiteral("image"), QString()}}).value(QStringLiteral("image")).toString(), QString());

        UserHats::archiveHat(database, writer);
        bool refused = false;
        try {
            UserHats::setChatHat(database, chatId, writer);
        } catch (const CoreError &) {
            refused = true;
        }
        QVERIFY(refused);
    }

    void learnedNotesAreSuggestionsUntilThePersonKeepsThem()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString hat = UserHats::defaultHatId(database);
        const QVariantList written = UserObservations::recordLearned(database, hat, {
            QVariantMap{{QStringLiteral("category"), QStringLiteral("response-style")}, {QStringLiteral("content"), QStringLiteral("Prefers short answers.")},
                        {QStringLiteral("confidence"), 0.7}, {QStringLiteral("evidence"), QVariantList{QVariantMap{{QStringLiteral("messageId"), QStringLiteral("m1")}}}}},
            // Sensitive traits are never kept, whatever the model said.
            QVariantMap{{QStringLiteral("category"), QStringLiteral("interest")}, {QStringLiteral("content"), QStringLiteral("Is religious and goes to church.")},
                        {QStringLiteral("confidence"), 0.9}},
            QVariantMap{{QStringLiteral("category"), QStringLiteral("made-up")}, {QStringLiteral("content"), QStringLiteral("Anything.")}},
        });
        QCOMPARE(written.size(), 1);
        const QVariantMap note = written.first().toMap();
        QCOMPARE(note.value(QStringLiteral("status")).toString(), QStringLiteral("suggested"));
        QCOMPARE(note.value(QStringLiteral("origin")).toString(), QStringLiteral("learned"));
        QCOMPARE(note.value(QStringLiteral("scope")).toString(), QStringLiteral("hat"));
        QVERIFY(UserObservations::approvedFor(database, hat).isEmpty());

        // Seen again: more evidence, not a duplicate.
        UserObservations::recordLearned(database, hat, {QVariantMap{
            {QStringLiteral("category"), QStringLiteral("response-style")}, {QStringLiteral("content"), QStringLiteral("prefers short answers")},
            {QStringLiteral("confidence"), 0.6}, {QStringLiteral("evidence"), QVariantList{QVariantMap{{QStringLiteral("messageId"), QStringLiteral("m2")}}}}}});
        QCOMPARE(UserObservations::observations(database, hat, true).size(), 1);
        QCOMPARE(UserObservations::observations(database, hat, true).first().toMap().value(QStringLiteral("evidence")).toList().size(), 2);

        // Rewriting makes it the person's own words.
        const QVariantMap edited = UserObservations::updateObservation(database, note.value(QStringLiteral("id")).toString(), {
            {QStringLiteral("content"), QStringLiteral("Prefers short answers with the code first.")}});
        QCOMPARE(edited.value(QStringLiteral("origin")).toString(), QStringLiteral("person"));
        QCOMPARE(edited.value(QStringLiteral("status")).toString(), QStringLiteral("approved"));
        QCOMPARE(UserObservations::approvedFor(database, hat).size(), 1);

        // Clearing learned notes keeps the person's.
        UserObservations::recordLearned(database, hat, {QVariantMap{
            {QStringLiteral("category"), QStringLiteral("workflow")}, {QStringLiteral("content"), QStringLiteral("Reviews diffs before merging.")},
            {QStringLiteral("evidence"), QVariantList{QVariantMap{{QStringLiteral("messageId"), QStringLiteral("m3")}}}}}});
        QCOMPARE(UserObservations::clearLearned(database, hat), 1);
        QCOMPARE(UserObservations::observations(database, hat, true).size(), 1);
    }

    // ---- the context contract ----

    void contextSeparatesAuthoredHatAndLearnedLayers()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        UserHats::updateProfile(database, {{QStringLiteral("communication"), QStringLiteral("Plain English, no jargon without a gloss.")}});
        const QString architect = UserHats::createHat(database, {
            {QStringLiteral("name"), QStringLiteral("Software architect")},
            {QStringLiteral("about"), QStringLiteral("Principal engineer on a C++ desktop app.")},
            {QStringLiteral("communication"), QStringLiteral("Terse bullet points. Lead with trade-offs.")},
        }).value(QStringLiteral("id")).toString();
        const QString writer = UserHats::createHat(database, {
            {QStringLiteral("name"), QStringLiteral("Creative writer")},
            {QStringLiteral("communication"), QStringLiteral("Warm, flowing prose. Offer imagery.")},
        }).value(QStringLiteral("id")).toString();
        UserObservations::addObservation(database, {{QStringLiteral("hatId"), architect}, {QStringLiteral("category"), QStringLiteral("response-style")},
                                                    {QStringLiteral("content"), QStringLiteral("Wants code before explanation.")}});
        UserObservations::recordLearned(database, architect, {QVariantMap{
            {QStringLiteral("category"), QStringLiteral("expertise")}, {QStringLiteral("content"), QStringLiteral("Unverified guess about Rust.")},
            {QStringLiteral("evidence"), QVariantList{QVariantMap{{QStringLiteral("messageId"), QStringLiteral("x")}}}}}});

        const UserContext::Prepared asArchitect = UserContext::prepare(database, architect, UserContext::Purpose::Conversation, QStringLiteral("Design the cache"));
        QVERIFY(asArchitect.instructions.contains(QStringLiteral("Plain English")));
        QVERIFY(asArchitect.instructions.contains(QStringLiteral("Terse bullet points")));
        QVERIFY(asArchitect.instructions.contains(QStringLiteral("they don't change who you are")));
        QVERIFY(!asArchitect.instructions.contains(QStringLiteral("Warm, flowing prose")));
        QVERIFY(asArchitect.observations.contains(QStringLiteral("Wants code before explanation.")));
        QVERIFY(!asArchitect.observations.contains(QStringLiteral("Unverified guess"))); // a suggestion is never sent
        QVERIFY(asArchitect.observations.startsWith(QStringLiteral("<archivist-user-observations>")));
        QVERIFY(!asArchitect.instructions.contains(QStringLiteral("Wants code before explanation.")));
        QCOMPARE(asArchitect.manifest.value(QStringLiteral("hatId")).toString(), architect);
        QVERIFY(!asArchitect.manifest.value(QStringLiteral("items")).toList().isEmpty());

        const UserContext::Prepared asWriter = UserContext::prepare(database, writer, UserContext::Purpose::Conversation, QStringLiteral("Design the cache"));
        QVERIFY(asWriter.instructions.contains(QStringLiteral("Warm, flowing prose")));
        QVERIFY(asWriter.instructions.contains(QStringLiteral("Plain English")));
        QVERIFY(!asWriter.instructions.contains(QStringLiteral("Principal engineer")));
        QVERIFY(asWriter.observations.isEmpty()); // the architect's notes stay there

        // Delegates: nothing unless the Hat shares, and never About me or notes.
        QVERIFY(UserContext::prepare(database, architect, UserContext::Purpose::Delegated, {}).instructions.contains(QStringLiteral("Plain English")) == false);
        UserHats::updateHat(database, architect, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("shareWithDelegates"), true}}}});
        const UserContext::Prepared delegated = UserContext::prepare(database, architect, UserContext::Purpose::Delegated, {});
        QVERIFY(delegated.instructions.contains(QStringLiteral("Terse bullet points")));
        QVERIFY(!delegated.instructions.contains(QStringLiteral("Principal engineer")));
        QVERIFY(delegated.observations.isEmpty());
    }

    void longPreferencesStayWithinTheBudget()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString hat = UserHats::createHat(database, {
            {QStringLiteral("name"), QStringLiteral("Researcher")},
            {QStringLiteral("about"), QString(3900, QLatin1Char('a'))},
            {QStringLiteral("workingStyle"), QString(3900, QLatin1Char('b'))},
            {QStringLiteral("communication"), QStringLiteral("Cite sources.")},
        }).value(QStringLiteral("id")).toString();
        const UserContext::Prepared prepared = UserContext::prepare(database, hat, UserContext::Purpose::Conversation, {});
        QVERIFY(prepared.instructions.contains(QStringLiteral("Cite sources.")));
        QVERIFY(ContextCompilers::estimateTokens(prepared.instructions) < 900);
    }

    void recallAcrossChatsNeverCrossesHats()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
        const QString agentId = AgentDefaults::defaultAgentId;
        const QString work = newChat(database);
        const QString private_ = newChat(database, {{QStringLiteral("hatId"), writer}});
        const QString current = newChat(database);
        for (const QString &chatId : {work, private_}) {
            const QVariantMap message = ChatRepository::insertMessage(database, chatId, QStringLiteral("user"), QStringLiteral("the zeppelin manuscript"), QStringLiteral("complete"));
            database.prepare(QStringLiteral("UPDATE messages SET agent_id = ? WHERE id = ?")).bind(1, agentId).bind(2, message.value(QStringLiteral("id"))).run();
        }
        const QVariantList found = ContextCompilers::searchChatMessages(database, QStringLiteral("zeppelin"), 10, Memory::Reader{agentId, UserHats::chatHatId(database, current), QString(), current}, true)
                                       .value(QStringLiteral("candidates")).toList();
        QStringList chats;
        for (const QVariant &candidate : found) {
            chats << candidate.toMap().value(QStringLiteral("metadata")).toMap().value(QStringLiteral("chatId")).toString();
        }
        QVERIFY2(chats.contains(work), qPrintable(chats.join(QLatin1Char(','))));
        QVERIFY(!chats.contains(private_));
    }

    // ---- what reaches the provider ----

    void switchingHatsChangesRepliesButNotTheAgentOrOlderConversations()
    {
        QString architect;
        QString writer;
        QString architectChat;
        QString agentText;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            architect = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")},
                                                       {QStringLiteral("communication"), QStringLiteral("Terse bullet points.")}}).value(QStringLiteral("id")).toString();
            writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")},
                                                    {QStringLiteral("communication"), QStringLiteral("Warm, flowing prose.")}}).value(QStringLiteral("id")).toString();
            UserObservations::addObservation(database, {{QStringLiteral("hatId"), architect}, {QStringLiteral("category"), QStringLiteral("response-style")},
                                                        {QStringLiteral("content"), QStringLiteral("Wants code before explanation.")}});
            UserHats::setActiveHat(database, architect);
            architectChat = newChat(database);
            agentText = AgentBehavior::compile(*AgentRepository::agentById(database, AgentDefaults::defaultAgentId)).text;
        }

        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));

        openai.responses.append(textTurn(QStringLiteral("r1"), QStringLiteral("- one")));
        QVERIFY(runTurn(runtime, architectChat, QStringLiteral("How should I cache this?")));
        const QJsonObject first = openai.requests.last();
        const QString firstInstructions = first.value(QStringLiteral("instructions")).toString();
        // The Agent's identity comes first and stays whole.
        QVERIFY(firstInstructions.startsWith(agentText));
        QVERIFY(firstInstructions.contains(QStringLiteral("Terse bullet points.")));
        QVERIFY(!firstInstructions.contains(QStringLiteral("Warm, flowing prose.")));
        // The kept note travels as a quoted user-role note before the request, not as system text.
        const QJsonArray input = first.value(QStringLiteral("input")).toArray();
        QVERIFY(input.size() >= 2);
        QCOMPARE(input.at(input.size() - 2).toObject().value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        QVERIFY(input.at(input.size() - 2).toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("Wants code before explanation.")));
        QVERIFY(input.last().toObject().value(QStringLiteral("content")).toString().contains(QStringLiteral("How should I cache this?")));
        QVERIFY(!firstInstructions.contains(QStringLiteral("Wants code before explanation.")));

        // Switch: new conversations use the writer Hat; the old one keeps its own.
        QString writerChat;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserHats::setActiveHat(database, writer);
            writerChat = newChat(database);
        }
        openai.responses.append(textTurn(QStringLiteral("r2"), QStringLiteral("Once upon a time")));
        QVERIFY(runTurn(runtime, writerChat, QStringLiteral("Describe the harbour at dawn.")));
        const QString writerInstructions = openai.requests.last().value(QStringLiteral("instructions")).toString();
        QVERIFY(writerInstructions.startsWith(agentText));
        QVERIFY(writerInstructions.contains(QStringLiteral("Warm, flowing prose.")));
        QVERIFY(!writerInstructions.contains(QStringLiteral("Terse bullet points.")));
        QVERIFY(!inputText(openai.requests.last()).contains(QStringLiteral("Wants code before explanation.")));

        openai.responses.append(textTurn(QStringLiteral("r3"), QStringLiteral("- two")));
        QVERIFY(runTurn(runtime, architectChat, QStringLiteral("And invalidation?")));
        QVERIFY(openai.requests.last().value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Terse bullet points.")));

        // The run records its Hat, and the manifest shows what was used.
        CoreDatabase database;
        database.open(m_databasePath);
        QCOMPARE(database.prepare(QStringLiteral("SELECT hat_id FROM ai_runs WHERE chat_id = ? LIMIT 1")).bind(1, writerChat).scalar().toString(), writer);
        const QString assistantId = database.prepare(QStringLiteral("SELECT assistant_message_id FROM ai_runs WHERE chat_id = ? ORDER BY started_at DESC LIMIT 1"))
                                        .bind(1, architectChat).scalar().toString();
        const QVariantMap contextRun = ChatRepository::contextRun(database, architectChat, assistantId);
        const QVariantMap userContext = contextRun.value(QStringLiteral("manifest")).toMap().value(QStringLiteral("userContext")).toMap();
        QVERIFY2(!userContext.isEmpty(), qPrintable(QStringList(contextRun.keys()).join(QLatin1Char(','))));
        QCOMPARE(userContext.value(QStringLiteral("hatId")).toString(), architect);
        bool listed = false;
        for (const QVariant &item : userContext.value(QStringLiteral("items")).toList()) {
            listed = listed || (item.toMap().value(QStringLiteral("source")).toString() == QStringLiteral("observation")
                                && item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("included"));
        }
        QVERIFY(listed);
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    void delegatedWorkKeepsTheHatItWasAssignedUnder()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        const QString architect = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")},
                                                                 {QStringLiteral("about"), QStringLiteral("Private: working on Project Falcon.")},
                                                                 {QStringLiteral("communication"), QStringLiteral("Terse bullet points.")},
                                                                 {QStringLiteral("settings"), QVariantMap{{QStringLiteral("shareWithDelegates"), true}}}})
                                      .value(QStringLiteral("id")).toString();
        UserHats::setActiveHat(database, architect);
        const QString chatId = newChat(database);
        const QVariantMap task = AgentTasks::createTask(database, {
            {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
            {QStringLiteral("originChatId"), chatId},
            {QStringLiteral("assignment"), QVariantMap{{QStringLiteral("title"), QStringLiteral("Review")}, {QStringLiteral("objective"), QStringLiteral("Review the design.")},
                                                       {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("Done")}},
                                                       // The default Agent may use a paid model, so the task needs a cap.
                                                       {QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100000}}}}},
        }).value(QStringLiteral("task")).toMap();
        QCOMPARE(task.value(QStringLiteral("hatId")).toString(), architect);

        // The person switches; the task is unchanged.
        UserHats::setActiveHat(database, UserHats::defaultHatId(database));
        const QVariantMap again = *AgentTasks::taskById(database, task.value(QStringLiteral("id")).toString());
        QCOMPARE(again.value(QStringLiteral("hatId")).toString(), architect);

        TaskPrompt::Turn turn;
        turn.userContext = UserContext::prepare(database, again.value(QStringLiteral("hatId")).toString(), UserContext::Purpose::Delegated, {}).instructions;
        const QVariantMap definition = AgentTasks::pinnedAgent(database, again.value(QStringLiteral("id")).toString());
        const QString instructions = TaskPrompt::instructions(definition, turn);
        QVERIFY(instructions.startsWith(AgentBehavior::compile(definition).text.trimmed()));
        QVERIFY(instructions.contains(QStringLiteral("Terse bullet points.")));
        QVERIFY(!instructions.contains(QStringLiteral("Project Falcon")));
    }

    void learningIsOptInBoundedAndOnlySuggests()
    {
        QString hat;
        QString chatId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            hat = UserHats::defaultHatId(database);
            chatId = newChat(database);
        }
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));

        // Off: a correction gets a reply and nothing else.
        openai.responses.append(textTurn(QStringLiteral("a1"), QStringLiteral("Long answer.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Explain the build.")));
        openai.responses.append(textTurn(QStringLiteral("a2"), QStringLiteral("Short.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Too long. From now on keep answers short please.")));
        QTest::qWait(300);
        QCOMPARE(openai.requests.size(), 2);

        // On: the next reply is followed by one bounded learning request.
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserHats::updateProfile(database, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learningEnabled"), true}}}});
        }
        QList<QVariantMap> learned;
        connect(&runtime, &AIRuntime::learningEvent, this, [&](const QVariantMap &value) { learned.append(value); });
        openai.responses.append(textTurn(QStringLiteral("a3"), QStringLiteral("Done.")));
        openai.responses.append(textTurn(QStringLiteral("l1"),
            QStringLiteral(R"({"observations":[{"category":"response-style","content":"Prefers short answers.","confidence":0.8,"messages":[2]},)"
                           R"({"category":"interest","content":"Has an illness.","confidence":0.9,"messages":[1]},)"
                           R"({"category":"workflow","content":"Unsupported claim.","confidence":0.9,"messages":[]}]})")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Now the tests.")));
        QTRY_COMPARE_WITH_TIMEOUT(learned.size(), 1, 10000);
        QCOMPARE(openai.requests.size(), 4);
        const QJsonObject learning = openai.requests.last();
        QVERIFY(learning.value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Never infer or record health")));
        QVERIFY(learning.value(QStringLiteral("max_output_tokens")).toInt() <= UserLearning::maxOutputTokens);
        QVERIFY(learning.value(QStringLiteral("tools")).toArray().isEmpty());
        QVERIFY(inputText(learning).contains(QStringLiteral("From now on keep answers short")));
        QCOMPARE(learned.first().value(QStringLiteral("written")).toInt(), 1);

        {
            CoreDatabase database;
            database.open(m_databasePath);
            const QVariantList notes = UserObservations::observations(database, hat, true);
            QCOMPARE(notes.size(), 1);
            const QVariantMap note = notes.first().toMap();
            QCOMPARE(note.value(QStringLiteral("status")).toString(), QStringLiteral("suggested"));
            QCOMPARE(note.value(QStringLiteral("evidence")).toList().first().toMap().value(QStringLiteral("chatId")).toString(), chatId);
            // A suggestion never reaches a model.
            QVERIFY(UserContext::prepare(database, hat, UserContext::Purpose::Conversation, {}).observations.isEmpty());
        }

        // Read once: the next reply does not trigger another pass.
        openai.responses.append(textTurn(QStringLiteral("a4"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Thanks.")));
        QTest::qWait(300);
        QCOMPARE(openai.requests.size(), 5);

        // A provider failure keeps nothing and leaves the messages unread.
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserObservations::clearLearned(database, hat);
        }
        openai.statuses = {200, 400};
        openai.responses.append(textTurn(QStringLiteral("a5"), QStringLiteral("Sure.")));
        learned.clear();
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Please don't use headings, always plain paragraphs.")));
        QTRY_COMPARE_WITH_TIMEOUT(learned.size(), 1, 10000);
        QVERIFY(!learned.first().value(QStringLiteral("error")).toString().isEmpty());
        {
            CoreDatabase database;
            database.open(m_databasePath);
            QVERIFY(UserObservations::observations(database, hat, true).isEmpty());
            QVERIFY(!UserLearning::pending(database, chatId, hat).messages.isEmpty());
        }
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    // ---- final corrective pass ----

    // A conversation that changes Hat keeps each earlier message with the
    // Hat it was written under; recall in other conversations follows the
    // message, not the conversation's current Hat.
    void switchingAConversationsHatMidwayKeepsEarlierMessagesWithTheirHat()
    {
        QString architect;
        QString writer;
        QString chatId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            architect = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")}}).value(QStringLiteral("id")).toString();
            writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
            UserHats::setActiveHat(database, architect);
            chatId = newChat(database);
        }
        useContextAssembly();
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));

        openai.responses.append(textTurn(QStringLiteral("s1"), QStringLiteral("Noted.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("The zeppelin service caches in Redis cluster seven.")));
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserHats::setChatHat(database, chatId, writer);
        }
        openai.responses.append(textTurn(QStringLiteral("s2"), QStringLiteral("Chapter two.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Write the next chapter about the zeppelin.")));
        // Continuity: the conversation itself still sees everything said in it.
        QVERIFY(inputText(openai.requests.last()).contains(QStringLiteral("Redis cluster seven")));

        QString writerChat;
        QString architectChat;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            QCOMPARE(hatsOfMessages(database, chatId), (QStringList{architect, architect, writer, writer}));
            // The switch moved no run either.
            QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM ai_runs WHERE chat_id = ? AND hat_id = ?")).bind(1, chatId).bind(2, architect).scalar().toInt(), 1);
            writerChat = newChat(database, {{QStringLiteral("hatId"), writer}});
            architectChat = newChat(database, {{QStringLiteral("hatId"), architect}});
            // Recall from another conversation: the architect's message stays
            // with the architect, the writer's goes with the writer.
            QVERIFY(recalledChats(database, QStringLiteral("Redis"), architectChat, architect).contains(chatId));
            QVERIFY(!recalledChats(database, QStringLiteral("Redis"), writerChat, writer).contains(chatId));
            QVERIFY(recalledChats(database, QStringLiteral("chapter"), writerChat, writer).contains(chatId));
            QVERIFY(!recalledChats(database, QStringLiteral("chapter"), architectChat, architect).contains(chatId));
        }
        // And what actually reaches the provider.
        openai.responses.append(textTurn(QStringLiteral("s3"), QStringLiteral("Once.")));
        QVERIFY(runTurn(runtime, writerChat, QStringLiteral("Where does the zeppelin cache live? Redis?")));
        QVERIFY(!inputText(openai.requests.last()).contains(QStringLiteral("Redis cluster seven")));
        openai.responses.append(textTurn(QStringLiteral("s4"), QStringLiteral("Seven.")));
        QVERIFY(runTurn(runtime, architectChat, QStringLiteral("Where does the zeppelin cache live? Redis?")));
        QVERIFY(inputText(openai.requests.last()).contains(QStringLiteral("Redis cluster seven")));
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    // The learner reads each message as the Hat it was written under: a
    // switch mid-conversation never feeds one Hat's words to another.
    void learningReadsEachMessageUnderTheHatItWasWrittenIn()
    {
        QString architect;
        QString writer;
        QString chatId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            architect = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")},
                                                       {QStringLiteral("settings"), QVariantMap{{QStringLiteral("learning"), false}}}}).value(QStringLiteral("id")).toString();
            writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
            UserHats::setActiveHat(database, architect);
            UserHats::updateProfile(database, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learningEnabled"), true}}}});
            chatId = newChat(database);
        }
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));
        QList<QVariantMap> learned;
        connect(&runtime, &AIRuntime::learningEvent, this, [&](const QVariantMap &value) { learned.append(value); });

        // Under the architect (learning off there): nothing is learned.
        openai.responses.append(textTurn(QStringLiteral("a1"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("From now on always answer with SQL tables.")));
        openai.responses.append(textTurn(QStringLiteral("a2"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Too verbose. Always give the schema first.")));
        QTest::qWait(300);
        QCOMPARE(openai.requests.size(), 2);

        // The conversation switches to the writer, where learning is on.
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserHats::setChatHat(database, chatId, writer);
        }
        openai.responses.append(textTurn(QStringLiteral("w1"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("I prefer present tense in my stories.")));
        openai.responses.append(textTurn(QStringLiteral("w2"), QStringLiteral("Ok.")));
        openai.responses.append(textTurn(QStringLiteral("wl"),
            QStringLiteral(R"({"observations":[{"category":"response-style","content":"Prefers present tense in fiction.","confidence":0.8,"messages":[1]}]})")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Please don't switch tenses, always present.")));
        QTRY_COMPARE_WITH_TIMEOUT(learned.size(), 1, 10000);
        QCOMPARE(learned.first().value(QStringLiteral("hatId")).toString(), writer);
        const QString learning = inputText(openai.requests.last());
        QVERIFY(learning.contains(QStringLiteral("present tense")));
        QVERIFY2(!learning.contains(QStringLiteral("SQL tables")) && !learning.contains(QStringLiteral("schema first")), qPrintable(learning));

        CoreDatabase database;
        database.open(m_databasePath);
        QCOMPARE(UserObservations::observations(database, writer, true).size(), 1);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM user_observations WHERE hat_id = ?")).bind(1, architect).scalar().toInt(), 0);
        // The writer's messages are read; the architect's are untouched, for the architect alone.
        QVERIFY(UserLearning::pending(database, chatId, writer).messages.isEmpty());
        QCOMPARE(UserLearning::pending(database, chatId, architect).messages.size(), 2);
        // Evidence points at the message; its words are read from there, never copied.
        const QVariantMap note = UserObservations::observations(database, writer, true).first().toMap();
        QVERIFY(!database.prepare(QStringLiteral("SELECT evidence_json FROM user_observations WHERE id = ?")).bind(1, note.value(QStringLiteral("id"))).scalar().toString().contains(QStringLiteral("present")));
        QVERIFY(note.value(QStringLiteral("evidence")).toList().first().toMap().value(QStringLiteral("excerpt")).toString().contains(QStringLiteral("present tense")));
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    // Clearing learned notes or turning learning off while a pass is in
    // flight: the pass's answer is dropped.
    void clearingOrDisablingDuringAPassKeepsNothing()
    {
        QString hat;
        QString chatId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            hat = UserHats::defaultHatId(database);
            UserHats::updateProfile(database, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learningEnabled"), true}}}});
            chatId = newChat(database);
        }
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));
        QList<QVariantMap> learned;
        connect(&runtime, &AIRuntime::learningEvent, this, [&](const QVariantMap &value) { learned.append(value); });
        const QByteArray answer = textTurn(QStringLiteral("l"),
            QStringLiteral(R"({"observations":[{"category":"response-style","content":"Prefers short answers.","confidence":0.8,"messages":[1]}]})"));

        openai.responses.append(textTurn(QStringLiteral("c1"), QStringLiteral("Long.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Explain the build.")));
        // Each event of the next replies arrives slowly, so the pass is in
        // flight while the person clears what was learned.
        openai.gapMs = 400;
        openai.responses.append(textTurn(QStringLiteral("c2"), QStringLiteral("Short.")));
        openai.responses.append(answer);
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Too long. From now on keep answers short please.")));
        QTRY_COMPARE_WITH_TIMEOUT(openai.requests.size(), 3, 10000);
        QVERIFY(learned.isEmpty());
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserObservations::clearLearned(database, hat);
        }
        QTRY_COMPARE_WITH_TIMEOUT(learned.size(), 1, 10000);
        QCOMPARE(learned.first().value(QStringLiteral("written")).toInt(), 0);
        QCOMPARE(learned.first().value(QStringLiteral("discarded")).toString(), QStringLiteral("cleared"));
        {
            CoreDatabase database;
            database.open(m_databasePath);
            QVERIFY(UserObservations::observations(database, hat, true).isEmpty());
            // What was cleared stays forgotten: those messages aren't read again.
            QVERIFY(UserLearning::pending(database, chatId, hat).messages.isEmpty());
        }

        // Turned off mid-pass: nothing is written, and the message stays unread.
        openai.gapMs = 0;
        openai.responses.append(textTurn(QStringLiteral("c3"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Always plain paragraphs, never headings.")));
        QTest::qWait(200);
        QCOMPARE(openai.requests.size(), 4);
        openai.gapMs = 400;
        openai.responses.append(answer);
        learned.clear();
        QVERIFY(call([&](AIRuntime::Callback done) { runtime.learnNow(hat, this, done); }).ok);
        QTRY_COMPARE_WITH_TIMEOUT(openai.requests.size(), 5, 10000);
        {
            CoreDatabase database;
            database.open(m_databasePath);
            UserHats::updateHat(database, hat, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learning"), false}}}});
        }
        QTRY_COMPARE_WITH_TIMEOUT(learned.size(), 1, 10000);
        QCOMPARE(learned.first().value(QStringLiteral("written")).toInt(), 0);
        QCOMPARE(learned.first().value(QStringLiteral("discarded")).toString(), QStringLiteral("disabled"));
        CoreDatabase database;
        database.open(m_databasePath);
        QVERIFY(UserObservations::observations(database, hat, true).isEmpty());
        QCOMPARE(UserLearning::pending(database, chatId, hat).messages.size(), 1);
        openai.gapMs = 0;
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    // Work an AI run delegates works under the Hat that run was pinned to,
    // even when the conversation changes Hat before the task is created;
    // a sub-task works under its parent's.
    void delegatedWorkTakesTheRunsHatNotTheConversationsCurrentOne()
    {
        QString architect;
        QString writer;
        QString chatId;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            architect = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")}}).value(QStringLiteral("id")).toString();
            writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
            UserHats::setActiveHat(database, architect);
            chatId = newChat(database);
        }
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        {
            AIRuntime runtime;
            QVERIFY(runtime.start(m_databasePath));
            openai.responses.append(textTurn(QStringLiteral("d1"), QStringLiteral("On it.")));
            QVERIFY(runTurn(runtime, chatId, QStringLiteral("Plan the migration.")));
        }
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");

        CoreDatabase database;
        database.open(m_databasePath);
        const QString runId = database.prepare(QStringLiteral("SELECT id FROM ai_runs WHERE chat_id = ?")).bind(1, chatId).scalar().toString();
        // The person switches the conversation while that run is delegating.
        UserHats::setChatHat(database, chatId, writer);
        UserHats::setActiveHat(database, writer);
        const QVariantMap assignment{{QStringLiteral("title"), QStringLiteral("Review")}, {QStringLiteral("objective"), QStringLiteral("Review the plan.")},
                                     {QStringLiteral("acceptanceCriteria"), QVariantList{QStringLiteral("Done")}},
                                     {QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 100000}}}};
        // The Agent may delegate one level, so the task can have a sub-task.
        QVariantMap policy = AgentRepository::agentById(database, AgentDefaults::defaultAgentId)->value(QStringLiteral("policy")).toMap();
        QStringList permissions = policy.value(QStringLiteral("permissions")).toStringList();
        permissions << QStringLiteral("tasks.delegate");
        policy.insert(QStringLiteral("permissions"), permissions);
        policy.insert(QStringLiteral("maxDelegationDepth"), 1);
        policy.insert(QStringLiteral("maxDelegatedTasks"), 2);
        AgentRepository::updateAgent(database, AgentDefaults::defaultAgentId, {{QStringLiteral("policy"), policy}});
        const QVariantMap task = AgentTasks::createTask(database, {
            {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
            {QStringLiteral("originChatId"), chatId},
            {QStringLiteral("originRunId"), runId},
            {QStringLiteral("assignment"), assignment},
        }).value(QStringLiteral("task")).toMap();
        QCOMPARE(task.value(QStringLiteral("hatId")).toString(), architect);
        // It runs, and delegates in turn.
        database.prepare(QStringLiteral("UPDATE agent_tasks SET status = 'running' WHERE id = ?"))
            .bind(1, task.value(QStringLiteral("id"))).run();
        QVariantMap childAssignment = assignment;
        childAssignment.insert(QStringLiteral("budget"), QVariantMap{{QStringLiteral("limitMicros"), 1000}});
        const QVariantMap child = AgentTasks::createTask(database, {
            {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
            {QStringLiteral("parentTaskId"), task.value(QStringLiteral("id"))},
            {QStringLiteral("assignment"), childAssignment},
        }).value(QStringLiteral("task")).toMap();
        QCOMPARE(child.value(QStringLiteral("hatId")).toString(), architect);
        // A run with no Hat delegates with none, never the conversation's.
        database.prepare(QStringLiteral("UPDATE ai_runs SET hat_id = NULL WHERE id = ?")).bind(1, runId).run();
        QVariantMap other = assignment;
        other.insert(QStringLiteral("title"), QStringLiteral("Other"));
        const QVariantMap orphan = AgentTasks::createTask(database, {
            {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
            {QStringLiteral("originChatId"), chatId},
            {QStringLiteral("originRunId"), runId},
            {QStringLiteral("assignment"), other},
        }).value(QStringLiteral("task")).toMap();
        QVERIFY(orphan.value(QStringLiteral("hatId")).toString().isEmpty());
    }

    // A large profile and many kept notes stay inside the Agent's context
    // budget on both compiler paths, and the Inspector says what was sent.
    void largeProfilesStayInsideTheContextBudget()
    {
        QString hat;
        QString chatId;
        QStringList notes;
        const QString longText = QStringLiteral("I care about precise, careful engineering. ").repeated(90);
        {
            CoreDatabase database;
            database.open(m_databasePath);
            hat = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Software architect")},
                                                 {QStringLiteral("about"), longText}, {QStringLiteral("workingStyle"), longText}, {QStringLiteral("communication"), longText}})
                      .value(QStringLiteral("id")).toString();
            UserHats::updateProfile(database, {{QStringLiteral("about"), longText}, {QStringLiteral("workingStyle"), longText}});
            UserHats::setActiveHat(database, hat);
            for (int index = 0; index < 8; ++index) {
                const QString content = QStringLiteral("Wants response style rule number %1 followed closely in every answer given.").arg(index);
                notes << content;
                UserObservations::addObservation(database, {{QStringLiteral("hatId"), hat}, {QStringLiteral("category"), QStringLiteral("response-style")}, {QStringLiteral("content"), content}});
            }
            chatId = newChat(database);
            for (int index = 0; index < 40; ++index) {
                ChatRepository::insertMessage(database, chatId, index % 2 ? QStringLiteral("assistant") : QStringLiteral("user"),
                                              QStringLiteral("Earlier message %1. ").arg(index) + QString(400, QLatin1Char('x')), QStringLiteral("complete"));
            }
            AgentRepository::updateAgent(database, AgentDefaults::defaultAgentId, {
                {QStringLiteral("context"), QVariantMap{
                    {QStringLiteral("compiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("recent-history")}, {QStringLiteral("version"), 1}}},
                    {QStringLiteral("config"), QVariantMap{{QStringLiteral("totalTokens"), 7000}, {QStringLiteral("responseTokenReserve"), 4000}}},
                }},
            });
        }
        FakeOpenAI openai;
        qputenv("OPENAI_API_KEY", "test-key");
        qputenv("OPENAI_BASE_URL", openai.baseUrl().toUtf8());
        AIRuntime runtime;
        QVERIFY(runtime.start(m_databasePath));
        const auto manifestOf = [&](const QString &chat) {
            CoreDatabase database;
            database.open(m_databasePath);
            const QString assistantId = database.prepare(QStringLiteral("SELECT assistant_message_id FROM ai_runs WHERE chat_id = ? ORDER BY started_at DESC, rowid DESC LIMIT 1"))
                                            .bind(1, chat).scalar().toString();
            return ChatRepository::contextRun(database, chat, assistantId).value(QStringLiteral("manifest")).toMap();
        };

        // Context Compilers v1/v2: the person's context comes out of the budget.
        openai.responses.append(textTurn(QStringLiteral("b1"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Review the cache design.")));
        QVariantMap manifest = manifestOf(chatId);
        const int userTokens = manifest.value(QStringLiteral("userContextTokens")).toInt();
        QCOMPARE(manifest.value(QStringLiteral("totalBudget")).toInt(), 7000);
        QVERIFY(userTokens > 500);
        int instructionTokens = 0;
        {
            CoreDatabase database;
            database.open(m_databasePath);
            instructionTokens = ContextCompilers::estimateTokens(UserContext::prepare(database, hat, UserContext::Purpose::Conversation, QStringLiteral("Review the cache design.")).instructions);
        }
        QVERIFY(instructionTokens > 0 && instructionTokens < userTokens);
        // Everything compiled plus the person's preferences fits what the Agent allows.
        QVERIFY2(manifest.value(QStringLiteral("estimatedInputTokens")).toInt() + instructionTokens <= 7000 - 4000,
                 qPrintable(QString::number(manifest.value(QStringLiteral("estimatedInputTokens")).toInt() + instructionTokens)));
        QVERIFY(inputText(openai.requests.last()).contains(notes.first()));

        // Context Assembly v3: each note is budgeted in the one ledger; a
        // small cap leaves some out and the Inspector says which.
        useContextAssembly({{QStringLiteral("memoryTokens"), 250}});
        openai.responses.append(textTurn(QStringLiteral("b2"), QStringLiteral("Ok.")));
        QVERIFY(runTurn(runtime, chatId, QStringLiteral("Review the cache design again.")));
        const QJsonObject request = openai.requests.last();
        manifest = manifestOf(chatId);
        const QVariantMap ledger = manifest.value(QStringLiteral("assembly")).toMap().value(QStringLiteral("ledger")).toMap();
        QCOMPARE(ledger.value(QStringLiteral("used")).toInt(), manifest.value(QStringLiteral("estimatedInputTokens")).toInt());
        QVERIFY(!ledger.value(QStringLiteral("overBudget")).toBool());
        int memoryTokens = -1;
        for (const QVariant &line : ledger.value(QStringLiteral("lines")).toList()) {
            if (line.toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("memory")) {
                memoryTokens = line.toMap().value(QStringLiteral("tokens")).toInt();
            }
        }
        QVERIFY2(memoryTokens > 0 && memoryTokens <= 250, qPrintable(QString::number(memoryTokens)));
        const QString sent = inputText(request);
        int included = 0;
        int omitted = 0;
        for (const QVariant &value : manifest.value(QStringLiteral("userContext")).toMap().value(QStringLiteral("items")).toList()) {
            const QVariantMap item = value.toMap();
            if (item.value(QStringLiteral("source")).toString() != QStringLiteral("observation")) {
                continue;
            }
            const QString text = item.value(QStringLiteral("excerpt")).toString();
            if (item.value(QStringLiteral("status")).toString() == QStringLiteral("included")) {
                ++included;
                QVERIFY2(sent.contains(text.left(60)), qPrintable(text));
            } else {
                ++omitted;
                QVERIFY(!item.value(QStringLiteral("reason")).toString().isEmpty());
                QVERIFY2(!sent.contains(text.left(60)), qPrintable(text));
            }
        }
        QVERIFY(included >= 1);
        QVERIFY(omitted >= 1);
        // The Agent's identity still comes first; the person's preferences follow.
        const QString instructions = request.value(QStringLiteral("instructions")).toString();
        CoreDatabase database;
        database.open(m_databasePath);
        QVERIFY(instructions.startsWith(AgentBehavior::compile(*AgentRepository::agentById(database, AgentDefaults::defaultAgentId)).text));
        QVERIFY(instructions.contains(QStringLiteral("I care about precise")));
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
    }

    // Archiving keeps a Hat's history in it; deleting takes the Hat off its
    // messages, so they reach no other conversation and nothing learns from them.
    void archivingAndDeletingAHatKeepHistoryPrivate()
    {
        CoreDatabase database;
        database.open(m_databasePath);
        UserHats::updateProfile(database, {{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learningEnabled"), true}}}});
        const QString writer = UserHats::createHat(database, {{QStringLiteral("name"), QStringLiteral("Creative writer")}}).value(QStringLiteral("id")).toString();
        const QString everyday = UserHats::defaultHatId(database);
        const QString chatId = newChat(database, {{QStringLiteral("hatId"), writer}});
        ChatRepository::insertMessage(database, chatId, QStringLiteral("user"), QStringLiteral("The lantern code is 4417."), QStringLiteral("complete"));
        const QString sibling = newChat(database, {{QStringLiteral("hatId"), writer}});
        QVERIFY(recalledChats(database, QStringLiteral("lantern"), sibling, writer).contains(chatId));
        const QString start = UserHats::now(database);
        QVERIFY(UserHats::learningEnabled(database, writer));

        UserHats::archiveHat(database, writer);
        QVERIFY(!UserHats::learningEnabled(database, writer));
        QCOMPARE(hatsOfMessages(database, chatId), QStringList{writer});
        QVERIFY(recalledChats(database, QStringLiteral("lantern"), sibling, writer).contains(chatId));
        QVERIFY(!recalledChats(database, QStringLiteral("lantern"), newChat(database), everyday).contains(chatId));

        UserHats::deleteHat(database, writer);
        QCOMPARE(hatsOfMessages(database, chatId), QStringList{QString()});
        QVERIFY(UserLearning::pending(database, chatId, writer).messages.isEmpty());
        QVERIFY(UserLearning::pending(database, chatId, everyday).messages.isEmpty());
        // A pass for the deleted Hat that was in flight keeps nothing.
        QVERIFY(UserHats::learningResetSince(database, writer, start));
        QVERIFY(!UserHats::learningEnabled(database, writer));
        for (const QString &hat : {everyday, QString()}) {
            QVERIFY(!recalledChats(database, QStringLiteral("lantern"), newChat(database), hat).contains(chatId));
        }
        // The conversation itself still has its words.
        QVERIFY(recalledChats(database, QStringLiteral("lantern"), chatId, everyday).contains(chatId));
    }

    // A profile that already ran version 34 upgrades in place: messages get
    // the Hat of the run that wrote them, or none; what was read stays read;
    // evidence loses its copied words.
    void aVersion34ProfileUpgradesWithoutGuessing()
    {
        const QDir source(QString::fromLatin1(CoreDatabase::migrationResourceDirectory));
        QTemporaryDir old;
        QVERIFY(old.isValid());
        for (const QString &name : source.entryList(QDir::Files)) {
            QVERIFY(QFile::copy(source.filePath(name), old.filePath(name)));
            QFile::setPermissions(old.filePath(name), QFile::ReadOwner | QFile::WriteOwner);
        }
        QFile manifestFile(old.filePath(QStringLiteral("migrations.json")));
        QVERIFY(manifestFile.open(QIODevice::ReadOnly));
        QJsonObject manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
        manifestFile.close();
        QJsonArray entries;
        for (const QJsonValue &entry : manifest.value(QStringLiteral("migrations")).toArray()) {
            if (entry.toObject().value(QStringLiteral("version")).toInt() <= 34) {
                entries.append(entry);
            }
        }
        manifest.insert(QStringLiteral("migrations"), entries);
        manifest.insert(QStringLiteral("latestVersion"), 34);
        QVERIFY(manifestFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
        manifestFile.write(QJsonDocument(manifest).toJson());
        manifestFile.close();
        QFile::remove(old.filePath(QStringLiteral("0035.sql")));

        const QString path = m_directory.filePath(newId() + QStringLiteral(".db"));
        CoreDatabase database;
        database.open(path);
        database.runMigrations(old.path());
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA user_version")).scalar().toInt(), 34);
        const QString everyday = database.prepare(QStringLiteral("SELECT id FROM user_hats WHERE is_default = 1")).scalar().toString();
        const QString chatId = newId();
        database.prepare(QStringLiteral("INSERT INTO chats (id, title, type, agent_id, hat_id, learned_through) VALUES (?, 'Old', 'standard', ?, ?, '2026-01-01T00:00:02.000Z')"))
            .bind(1, chatId).bind(2, AgentDefaults::defaultAgentId).bind(3, everyday).run();
        const auto message = [&](const QString &id, const QString &role, const QString &at) {
            database.prepare(QStringLiteral("INSERT INTO messages (id, chat_id, role, content, status, agent_id, created_at, updated_at) VALUES (?, ?, ?, 'old words', 'complete', ?, ?, ?)"))
                .bind(1, id).bind(2, chatId).bind(3, role).bind(4, AgentDefaults::defaultAgentId).bind(5, at).bind(6, at).run();
        };
        const QString read = newId(), answer = newId(), unread = newId(), orphan = newId();
        message(read, QStringLiteral("user"), QStringLiteral("2026-01-01T00:00:01.000Z"));
        message(answer, QStringLiteral("assistant"), QStringLiteral("2026-01-01T00:00:01.500Z"));
        message(unread, QStringLiteral("user"), QStringLiteral("2026-01-01T00:00:03.000Z"));
        const QString reply = newId();
        message(reply, QStringLiteral("assistant"), QStringLiteral("2026-01-01T00:00:03.500Z"));
        message(orphan, QStringLiteral("user"), QStringLiteral("2026-01-01T00:00:04.000Z"));
        database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, context_compiler_version, status, provider, model, hat_id) "
                                        "VALUES (?, ?, ?, ?, ?, 'recent-history', 1, 'completed', 'openai', 'gpt-5-mini', ?)"))
            .bind(1, newId()).bind(2, chatId).bind(3, AgentDefaults::defaultAgentId).bind(4, read).bind(5, answer).bind(6, everyday).run();
        database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, context_compiler_version, status, provider, model, hat_id) "
                                        "VALUES (?, ?, ?, ?, ?, 'recent-history', 1, 'completed', 'openai', 'gpt-5-mini', ?)"))
            .bind(1, newId()).bind(2, chatId).bind(3, AgentDefaults::defaultAgentId).bind(4, unread).bind(5, reply).bind(6, everyday).run();
        database.prepare(QStringLiteral("INSERT INTO user_observations (id, hat_id, category, content, evidence_json) VALUES (?, ?, 'feedback', 'Likes brevity.', ?)"))
            .bind(1, newId()).bind(2, everyday)
            .bind(3, QStringLiteral(R"([{"chatId":"%1","messageId":"%2","excerpt":"old words"}])").arg(chatId, read)).run();

        database.runMigrations();
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA user_version")).scalar().toInt(), CoreDatabase::latestBundledVersion());
        const auto hatOf = [&](const QString &id) { return database.prepare(QStringLiteral("SELECT COALESCE(hat_id, '') FROM messages WHERE id = ?")).bind(1, id).scalar().toString(); };
        QCOMPARE(hatOf(read), everyday);
        QCOMPARE(hatOf(answer), everyday);
        QCOMPARE(hatOf(unread), everyday);
        QCOMPARE(hatOf(orphan), QString()); // no run touched it: no owner is guessed
        const UserLearning::Pending pending = UserLearning::pending(database, chatId, everyday);
        QCOMPARE(pending.messages.size(), 1);
        QCOMPARE(pending.messages.first().toMap().value(QStringLiteral("id")).toString(), unread);
        QVERIFY(!database.prepare(QStringLiteral("SELECT evidence_json FROM user_observations")).scalar().toString().contains(QStringLiteral("excerpt")));
        // The Hat API still works on the upgraded profile.
        QCOMPARE(UserHats::updateHat(database, everyday, {{QStringLiteral("image"), QStringLiteral("a1.png")}}).value(QStringLiteral("image")).toString(), QStringLiteral("a1.png"));
    }
};

QTEST_GUILESS_MAIN(CoreUserIntelligenceTest)
#include "core_user_intelligence_test.moc"
