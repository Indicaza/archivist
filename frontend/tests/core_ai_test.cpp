#include <sqlite3.h>
#include "Core/Domains/AI/ai_run_repository.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/Capabilities/capability_registry.h"
#include "Core/Domains/Tutorials/lesson_composer.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"
#include "Core/Domains/AI/context_compilers.h"
#include "Core/Domains/AI/edit_file_system.h"
#include "Core/Domains/AI/edit_proposals.h"
#include "Core/Domains/AI/edit_transactions.h"
#include "Core/Domains/Retrieval/library_retrieval.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace CoreValues;
using ContextCompilers::SourceMessage;

class CoreAITest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_libraryId;
    QString m_chatId;
    QString m_root;
    QStringList m_events;

    void writeFile(const QString &relativePath, const QByteArray &content)
    {
        QFile file(QDir(m_root).filePath(relativePath));
        QDir().mkpath(QFileInfo(file.fileName()).absolutePath());
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QByteArray readFile(const QString &relativePath)
    {
        QFile file(QDir(m_root).filePath(relativePath));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    }

    AITools::Context toolContext(const QString &runId)
    {
        AITools::Context context;
        context.database = &m_database;
        context.runId = runId;
        context.chatId = m_chatId;
        context.libraryId = m_libraryId;
        context.emitEvent = [this](const QString &type, const QVariantMap &) { m_events.append(type); };
        // What the built-in agent may do when nobody changed its policy.
        context.grantedPermissions = AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList();
        return context;
    }

    QVariantMap tool(const QString &runId, const QString &toolId, const QVariantMap &input)
    {
        return AITools::execute(toolContext(runId), toolId, input);
    }

    QString toolErrorCode(const QString &runId, const QString &toolId, const QVariantMap &input)
    {
        try {
            tool(runId, toolId, input);
        } catch (const AITools::ToolError &error) {
            return error.code();
        }

        return {};
    }

    AIEditTransactions::EventSink sink()
    {
        return [this](const QString &, const QString &type, const QVariantMap &) { m_events.append(type); };
    }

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

    QString message(const QString &role, const QString &content, const QString &status = QStringLiteral("complete"))
    {
        return ChatRepository::createMessage(
                   m_database,
                   m_chatId,
                   {{QStringLiteral("role"), role}, {QStringLiteral("content"), content}, {QStringLiteral("status"), status}}
        )
            .value(QStringLiteral("id"))
            .toString();
    }

    QVariantMap newRun(const QString &assistantContent = QStringLiteral("…"), const QString &status = QStringLiteral("streaming"))
    {
        const QString userId = message(QStringLiteral("user"), QStringLiteral("Hello"));
        const QString assistantId = message(QStringLiteral("assistant"), assistantContent, status);
        return AIRunRepository::createRun(
            m_database,
            {
                {QStringLiteral("chatId"), m_chatId},
                {QStringLiteral("libraryId"), m_libraryId},
                {QStringLiteral("agentId"), AgentDefaults::defaultAgentId},
                {QStringLiteral("userMessageId"), userId},
                {QStringLiteral("assistantMessageId"), assistantId},
                {QStringLiteral("contextCompiler"), QVariantMap{{QStringLiteral("id"), QStringLiteral("recent-history")}, {QStringLiteral("version"), 1}}},
                {QStringLiteral("provider"), QStringLiteral("openai")},
                {QStringLiteral("model"), QStringLiteral("gpt-5-mini")},
            }
        );
    }

    static QList<SourceMessage> conversation(int count, int length)
    {
        QList<SourceMessage> messages;

        for (int index = 0; index < count; ++index) {
            messages.append({
                QStringLiteral("m%1").arg(index),
                index % 2 == 0 ? QStringLiteral("user") : QStringLiteral("assistant"),
                QString(length, QLatin1Char('a' + index % 26)),
                QStringLiteral("2026-01-01T00:00:%1.000Z").arg(index, 2, 10, QLatin1Char('0')),
            });
        }

        return messages;
    }

    static QVariantMap budget(int total, int reserve)
    {
        return {{QStringLiteral("totalTokens"), total}, {QStringLiteral("responseTokenReserve"), reserve}};
    }

    // Fails the `count`-th call named `syscall` (counting from 1).
    static void failAt(const QString &syscall, int count = 1)
    {
        auto seen = std::make_shared<int>(0);
        EditFileSystem::setFaultHookForTesting([syscall, count, seen](const QString &name, const QString &path) {
            if (name == syscall && ++*seen == count) {
                throw EditFileSystem::Error(EditFileSystem::Code::Io, name, path);
            }
        });
    }

    QStringList libraryEntries() const
    {
        return QDir(m_root).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
    }

    // One proposal touching three files: create beta.txt, patch alpha.txt,
    // rename gamma.txt to delta.txt.
    QString threeStepProposal()
    {
        writeFile(QStringLiteral("alpha.txt"), "original\n");
        writeFile(QStringLiteral("gamma.txt"), "gamma\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const QVariantMap created = tool(runId, QStringLiteral("create_file"), {{QStringLiteral("path"), QStringLiteral("beta.txt")}, {QStringLiteral("content"), QStringLiteral("new\n")}});
        tool(runId, QStringLiteral("patch_file"), {{QStringLiteral("path"), QStringLiteral("alpha.txt")}, {QStringLiteral("content"), QStringLiteral("changed\n")}});
        tool(runId, QStringLiteral("rename_file"), {{QStringLiteral("sourcePath"), QStringLiteral("gamma.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("delta.txt")}});
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});
        return created.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
    }

    void verifyUntouched()
    {
        QCOMPARE(libraryEntries(), (QStringList{QStringLiteral("alpha.txt"), QStringLiteral("gamma.txt")}));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("original\n"));
        QCOMPARE(readFile(QStringLiteral("gamma.txt")), QByteArray("gamma\n"));
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(newId());
        QDir().mkpath(m_root);
        const QString root = m_root;
        m_events.clear();
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        m_chatId = ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), m_libraryId}})
                       .value(QStringLiteral("id")).toString();
    }

    void cleanup()
    {
        EditFileSystem::setFaultHookForTesting({});
        m_database.close();
    }


    void runsTrackEventsAndPhases()
    {
        const QVariantMap run = newRun();
        const QString runId = run.value(QStringLiteral("id")).toString();
        QCOMPARE(run.value(QStringLiteral("status")).toString(), QStringLiteral("running"));
        QCOMPARE(run.value(QStringLiteral("phase")).toString(), QStringLiteral("run.started"));
        QCOMPARE(run.value(QStringLiteral("contextCompiler")).toMap().value(QStringLiteral("id")).toString(), QStringLiteral("recent-history"));
        QCOMPARE(AIRunRepository::activeRunByChat(m_database, m_chatId)->value(QStringLiteral("id")).toString(), runId);

        QCOMPARE(
            errorFrom([&]() { newRun(); }),
            QStringLiteral("This Chat already has an active AI Run.")
        );

        const QVariantMap first = AIRunRepository::appendEvent(m_database, runId, QStringLiteral("run.started"), {{QStringLiteral("chatId"), m_chatId}});
        QCOMPARE(first.value(QStringLiteral("sequence")).toInt(), 1);
        QCOMPARE(first.value(QStringLiteral("payload")).toMap().value(QStringLiteral("chatId")).toString(), m_chatId);
        AIRunRepository::appendEvent(m_database, runId, QStringLiteral("model.started"));
        AIRunRepository::appendEvent(m_database, runId, QStringLiteral("model.delta"), {{QStringLiteral("delta"), QStringLiteral("Hi")}});
        QCOMPARE(AIRunRepository::requireRun(m_database, runId).value(QStringLiteral("phase")).toString(), QStringLiteral("model.started"));
        QCOMPARE(AIRunRepository::events(m_database, runId).size(), 3);
        const QVariantList after = AIRunRepository::events(m_database, runId, 2);
        QCOMPARE(after.size(), 1);
        QCOMPARE(after.first().toMap().value(QStringLiteral("eventType")).toString(), QStringLiteral("model.delta"));

        const QVariantMap completed = AIRunRepository::completeRun(m_database, runId, QStringLiteral("Hi"), QVariant());
        QCOMPARE(completed.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QVERIFY(AIRunRepository::isTerminal(QStringLiteral("completed")));
        QVERIFY(!AIRunRepository::activeRunByChat(m_database, m_chatId));
        QCOMPARE(AIRunRepository::runsByChat(m_database, m_chatId).size(), 1);
        QCOMPARE(errorFrom([&]() { AIRunRepository::requireRun(m_database, newId()); }), QStringLiteral("AI Run not found."));
    }

    void appendEventJoinsAnOpenTransaction()
    {
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        m_database.transaction([&]() {
            AIRunRepository::appendEvent(m_database, runId, QStringLiteral("context.started"));
            return QVariant();
        });
        QCOMPARE(AIRunRepository::events(m_database, runId).size(), 1);
    }

    void recoversInterruptedRuns()
    {
        const QString runId = newRun(QStringLiteral("Saved text")).value(QStringLiteral("id")).toString();
        AIRunRepository::appendEvent(m_database, runId, QStringLiteral("model.delta"), {{QStringLiteral("delta"), QStringLiteral("Part ")}});
        AIRunRepository::appendEvent(m_database, runId, QStringLiteral("model.delta"), {{QStringLiteral("delta"), QStringLiteral("two")}});

        QCOMPARE(AIRunRepository::recoverInterruptedRuns(m_database), 1);
        const QVariantMap run = AIRunRepository::requireRun(m_database, runId);
        QCOMPARE(run.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QCOMPARE(run.value(QStringLiteral("errorCode")).toString(), QStringLiteral("process_interrupted"));
        QCOMPARE(run.value(QStringLiteral("finalResponse")).toString(), QStringLiteral("Part two"));
        const QVariantMap assistant = *ChatRepository::messageById(m_database, run.value(QStringLiteral("assistantMessageId")).toString());
        QCOMPARE(assistant.value(QStringLiteral("content")).toString(), QStringLiteral("Part two"));
        QCOMPARE(assistant.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QCOMPARE(AIRunRepository::events(m_database, runId).last().toMap().value(QStringLiteral("eventType")).toString(), QStringLiteral("run.failed"));
        QCOMPARE(AIRunRepository::recoverInterruptedRuns(m_database), 0);

        const QString completeId = newRun(QStringLiteral("Done"), QStringLiteral("complete")).value(QStringLiteral("id")).toString();
        QCOMPARE(AIRunRepository::recoverInterruptedRuns(m_database), 1);
        QCOMPARE(AIRunRepository::requireRun(m_database, completeId).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
    }

    void estimatesTokensAndDescribesCompilers()
    {
        QCOMPARE(ContextCompilers::estimateTokens({}), 0);
        QCOMPARE(ContextCompilers::estimateTokens(QStringLiteral("a")), 1);
        QCOMPARE(ContextCompilers::estimateTokens(QStringLiteral("abcde")), 2);
        QCOMPARE(ContextCompilers::descriptor(QStringLiteral("auto-balanced"), 2).value(QStringLiteral("name")).toString(), QStringLiteral("Auto Balanced"));
        QCOMPARE(
            errorFrom([&]() { (void)ContextCompilers::descriptor(QStringLiteral("nope"), 1); }),
            QStringLiteral("Context Compiler \"nope:v1\" is not registered.")
        );

        QVariantMap config = budget(8000, 1000);
        config.insert({
            {QStringLiteral("recentHistoryTokens"), 2000},
            {QStringLiteral("retrievalTokens"), 1000},
            {QStringLiteral("retrievalResultLimit"), 8},
            {QStringLiteral("minimumSearchTermLength"), 3},
            {QStringLiteral("searchScope"), QStringLiteral("current-chat")},
        });
        const QVariantMap parsed = ContextCompilers::parseConfig(QStringLiteral("auto-balanced"), 2, config);
        QCOMPARE(parsed.value(QStringLiteral("maxEvidenceItems")).toInt(), 6);
        QCOMPARE(parsed.value(QStringLiteral("minimumTermMatches")).toInt(), 1);
    }

    void recentHistoryKeepsNewestWithinBudget()
    {
        // 10 messages of 400 chars = 100 tokens each; 350 tokens available.
        const QList<SourceMessage> messages = conversation(10, 400);
        const auto compiled = ContextCompilers::compile(
            m_database, QStringLiteral("recent-history"), 1, m_chatId, QStringLiteral("m9"), messages, budget(1350, 1000), Memory::Reader{}
        );
        QCOMPARE(compiled.providerMessages.size(), 3);
        QCOMPARE(compiled.manifest.value(QStringLiteral("includedMessageIds")).toList(), (QVariantList{QStringLiteral("m7"), QStringLiteral("m8"), QStringLiteral("m9")}));
        QCOMPARE(compiled.manifest.value(QStringLiteral("omittedMessageCount")).toInt(), 7);
        QCOMPARE(compiled.manifest.value(QStringLiteral("estimatedInputTokens")).toInt(), 300);
        QVERIFY(compiled.warnings.isEmpty());

        const auto over = ContextCompilers::compile(
            m_database, QStringLiteral("recent-history"), 1, m_chatId, QStringLiteral("m9"), conversation(10, 4000), budget(1350, 1000), Memory::Reader{}
        );
        QCOMPARE(over.providerMessages.size(), 1);
        QCOMPARE(over.warnings.size(), 1);

        QVERIFY(!errorFrom([&]() {
            (void)ContextCompilers::compile(m_database, QStringLiteral("recent-history"), 1, m_chatId, QStringLiteral("missing"), messages, budget(1350, 1000), Memory::Reader{});
        }).isEmpty());
    }

    void otherCompilersStayWithinBudget()
    {
        const QList<SourceMessage> messages = conversation(12, 400);
        QVariantMap keyword = budget(1600, 1000);
        keyword.insert({
            {QStringLiteral("recentMessageFloor"), 2},
            {QStringLiteral("candidateLimit"), 50},
            {QStringLiteral("keywordWeight"), 70},
            {QStringLiteral("recencyWeight"), 30},
        });
        const QList<QPair<QString, QVariantMap>> cases{
            {QStringLiteral("contiguous-history"), budget(1600, 1000)},
            {QStringLiteral("turn-pairs"), budget(1600, 1000)},
            {QStringLiteral("keyword-recency"), keyword},
        };

        for (const auto &[id, config] : cases) {
            const auto compiled = ContextCompilers::compile(m_database, id, 1, m_chatId, QStringLiteral("m11"), messages, config, Memory::Reader{});
            QVERIFY2(!compiled.providerMessages.isEmpty(), qPrintable(id));
            QVERIFY2(compiled.manifest.value(QStringLiteral("estimatedInputTokens")).toInt() <= 600, qPrintable(id));
            QCOMPARE(compiled.manifest.value(QStringLiteral("includedMessageIds")).toList().last().toString(), QStringLiteral("m11"));
        }
    }

    // Audit finding 2: recall across conversations follows who a message
    // belongs to when it was written, not which Agent a chat is assigned to
    // now. Reassigning a chat or deleting an Agent doesn't hand its private
    // history to another Agent; the chat itself stays shared context.
    void reassigningOrDeletingAnAgentKeepsItsHistoryPrivate()
    {
        const auto say = [this](const QString &chat, const QString &text) {
            ChatRepository::createMessage(m_database, chat, {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), text}, {QStringLiteral("status"), QStringLiteral("complete")}});
        };
        // `as` is the Agent executing the request, which recall is scoped by.
        const auto chatsFound = [this](const QString &from, bool across, const QString &as) {
            QStringList chats;
            for (const QVariant &candidate : ContextCompilers::searchChatMessages(m_database, QStringLiteral("beacon"), 10, Memory::Reader{as, UserHats::activeHatId(m_database), m_libraryId, from}, across).value(QStringLiteral("candidates")).toList()) {
                chats.append(candidate.toMap().value(QStringLiteral("metadata")).toMap().value(QStringLiteral("chatId")).toString());
            }
            return chats;
        };
        const auto newChat = [this](const QString &agentId) {
            QVariantMap input{{QStringLiteral("libraryId"), m_libraryId}};
            if (!agentId.isEmpty()) {
                input.insert(QStringLiteral("agentId"), agentId);
            }
            return ChatRepository::createChat(m_database, input).value(QStringLiteral("id")).toString();
        };

        const QString companion = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Companion")}}).value(QStringLiteral("id")).toString();
        const QString departed = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Departed")}}).value(QStringLiteral("id")).toString();
        const QString companionChat = newChat(companion);
        const QString departedChat = newChat(departed);
        say(companionChat, QStringLiteral("The beacon code is 4417."));
        say(departedChat, QStringLiteral("My beacon diary, private."));

        // The companion's chat is reassigned to the built-in Agent, and the
        // departed Agent is deleted (its chat goes to the built-in Agent too).
        ChatRepository::updateChat(m_database, companionChat, {{QStringLiteral("agentId"), AgentDefaults::defaultAgentId}});
        QCOMPARE(AgentRepository::deleteAgent(m_database, departed), 1);
        QCOMPARE(ChatRepository::chatById(m_database, departedChat)->value(QStringLiteral("agentId")).toString(), AgentDefaults::defaultAgentId);

        // The built-in Agent's own chats recall neither.
        const QString defaultChat = newChat({});
        say(defaultChat, QStringLiteral("Where is the beacon?"));
        QCOMPARE(chatsFound(defaultChat, true, AgentDefaults::defaultAgentId), QStringList{defaultChat});
        // Inside a chat, what was said there is shared context.
        QVERIFY(chatsFound(companionChat, false, AgentDefaults::defaultAgentId).contains(companionChat));
        // The companion still recalls what it was told, in a new chat.
        const QString later = newChat(companion);
        QVERIFY(chatsFound(later, true, companion).contains(companionChat));
        QVERIFY(!chatsFound(later, true, companion).contains(departedChat));
        // Final audit, issue 2: recall follows the Agent executing the
        // request, not the chat's assignment. The built-in Agent answering
        // in the companion's new chat recalls its own, none of the companion's.
        QCOMPARE(chatsFound(later, true, AgentDefaults::defaultAgentId), QStringList{defaultChat});
        // Without an executing Agent, recall stays in the chat.
        QCOMPARE(chatsFound(later, true, QString()), QStringList{});
    }

    void searchesChatMessagesAndAddsEvidence()
    {
        message(QStringLiteral("user"), QStringLiteral("The lighthouse keeper paints the stairs blue."));
        message(QStringLiteral("assistant"), QStringLiteral("Noted, blue stairs."));

        const QVariantMap found = ContextCompilers::searchChatMessages(m_database, QStringLiteral("lighthouse"), 5, Memory::Reader{{}, {}, {}, m_chatId}, false);
        QCOMPARE(found.value(QStringLiteral("candidates")).toList().size(), 1);
        // Finding 7: without a chat there is no identity to scope recall by,
        // so nothing is recalled.
        QVERIFY(ContextCompilers::searchChatMessages(m_database, QStringLiteral("lighthouse"), 5, Memory::Reader{}, false).value(QStringLiteral("candidates")).toList().isEmpty());

        // Beyond the current chat, recall reaches only the chats of the Agent
        // answering in it: another Agent's conversation stays its own.
        const QString sameAgentChat = ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();
        ChatRepository::createMessage(m_database, sameAgentChat, {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("The lighthouse has a red door.")}, {QStringLiteral("status"), QStringLiteral("complete")}});
        const QString companion = AgentRepository::createAgent(m_database, {{QStringLiteral("name"), QStringLiteral("Companion")}}).value(QStringLiteral("id")).toString();
        const QString otherAgentChat = ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), m_libraryId}, {QStringLiteral("agentId"), companion}}).value(QStringLiteral("id")).toString();
        QCOMPARE(ChatRepository::chatById(m_database, otherAgentChat)->value(QStringLiteral("agentId")).toString(), companion);
        ChatRepository::createMessage(m_database, otherAgentChat, {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("My lighthouse secret is private.")}, {QStringLiteral("status"), QStringLiteral("complete")}});
        QCOMPARE(ContextCompilers::searchChatMessages(m_database, QStringLiteral("lighthouse"), 5, Memory::Reader{{}, {}, {}, m_chatId}, false).value(QStringLiteral("candidates")).toList().size(), 1);
        const QVariantList across = ContextCompilers::searchChatMessages(m_database, QStringLiteral("lighthouse"), 5, Memory::Reader{AgentDefaults::defaultAgentId, UserHats::activeHatId(m_database), m_libraryId, m_chatId}, true).value(QStringLiteral("candidates")).toList();
        QStringList chats;
        for (const QVariant &candidate : across) {
            chats.append(candidate.toMap().value(QStringLiteral("metadata")).toMap().value(QStringLiteral("chatId")).toString());
        }
        QCOMPARE(across.size(), 2);
        QVERIFY(chats.contains(sameAgentChat));
        QVERIFY(!chats.contains(otherAgentChat));
        QCOMPARE(
            ContextCompilers::searchChatMessages(m_database, QStringLiteral("   "), 5, Memory::Reader{{}, {}, {}, m_chatId}, false).value(QStringLiteral("warnings")).toList(),
            (QVariantList{QStringLiteral("The query did not contain any searchable terms.")})
        );

        QList<SourceMessage> messages = conversation(8, 400);
        messages.prepend({newId(), QStringLiteral("user"), QStringLiteral("The lighthouse keeper paints the stairs blue."), QStringLiteral("2025-12-31T00:00:00.000Z")});
        messages.append({QStringLiteral("current"), QStringLiteral("user"), QStringLiteral("What colour did the lighthouse keeper paint?"), QStringLiteral("2099-01-01T00:00:00.000Z")});
        QVariantMap config = budget(8000, 1000);
        config.insert({
            {QStringLiteral("recentHistoryTokens"), 300},
            {QStringLiteral("retrievalTokens"), 1000},
            {QStringLiteral("retrievalResultLimit"), 8},
            {QStringLiteral("minimumSearchTermLength"), 3},
            {QStringLiteral("searchScope"), QStringLiteral("all-chats")},
        });

        for (int version : {1, 2}) {
            const QVariantMap parsed = ContextCompilers::parseConfig(QStringLiteral("auto-balanced"), version, config);
            const auto compiled = ContextCompilers::compile(m_database, QStringLiteral("auto-balanced"), version, m_chatId, QStringLiteral("current"), messages, parsed, Memory::Reader{});
            QString all;

            for (const auto &provider : compiled.providerMessages) {
                all += provider.content;
            }

            // v1 orders retrieved rows by their real created_at, so the current message must be newest.
            QVERIFY2(all.contains(QStringLiteral("stairs blue")), qPrintable(QString::number(version)));
            QCOMPARE(compiled.providerMessages.last().content, QStringLiteral("What colour did the lighthouse keeper paint?"));
        }
    }

    // A structure review can see the Library's shape in one call: depth 2-4
    // lists nested folders as a tree (each folder's contents after it,
    // folders first). Depth 1 stays the immediate listing.
    void listDirectoryShowsATreeToTheDepthAsked()
    {
        writeFile(QStringLiteral("README.md"), "top\n");
        writeFile(QStringLiteral("alpha/plan.md"), "v2\n");
        writeFile(QStringLiteral("alpha/old/plan.md"), "v1\n");
        writeFile(QStringLiteral("beta/notes.md"), "b\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const auto paths = [&](int depth) {
            const QVariantMap listed = tool(runId, QStringLiteral("list_directory"),
                {{QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 50}, {QStringLiteral("depth"), depth}});
            QStringList result;
            for (const QVariant &entry : listed.value(QStringLiteral("output")).toMap().value(QStringLiteral("entries")).toList()) {
                const QVariantMap map = entry.toMap();
                result.append(map.value(QStringLiteral("relativePath")).toString() + (map.value(QStringLiteral("type")).toString() == QStringLiteral("directory") ? QStringLiteral("/") : QString()));
            }
            return result;
        };
        QCOMPARE(paths(1), (QStringList{QStringLiteral("alpha/"), QStringLiteral("beta/"), QStringLiteral("README.md")}));
        QCOMPARE(paths(2), (QStringList{
            QStringLiteral("alpha/"), QStringLiteral("alpha/old/"), QStringLiteral("alpha/plan.md"),
            QStringLiteral("beta/"), QStringLiteral("beta/notes.md"), QStringLiteral("README.md")}));
        QVERIFY(paths(3).contains(QStringLiteral("alpha/old/plan.md")));
        QCOMPARE(toolErrorCode(runId, QStringLiteral("list_directory"),
            {{QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 10}, {QStringLiteral("depth"), 9}}), QStringLiteral("invalid_input"));
    }

    void toolsRecordExecutionsAndEvents()
    {
        writeFile(QStringLiteral("alpha.txt"), "line one\nline two\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();

        const QVariantMap listed = tool(runId, QStringLiteral("list_directory"), {{QStringLiteral("path"), QString()}, {QStringLiteral("limit"), 20}});
        QCOMPARE(listed.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(m_events, (QStringList{QStringLiteral("tool.requested"), QStringLiteral("tool.started"), QStringLiteral("tool.completed")}));

        const QVariantMap found = tool(runId, QStringLiteral("search_filenames"), {{QStringLiteral("query"), QStringLiteral("alpha")}, {QStringLiteral("limit"), 5}});
        QVERIFY(JsonValues::toJsonString(found.value(QStringLiteral("output"))).contains(QStringLiteral("alpha.txt")));

        QCOMPARE(toolErrorCode(runId, QStringLiteral("list_directory"), {{QStringLiteral("limit"), 0}}), QStringLiteral("invalid_input"));
        QCOMPARE(m_events.last(), QStringLiteral("tool.failed"));
        QCOMPARE(toolErrorCode(runId, QStringLiteral("delete_everything"), {}), QStringLiteral("tool_not_found"));
        QCOMPARE(AITools::executionsByRun(m_database, runId).size(), 3);

        QVERIFY(AITools::providerTools({}).size() == 6);
        AITools::Availability withEdits;
        withEdits.mutationProposals = true;
        QCOMPARE(AITools::providerTools(withEdits).size(), 12);
    }

    // The executor asks the agent's own permissions (the ones the agent
    // editor shows), never a level only the code knows about.
    void toolsNeedTheAgentPermissionsTheEditorShows()
    {
        writeFile(QStringLiteral("alpha.txt"), "line one\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const QStringList visible = AgentPolicy::permissionIds();

        // Every tool needs one visible permission, or none.
        for (const QString &id : AITools::toolIds()) {
            if (id == QStringLiteral("zz_unmapped_change")) {
                continue; // aToolWithNoVisiblePermissionIsRefused's deliberate stray
            }
            const auto needed = AITools::requiredAgentPermission(id);
            QVERIFY2(needed.has_value(), qPrintable(id));
            QVERIFY2(needed->isEmpty() || visible.contains(*needed), qPrintable(id + QStringLiteral(" needs ") + *needed));
        }
        QCOMPARE(*AITools::requiredAgentPermission(QStringLiteral("read_file")), AgentPolicy::libraryRead);
        QCOMPARE(*AITools::requiredAgentPermission(QStringLiteral("patch_file")), AgentPolicy::libraryProposeEdits);
        QCOMPARE(*AITools::requiredAgentPermission(QStringLiteral("workspace_view")), AgentPolicy::workspaceArrange);
        QCOMPARE(*AITools::requiredAgentPermission(QStringLiteral("help_lessons")), QString());
        QVERIFY(visible.contains(AgentPolicy::studioEdit));

        // Read-only agent: reads run, an edit proposal is refused by name.
        AITools::Context context = toolContext(runId);
        context.grantedPermissions = {AgentPolicy::libraryRead};
        QCOMPARE(AITools::execute(context, QStringLiteral("read_file"), QVariantMap{{QStringLiteral("fileId"), QStringLiteral("alpha.txt")}})
                     .value(QStringLiteral("status")).toString(),
                 QStringLiteral("completed"));
        try {
            AITools::execute(context, QStringLiteral("create_file"), QVariantMap{{QStringLiteral("path"), QStringLiteral("new.txt")}, {QStringLiteral("content"), QStringLiteral("x")}});
            QFAIL("create_file ran without library.propose_edits");
        } catch (const AITools::ToolError &error) {
            QCOMPARE(error.code(), QStringLiteral("permission_denied"));
            QVERIFY2(error.message().contains(QStringLiteral("\"Propose edits\" permission (library.propose_edits)")), qPrintable(error.message()));
            QVERIFY2(error.message().contains(QStringLiteral("agent editor")), qPrintable(error.message()));
            QCOMPARE(error.details().value(QStringLiteral("requiredPermission")).toString(), AgentPolicy::libraryProposeEdits);
        }
        QVERIFY(!QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("new.txt"))));

        // No permissions at all: even reads are refused, help still runs.
        context.grantedPermissions = {};
        try {
            AITools::execute(context, QStringLiteral("read_file"), QVariantMap{{QStringLiteral("fileId"), QStringLiteral("alpha.txt")}});
            QFAIL("read_file ran without library.read");
        } catch (const AITools::ToolError &error) {
            QCOMPARE(error.code(), QStringLiteral("permission_denied"));
        }

        // Offering follows the same rule.
        AITools::Availability everything;
        everything.mutationProposals = true;
        everything.workspace = true;
        const QVariantList all = AITools::providerTools(everything);
        const QVariantList readOnly = AITools::permittedTools(all, {AgentPolicy::libraryRead});
        QCOMPARE(readOnly.size(), 6);
        QCOMPARE(AITools::missingPermissions(all, {AgentPolicy::libraryRead}),
                 (QStringList{AgentPolicy::libraryProposeEdits, AgentPolicy::workspaceArrange}));
        QCOMPARE(AITools::permittedTools(all, AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList()).size(), all.size());
    }

    // A tool family whose mode no visible permission covers (the Studio's
    // tools hit this) is refused with a reason, never silently allowed.
    void aToolWithNoVisiblePermissionIsRefused()
    {
        AITools::registerToolFamily([]() {
            AITools::Definition hidden;
            hidden.id = QStringLiteral("zz_unmapped_change");
            hidden.name = QStringLiteral("Unmapped change");
            hidden.description = QStringLiteral("A tool no permission covers.");
            hidden.permission = AITools::safeLocalMutationPermission;
            hidden.executionMode = QStringLiteral("unmapped");
            hidden.schema = {{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), QVariantMap()},
                             {QStringLiteral("required"), QVariantList()}, {QStringLiteral("additionalProperties"), false}};
            hidden.parse = [](const QVariant &input) { return input.toMap(); };
            hidden.run = [](const QVariantMap &, AITools::Context &) { return QVariantMap{{QStringLiteral("ran"), true}}; };
            return QList<AITools::Definition>{hidden};
        });
        QVERIFY(!AITools::requiredAgentPermission(QStringLiteral("zz_unmapped_change")).has_value());

        const QString runId = newRun().value(QStringLiteral("id")).toString();
        AITools::Context context = toolContext(runId);
        context.grantedPermissions = AgentPolicy::permissionIds();
        try {
            AITools::execute(context, QStringLiteral("zz_unmapped_change"), QVariantMap());
            QFAIL("a tool with no visible permission ran");
        } catch (const AITools::ToolError &error) {
            QCOMPARE(error.code(), QStringLiteral("permission_denied"));
            QVERIFY2(error.message().contains(QStringLiteral("isn't tied to any agent permission")), qPrintable(error.message()));
        }
        QCOMPARE(AITools::permittedTools({QVariantMap{{QStringLiteral("name"), QStringLiteral("zz_unmapped_change")}}}, AgentPolicy::permissionIds()).size(), 0);
    }

    // help_lessons answers "how do I ..." from Archivist's own lessons, with
    // a link that opens the guide. Offered only when asked for, and it needs
    // no Library.
    void helpLessonsAnswerFromRealLessons()
    {
        AITools::Availability plain;
        AITools::Availability help;
        help.discovery = false;
        help.fullFileRead = false;
        help.verification = false;
        help.help = true;
        const QVariantList offered = AITools::providerTools(help);
        QStringList offeredNames;
        for (const QVariant &definition : offered) {
            offeredNames.append(definition.toMap().value(QStringLiteral("name")).toString());
        }
        QCOMPARE(offeredNames, (QStringList{QStringLiteral("help_capabilities"), QStringLiteral("help_compose"),
                                            QStringLiteral("help_lessons"), QStringLiteral("help_session")}));
        for (const QVariant &definition : AITools::providerTools(plain)) {
            QVERIFY(!definition.toMap().value(QStringLiteral("name")).toString().startsWith(QStringLiteral("help_")));
        }

        const QString runId = newRun().value(QStringLiteral("id")).toString();
        AITools::Context context = toolContext(runId);
        context.libraryId.clear();
        const QVariantMap found = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("question"), QStringLiteral("How do I get a terminal next to my notes?")}}
        );
        QCOMPARE(found.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        const QVariantList lessons = found.value(QStringLiteral("output")).toMap().value(QStringLiteral("lessons")).toList();
        QVERIFY(!lessons.isEmpty());
        const QVariantMap first = lessons.first().toMap();
        QCOMPARE(first.value(QStringLiteral("id")).toString(), QStringLiteral("sidebar-terminal"));
        QCOMPARE(first.value(QStringLiteral("guideLink")).toString(), QStringLiteral("archivist://lesson/sidebar-terminal"));
        QVERIFY(!first.value(QStringLiteral("steps")).toList().isEmpty());
        QVERIFY(lessons.size() <= 3);

        const QVariantMap keyed = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("question"), QStringLiteral("where do I change my API keys")}}
        );
        const QVariantList keyLessons = keyed.value(QStringLiteral("output")).toMap().value(QStringLiteral("lessons")).toList();
        QVERIFY(!keyLessons.isEmpty());
        QVERIFY(keyLessons.first().toMap().value(QStringLiteral("id")).toString().contains(QStringLiteral("key"))
                || keyLessons.first().toMap().value(QStringLiteral("id")).toString() == QStringLiteral("connect-ai"));

        // Nothing matches: no lessons, and a note telling the model not to guess.
        const QVariantMap none = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("question"), QStringLiteral("bake sourdough bread")}}
        );
        const QVariantMap noneOutput = none.value(QStringLiteral("output")).toMap();
        QVERIFY(noneOutput.value(QStringLiteral("lessons")).toList().isEmpty());
        QVERIFY(noneOutput.value(QStringLiteral("note")).toString().contains(QStringLiteral("No lesson")));
        QCOMPARE(noneOutput.value(QStringLiteral("status")).toString(), QStringLiteral("no_match"));
        QCOMPARE(found.value(QStringLiteral("output")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("found"));

        // The self-audit's question: three unrelated lessons used to come
        // back. Now an honest no_match, with what the tool can't do yet.
        const QVariantMap custom = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("action"), QStringLiteral("search")},
                        {QStringLiteral("question"), QStringLiteral("Can I create a custom interactive tutorial and save it for reuse?")},
                        {QStringLiteral("lessonId"), QString()}}
        ).value(QStringLiteral("output")).toMap();
        QCOMPARE(custom.value(QStringLiteral("status")).toString(), QStringLiteral("no_match"));
        QVERIFY(custom.value(QStringLiteral("lessons")).toList().isEmpty());
        QVERIFY(custom.value(QStringLiteral("capabilities")).toMap().contains(QStringLiteral("canComposeLesson")));

        // list: the whole catalog, without steps.
        const QVariantMap listed = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("action"), QStringLiteral("list")}, {QStringLiteral("question"), QString()}, {QStringLiteral("lessonId"), QString()}}
        ).value(QStringLiteral("output")).toMap();
        QCOMPARE(listed.value(QStringLiteral("status")).toString(), QStringLiteral("listed"));
        QCOMPARE(listed.value(QStringLiteral("lessons")).toList().size(), Tutorials::builtIn().lessons.size());
        const QVariantMap listedFirst = listed.value(QStringLiteral("lessons")).toList().first().toMap();
        QVERIFY(!listedFirst.contains(QStringLiteral("steps")));
        QVERIFY(listedFirst.value(QStringLiteral("stepCount")).toInt() > 0);
        QVERIFY(listedFirst.value(QStringLiteral("modes")).toMap().value(QStringLiteral("guide")).toBool());

        // get: one lesson's steps by id; a made-up id is not_found.
        const QVariantMap got = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("action"), QStringLiteral("get")}, {QStringLiteral("question"), QString()}, {QStringLiteral("lessonId"), QStringLiteral("sidebar-terminal")}}
        ).value(QStringLiteral("output")).toMap();
        QCOMPARE(got.value(QStringLiteral("status")).toString(), QStringLiteral("found"));
        const QVariantMap gotLesson = got.value(QStringLiteral("lessons")).toList().first().toMap();
        QVERIFY(gotLesson.value(QStringLiteral("modes")).toMap().value(QStringLiteral("watch")).toBool());
        QCOMPARE(gotLesson.value(QStringLiteral("watchLink")).toString(), QStringLiteral("archivist://lesson/sidebar-terminal/watch"));
        const QVariantMap missing = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("action"), QStringLiteral("get")}, {QStringLiteral("question"), QString()}, {QStringLiteral("lessonId"), QStringLiteral("made-up")}}
        ).value(QStringLiteral("output")).toMap();
        QCOMPARE(missing.value(QStringLiteral("status")).toString(), QStringLiteral("not_found"));
        QCOMPARE(toolErrorCode(runId, QStringLiteral("help_lessons"),
                               {{QStringLiteral("action"), QStringLiteral("get")}, {QStringLiteral("question"), QString()}, {QStringLiteral("lessonId"), QString()}}),
                 QStringLiteral("invalid_input"));

        QCOMPARE(toolErrorCode(runId, QStringLiteral("help_lessons"), {{QStringLiteral("question"), QString()}}), QStringLiteral("invalid_input"));
    }

    // help_capabilities: what the app can do, and whether it can right now
    // by the state the app last reported. Without a report it claims nothing.
    void helpCapabilitiesReportsWhatCanHappenNow()
    {
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        AITools::Context context = toolContext(runId);
        context.libraryId.clear();
        const auto ask = [&](const QString &question) {
            return AITools::execute(context, QStringLiteral("help_capabilities"), QVariantMap{{QStringLiteral("question"), question}})
                .value(QStringLiteral("output")).toMap();
        };
        const auto findAction = [](const QVariantMap &output, const QString &id) {
            for (const QVariant &capability : output.value(QStringLiteral("capabilities")).toList()) {
                for (const QVariant &action : capability.toMap().value(QStringLiteral("actions")).toList()) {
                    if (action.toMap().value(QStringLiteral("id")).toString() == id) {
                        return action.toMap();
                    }
                }
            }
            return QVariantMap{};
        };

        Capabilities::LiveState::clear();
        const QVariantMap unknown = ask(QStringLiteral("terminal"));
        QCOMPARE(unknown.value(QStringLiteral("status")).toString(), QStringLiteral("found"));
        QVERIFY(!unknown.value(QStringLiteral("liveStateKnown")).toBool());
        QVERIFY(!findAction(unknown, QStringLiteral("workspace.terminal.open")).contains(QStringLiteral("availableNow")));

        Capabilities::LiveState::report({{QStringLiteral("workspace-active"), true}, {QStringLiteral("folder-open"), false}});
        const QVariantMap terminal = findAction(ask(QStringLiteral("open a terminal")), QStringLiteral("workspace.terminal.open"));
        QVERIFY(!terminal.value(QStringLiteral("availableNow")).toBool());
        const QVariantList unmet = terminal.value(QStringLiteral("unmet")).toList();
        QCOMPARE(unmet.size(), 1);
        QCOMPARE(unmet.first().toMap().value(QStringLiteral("state")).toString(), QStringLiteral("folder-open"));
        QCOMPARE(unmet.first().toMap().value(QStringLiteral("reason")).toString(), QStringLiteral("No project folder is open."));
        QVERIFY(!terminal.value(QStringLiteral("alreadyDone")).toBool());
        QCOMPARE(terminal.value(QStringLiteral("permission")).toString(), QStringLiteral("arrange"));

        QCOMPARE(ask(QStringLiteral("bake sourdough")).value(QStringLiteral("status")).toString(), QStringLiteral("no_match"));
        QVERIFY(ask(QString()).value(QStringLiteral("capabilities")).toList().size() >= 6);
        Capabilities::LiveState::clear();
    }

    // help_compose: the self-audit's "code review workspace" lesson, built
    // only from registered actions and validated before it exists.
    void helpComposeBuildsOnlyValidatedLessons()
    {
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        AITools::Context context = toolContext(runId);
        context.libraryId.clear();
        const auto step = [](const QString &action, const QString &title = {}) {
            return QVariantMap{{QStringLiteral("action"), action}, {QStringLiteral("arguments"), QVariantList{}},
                               {QStringLiteral("title"), title}, {QStringLiteral("explanation"), QString()}};
        };
        const auto compose = [&](const QVariantList &steps) {
            return AITools::execute(context, QStringLiteral("help_compose"),
                                    QVariantMap{{QStringLiteral("title"), QStringLiteral("Build a code review workspace")},
                                                {QStringLiteral("summary"), QString()},
                                                {QStringLiteral("steps"), steps}})
                .value(QStringLiteral("output")).toMap();
        };

        // An invented action: refused, with real alternatives, and nothing made.
        const QVariantMap refused = compose({step(QStringLiteral("workspace.split_bottom")), step(QStringLiteral("workspace.terminal.open"))});
        QCOMPARE(refused.value(QStringLiteral("status")).toString(), QStringLiteral("validation_failed"));
        const QVariantMap error = refused.value(QStringLiteral("errors")).toList().first().toMap();
        QCOMPARE(error.value(QStringLiteral("step")).toInt(), 1);
        QVERIFY(error.value(QStringLiteral("alternatives")).toStringList().contains(QStringLiteral("workspace.panels.split")));
        QVERIFY(!refused.contains(QStringLiteral("guideLink")));

        // The live app: workspace showing, folder open, one panel.
        Capabilities::LiveState::report({{QStringLiteral("workspace-active"), true}, {QStringLiteral("folder-open"), true}});
        const QVariantMap made = compose({step(QStringLiteral("workspace.panels.split"), QStringLiteral("Make room")),
                                          step(QStringLiteral("workspace.terminal.open"))});
        QCOMPARE(made.value(QStringLiteral("status")).toString(), QStringLiteral("created"));
        QCOMPARE(made.value(QStringLiteral("stepCount")).toInt(), 2);
        QVERIFY(made.value(QStringLiteral("addedSteps")).toList().isEmpty());
        QCOMPARE(made.value(QStringLiteral("persistence")).toString(), QStringLiteral("temporary"));
        const QString lessonId = made.value(QStringLiteral("lessonId")).toString();
        QCOMPARE(made.value(QStringLiteral("guideLink")).toString(), Tutorials::lessonLink(lessonId));
        QCOMPARE(made.value(QStringLiteral("doLink")).toString(), Tutorials::doLink(lessonId));

        // help_lessons get finds it by id, like a built-in lesson.
        const QVariantMap got = AITools::execute(
            context, QStringLiteral("help_lessons"),
            QVariantMap{{QStringLiteral("action"), QStringLiteral("get")}, {QStringLiteral("question"), QString()},
                        {QStringLiteral("lessonId"), lessonId}, {QStringLiteral("level"), QStringLiteral("experienced")}}
        ).value(QStringLiteral("output")).toMap();
        QCOMPARE(got.value(QStringLiteral("status")).toString(), QStringLiteral("found"));
        const QVariantMap first = got.value(QStringLiteral("lessons")).toList().first().toMap().value(QStringLiteral("steps")).toList().first().toMap();
        // Experienced: the title and the quick way, not the full instruction.
        QVERIFY(first.contains(QStringLiteral("otherWay")));
        QVERIFY(!first.contains(QStringLiteral("instruction")));

        // help_session: idle until a lesson runs.
        Tutorials::Session::clear();
        const QVariantMap session = AITools::execute(context, QStringLiteral("help_session"), QVariantMap{})
                                        .value(QStringLiteral("output")).toMap();
        QCOMPARE(session.value(QStringLiteral("status")).toString(), QStringLiteral("idle"));
        Capabilities::LiveState::clear();
        Tutorials::Composed::clear();
    }

    void workspaceToolsTalkInPlainTerms()
    {
        // Offered with the workspace; library-only runs don't see them.
        AITools::Availability plain;
        AITools::Availability workspace;
        workspace.workspace = true;
        QCOMPARE(AITools::providerTools(workspace).size() - AITools::providerTools(plain).size(), 8);
        for (const QVariant &definition : AITools::providerTools(plain)) {
            QVERIFY(!AITools::isWorkspaceTool(definition.toMap().value(QStringLiteral("name")).toString()));
        }

        writeFile(QStringLiteral("notes.md"), "# Notes\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();

        QList<QVariantMap> requests;
        QVariantMap answer{{QStringLiteral("ok"), true}, {QStringLiteral("status"), QStringLiteral("applied")}};
        AITools::Context context = toolContext(runId);
        context.workspaceExplicit = true;
        context.workspace = [&requests, &answer](const QVariantMap &request) {
            requests.append(request);
            return answer;
        };

        // A path becomes the file itself, in the conversation's Library.
        const QVariantMap shown = AITools::execute(
            context,
            QStringLiteral("workspace_show"),
            QVariantMap{
                {QStringLiteral("items"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("file")}, {QStringLiteral("reference"), QStringLiteral("notes.md")}, {QStringLiteral("library"), QString()}}}},
                {QStringLiteral("where"), QStringLiteral("beside our conversation")},
                {QStringLiteral("purpose"), QString()},
                {QStringLiteral("focus"), false},
            }
        );
        QCOMPARE(shown.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(requests.size(), 1);
        const QVariantMap request = requests.first();
        QCOMPARE(request.value(QStringLiteral("action")).toString(), QStringLiteral("show"));
        QCOMPARE(request.value(QStringLiteral("chatId")).toString(), m_chatId);
        QVERIFY(request.value(QStringLiteral("explicit")).toBool());
        const QVariantMap item = request.value(QStringLiteral("items")).toList().first().toMap();
        QCOMPARE(item.value(QStringLiteral("libraryId")).toString(), m_libraryId);
        QCOMPARE(item.value(QStringLiteral("file")).toMap().value(QStringLiteral("relativePath")).toString(), QStringLiteral("notes.md"));

        // An unknown file travels with its verdict: the workspace may have
        // it open from elsewhere, and reports it missing otherwise.
        AITools::execute(context, QStringLiteral("workspace_show"),
            QVariantMap{
                {QStringLiteral("items"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("file")}, {QStringLiteral("reference"), QStringLiteral("missing.md")}, {QStringLiteral("library"), QString()}}}},
                {QStringLiteral("where"), QString()},
                {QStringLiteral("purpose"), QString()},
                {QStringLiteral("focus"), false},
            });
        QCOMPARE(requests.size(), 2);
        QCOMPARE(requests.last().value(QStringLiteral("items")).toList().first().toMap().value(QStringLiteral("lookup")).toString(), QStringLiteral("not_found"));
        requests.removeLast();

        // A file named by its name alone is found by path.
        AITools::execute(context, QStringLiteral("workspace_show"),
            QVariantMap{
                {QStringLiteral("items"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("file")}, {QStringLiteral("reference"), QStringLiteral("NOTES.MD")}, {QStringLiteral("library"), QString()}}}},
                {QStringLiteral("where"), QString()},
                {QStringLiteral("purpose"), QString()},
                {QStringLiteral("focus"), false},
            });
        QCOMPARE(requests.last().value(QStringLiteral("items")).toList().first().toMap().value(QStringLiteral("lookup")).toString(), QStringLiteral("found"));
        requests.removeLast();
        QCOMPARE(requests.size(), 1);

        // A locked panel is a refusal the model must respect.
        answer = {{QStringLiteral("ok"), false}, {QStringLiteral("code"), QStringLiteral("LAYOUT_LOCKED")}, {QStringLiteral("error"), QStringLiteral("“Editor” is locked in place.")}};
        QString code;
        try {
            AITools::execute(context, QStringLiteral("workspace_arrange"),
                QVariantMap{
                    {QStringLiteral("steps"), QVariantList{QVariantMap{
                        {QStringLiteral("action"), QStringLiteral("resize")},
                        {QStringLiteral("area"), QStringLiteral("the code")},
                        {QStringLiteral("change"), QStringLiteral("larger")},
                        {QStringLiteral("to"), QString()},
                        {QStringLiteral("name"), QString()},
                    }}},
                    {QStringLiteral("save_as"), QString()},
                });
        } catch (const AITools::ToolError &error) {
            code = error.code();
        }
        QCOMPARE(code, QStringLiteral("permission_denied"));
        QCOMPARE(requests.last().value(QStringLiteral("target")).toString(), QStringLiteral("the code"));

        // Several steps and a save go to the workspace as one request.
        answer = {{QStringLiteral("ok"), true}, {QStringLiteral("status"), QStringLiteral("applied")}};
        const auto step = [](const QString &action, const QString &area, const QString &change, const QString &to, const QString &name) {
            return QVariantMap{{QStringLiteral("action"), action}, {QStringLiteral("area"), area}, {QStringLiteral("change"), change}, {QStringLiteral("to"), to}, {QStringLiteral("name"), name}};
        };
        AITools::execute(context, QStringLiteral("workspace_arrange"),
            QVariantMap{
                {QStringLiteral("steps"), QVariantList{
                    step(QStringLiteral("add"), QString(), QString(), QStringLiteral("right"), QStringLiteral("Docs")),
                    step(QStringLiteral("resize"), QStringLiteral("Docs"), QStringLiteral("0.3"), QString(), QString()),
                }},
                {QStringLiteral("save_as"), QStringLiteral("Review")},
            });
        QCOMPARE(requests.last().value(QStringLiteral("action")).toString(), QStringLiteral("steps"));
        QCOMPARE(requests.last().value(QStringLiteral("steps")).toList().size(), 2);
        QCOMPARE(requests.last().value(QStringLiteral("steps")).toList().last().toMap().value(QStringLiteral("target")).toString(), QStringLiteral("Docs"));
        QCOMPARE(requests.last().value(QStringLiteral("saveAs")).toString(), QStringLiteral("Review"));

        // A whole arrangement in one call: found files go in, missing ones are reported.
        const auto composeItem = [](const QString &kind, const QString &reference) {
            return QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("reference"), reference}, {QStringLiteral("library"), QString()}};
        };
        AITools::execute(context, QStringLiteral("workspace_compose"),
            QVariantMap{
                {QStringLiteral("template"), QStringLiteral("focus_references")},
                {QStringLiteral("arrangement"), QStringLiteral("auto")},
                {QStringLiteral("slots"), QVariantList{
                    QVariantMap{{QStringLiteral("name"), QStringLiteral("Focus")}, {QStringLiteral("holds"), QVariantList{}}, {QStringLiteral("weight"), 0},
                                {QStringLiteral("items"), QVariantList{composeItem(QStringLiteral("file"), QStringLiteral("notes.md"))}}},
                    QVariantMap{{QStringLiteral("name"), QStringLiteral("References")}, {QStringLiteral("holds"), QVariantList{QStringLiteral("docs")}}, {QStringLiteral("weight"), 1},
                                {QStringLiteral("items"), QVariantList{composeItem(QStringLiteral("file"), QStringLiteral("missing.md"))}}},
                }},
                {QStringLiteral("focus"), QString()},
                {QStringLiteral("save_as"), QString()},
            });
        QCOMPARE(requests.last().value(QStringLiteral("action")).toString(), QStringLiteral("compose"));
        QCOMPARE(requests.last().value(QStringLiteral("template")).toString(), QStringLiteral("focus_references"));
        QVERIFY(requests.last().value(QStringLiteral("strategy")).toString().isEmpty());
        const QVariantList composedSlots = requests.last().value(QStringLiteral("slots")).toList();
        QCOMPARE(composedSlots.size(), 2);
        QCOMPARE(composedSlots.first().toMap().value(QStringLiteral("items")).toList().size(), 1);
        // The missing file goes along with its verdict; the workspace reports it.
        QCOMPARE(composedSlots.last().toMap().value(QStringLiteral("items")).toList().first().toMap().value(QStringLiteral("lookup")).toString(), QStringLiteral("not_found"));

        // A preference lasts only when the message stated one.
        answer = {{QStringLiteral("ok"), true}, {QStringLiteral("status"), QStringLiteral("applied")}};
        const QVariantMap preference{
            {QStringLiteral("action"), QStringLiteral("set")},
            {QStringLiteral("preference"), QStringLiteral("chat_location")},
            {QStringLiteral("value"), QStringLiteral("bottom")},
            {QStringLiteral("area"), QString()},
            {QStringLiteral("duration"), QStringLiteral("always")},
        };
        AITools::execute(context, QStringLiteral("workspace_preference"), preference);
        QCOMPARE(requests.last().value(QStringLiteral("action")).toString(), QStringLiteral("preference"));
        QVERIFY(requests.last().value(QStringLiteral("lasting")).toBool());
        QVERIFY(!requests.last().value(QStringLiteral("lastingAllowed")).toBool());
        context.workspaceLastingPreference = true;
        AITools::execute(context, QStringLiteral("workspace_preference"), preference);
        QVERIFY(requests.last().value(QStringLiteral("lastingAllowed")).toBool());

        // With no workspace attached, the tools say so instead of guessing.
        AITools::Context detached = toolContext(runId);
        code.clear();
        try {
            AITools::execute(detached, QStringLiteral("workspace_view"), QVariantMap{});
        } catch (const AITools::ToolError &error) {
            code = error.code();
        }
        QVERIFY(!code.isEmpty());
    }

    // A damaged full-text index never fails a chat: search rebuilds it once.
    void damagedSearchIndexIsRebuilt()
    {
        writeFile(QStringLiteral("lighthouse.md"), "The lighthouse keeper logs every ship.\n");
        writeFile(QStringLiteral("harbor.md"), "Ships wait in the harbor for the lighthouse signal.\n");
        LibraryFiles::scan(m_database, m_libraryId);

        QVariantMap result = LibraryRetrieval::search(m_database, QStringLiteral("lighthouse"), m_libraryId, 5);
        QCOMPARE(result.value(QStringLiteral("candidates")).toList().size(), 2);

        // Scribble over the index's structure record, as a crash or a bad copy might.
        // Some SQLite builds (macOS) run in defensive mode, where an FTS
        // shadow table can't be written with SQL: lift it for this one
        // deliberate write, then put it back so the rebuild runs as it would.
        int defensive = 0;
        sqlite3_db_config(m_database.handle(), SQLITE_DBCONFIG_DEFENSIVE, -1, &defensive);
        sqlite3_db_config(m_database.handle(), SQLITE_DBCONFIG_DEFENSIVE, 0, nullptr);
        m_database.exec(QStringLiteral("UPDATE library_chunk_search_data SET block = x'ffffffffffffffffffffffffffffffff'"));
        sqlite3_db_config(m_database.handle(), SQLITE_DBCONFIG_DEFENSIVE, defensive, nullptr);
        QString damaged;
        try {
            static_cast<void>(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'lighthouse'")).scalar());
        } catch (const CoreError &error) {
            damaged = error.message();
        }
        QVERIFY2(damaged.contains(QStringLiteral("malformed")) || damaged.contains(QStringLiteral("corrupt")), qPrintable(damaged));

        result = LibraryRetrieval::search(m_database, QStringLiteral("lighthouse"), m_libraryId, 5);
        QCOMPARE(result.value(QStringLiteral("candidates")).toList().size(), 2);
        QVERIFY(result.value(QStringLiteral("warnings")).toList().first().toString().contains(QStringLiteral("rebuilt")));

        // New chunks keep reaching the rebuilt index through the triggers.
        writeFile(QStringLiteral("keeper.md"), "A new lighthouse keeper arrives.\n");
        LibraryFiles::scan(m_database, m_libraryId);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'lighthouse'")).scalar().toInt(), 3);
        result = LibraryRetrieval::search(m_database, QStringLiteral("lighthouse"), m_libraryId, 5);
        QVERIFY(!result.value(QStringLiteral("candidates")).toList().isEmpty());
        QVERIFY(result.value(QStringLiteral("warnings")).toList().isEmpty());
    }

    void approvesAndUndoesProposedEdits()
    {
        writeFile(QStringLiteral("alpha.txt"), "original\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();

        const QVariantMap created = tool(runId, QStringLiteral("create_file"), {{QStringLiteral("path"), QStringLiteral("beta.txt")}, {QStringLiteral("content"), QStringLiteral("new file\n")}});
        QCOMPARE(m_events.last(), QStringLiteral("tool.completed"));
        QVERIFY(m_events.contains(QStringLiteral("edit.proposed")));
        tool(runId, QStringLiteral("patch_file"), {{QStringLiteral("path"), QStringLiteral("alpha.txt")}, {QStringLiteral("content"), QStringLiteral("changed\n")}});
        const QString proposalId = created.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        QCOMPARE(AIEditProposals::requireProposal(m_database, proposalId).value(QStringLiteral("operations")).toList().size(), 2);
        QCOMPARE(readFile(QStringLiteral("beta.txt")), QByteArray("<missing>"));

        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});
        const QVariantMap approved = AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        QCOMPARE(approved.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("changed\n"));
        QCOMPARE(readFile(QStringLiteral("beta.txt")), QByteArray("new file\n"));
        QVERIFY(m_events.contains(QStringLiteral("edit.completed")));

        const QVariantMap undone = AIEditTransactions::undo(m_database, proposalId, sink());
        QCOMPARE(undone.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("undone"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("original\n"));
        QCOMPARE(readFile(QStringLiteral("beta.txt")), QByteArray("<missing>"));
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::undo(m_database, proposalId, sink()); }),
            QStringLiteral("Only completed AI edit transactions can be undone.")
        );
    }

    // Characterizes rename and directory creation, with non-ASCII names, so
    // the file system port (M1 4b/4c) keeps the same behaviour everywhere.
    void renamesAndCreatesDirectoriesWithUnicodeNames()
    {
        writeFile(QStringLiteral("notes.txt"), "kept\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();

        const QVariantMap folder = tool(runId, QStringLiteral("create_directory"), {{QStringLiteral("path"), QStringLiteral("Brief\u00fc \u65e5\u672c")}});
        QCOMPARE(m_events.last(), QStringLiteral("tool.completed"));
        tool(runId, QStringLiteral("rename_file"), {{QStringLiteral("sourcePath"), QStringLiteral("notes.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("not\u00e9s.txt")}});
        const QString proposalId = folder.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        QCOMPARE(AIEditProposals::requireProposal(m_database, proposalId).value(QStringLiteral("operations")).toList().size(), 2);
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});

        const QVariantMap approved = AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        QCOMPARE(approved.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QVERIFY(QFileInfo(QDir(m_root).filePath(QStringLiteral("Brief\u00fc \u65e5\u672c"))).isDir());
        QCOMPARE(readFile(QStringLiteral("not\u00e9s.txt")), QByteArray("kept\n"));
        QCOMPARE(readFile(QStringLiteral("notes.txt")), QByteArray("<missing>"));

        AIEditTransactions::undo(m_database, proposalId, sink());
        QVERIFY(!QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("Brief\u00fc \u65e5\u672c"))));
        QCOMPARE(readFile(QStringLiteral("notes.txt")), QByteArray("kept\n"));
        QCOMPARE(readFile(QStringLiteral("not\u00e9s.txt")), QByteArray("<missing>"));
    }

    // M1 4c: a failure at any step leaves the Library exactly as it was,
    // with no half-written or temporary files, and nothing reports success.
    void aFailedStepRollsBackEveryEarlierStep_data()
    {
        QTest::addColumn<QString>("syscall");
        QTest::addColumn<int>("count");
        QTest::newRow("creating beta") << QStringLiteral("open") << 1;
        QTest::newRow("writing beta") << QStringLiteral("write") << 1;
        QTest::newRow("writing alpha's replacement") << QStringLiteral("write") << 2;
        QTest::newRow("moving the replacement onto alpha") << QStringLiteral("rename") << 1;
        QTest::newRow("linking delta") << QStringLiteral("link") << 1;
        QTest::newRow("removing gamma") << QStringLiteral("unlink") << 1;
    }

    void aFailedStepRollsBackEveryEarlierStep()
    {
        QFETCH(QString, syscall);
        QFETCH(int, count);
        const QString proposalId = threeStepProposal();

        failAt(syscall, count);
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink()); }),
            QStringLiteral("The AI edit transaction failed and was rolled back.")
        );
        EditFileSystem::setFaultHookForTesting({});

        verifyUntouched();
        const QVariantMap proposal = AIEditProposals::requireProposal(m_database, proposalId);
        QCOMPARE(proposal.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QVERIFY(m_events.contains(QStringLiteral("edit.failed")));
        QVERIFY(!m_events.contains(QStringLiteral("edit.completed")));
    }

    void aFailedUndoKeepsTheCompletedEdit()
    {
        const QString proposalId = threeStepProposal();
        AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        const QStringList after = libraryEntries();
        QCOMPARE(after, (QStringList{QStringLiteral("alpha.txt"), QStringLiteral("beta.txt"), QStringLiteral("delta.txt")}));

        // Undo runs in reverse: delta back to gamma first, then alpha; fail
        // while restoring alpha so the gamma rename must be reversed again.
        failAt(QStringLiteral("rename"));
        QVERIFY(errorFrom([&]() { AIEditTransactions::undo(m_database, proposalId, sink()); }).startsWith(QStringLiteral("The AI edit undo failed")));
        EditFileSystem::setFaultHookForTesting({});

        QCOMPARE(libraryEntries(), after);
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("changed\n"));
        QCOMPARE(readFile(QStringLiteral("delta.txt")), QByteArray("gamma\n"));
        QCOMPARE(AIEditProposals::requireProposal(m_database, proposalId).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));

        AIEditTransactions::undo(m_database, proposalId, sink());
        verifyUntouched();
    }

    // M1 4c.1: on macOS and Windows "Notes.txt" already "exists" as
    // "notes.txt"; the rename must still happen, and undo must restore it.
    void renamesThatOnlyChangeLetterCase()
    {
        writeFile(QStringLiteral("notes.txt"), "kept\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const QVariantMap renamed = tool(runId, QStringLiteral("rename_file"), {{QStringLiteral("sourcePath"), QStringLiteral("notes.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("Notes.txt")}});
        QCOMPARE(m_events.last(), QStringLiteral("tool.completed"));
        const QString proposalId = renamed.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});

        AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        QCOMPARE(libraryEntries(), QStringList{QStringLiteral("Notes.txt")});
        QCOMPARE(readFile(QStringLiteral("Notes.txt")), QByteArray("kept\n"));

        AIEditTransactions::undo(m_database, proposalId, sink());
        QCOMPARE(libraryEntries(), QStringList{QStringLiteral("notes.txt")});
        QCOMPARE(readFile(QStringLiteral("notes.txt")), QByteArray("kept\n"));
    }

    // A different file whose name differs only in case is never replaced.
    void aCaseVariantOfAnotherFileIsNotARename()
    {
        writeFile(QStringLiteral("a.txt"), "a\n");
        writeFile(QStringLiteral("other.txt"), "other\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        QCOMPARE(
            toolErrorCode(runId, QStringLiteral("rename_file"), {{QStringLiteral("sourcePath"), QStringLiteral("other.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("A.TXT")}}).isEmpty(),
            !QFileInfo::exists(QDir(m_root).filePath(QStringLiteral("A.TXT")))
        );
        QCOMPARE(readFile(QStringLiteral("a.txt")), QByteArray("a\n"));
    }

    // edit_file: targeted replacements become one patch_file proposal that
    // applies like any other; a missed or ambiguous match writes nothing and
    // tells the model where to look.
    void editFileProposesTargetedReplacements()
    {
        writeFile(QStringLiteral("network.yaml"), "retry: 3\r\ntimeout: 10\r\nname: harbour\r\n");
        writeFile(QStringLiteral("twice.txt"), "x = 1\nx = 1\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const auto edit = [](const QString &oldText, const QString &newText) {
            return QVariantMap{{QStringLiteral("oldText"), oldText}, {QStringLiteral("newText"), newText}};
        };

        const QVariantMap proposed = tool(runId, QStringLiteral("edit_file"), {
            {QStringLiteral("path"), QStringLiteral("network.yaml")},
            {QStringLiteral("edits"), QVariantList{edit(QStringLiteral("retry: 3"), QStringLiteral("retry: 5")), edit(QStringLiteral("timeout: 10\nname"), QStringLiteral("timeout: 30\nname"))}},
        });
        const QVariantMap output = proposed.value(QStringLiteral("output")).toMap();
        QCOMPARE(output.value(QStringLiteral("status")).toString(), QStringLiteral("proposed"));
        QCOMPARE(output.value(QStringLiteral("replacements")).toInt(), 2);
        QCOMPARE(output.value(QStringLiteral("changedLines")).toMap().value(QStringLiteral("from")).toInt(), 1);
        QCOMPARE(readFile(QStringLiteral("network.yaml")), QByteArray("retry: 3\r\ntimeout: 10\r\nname: harbour\r\n"));
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});
        AIEditTransactions::approve(m_database, output.value(QStringLiteral("proposalId")).toString(), std::nullopt, sink());
        // Applied in the file's own line endings.
        QCOMPARE(readFile(QStringLiteral("network.yaml")), QByteArray("retry: 5\r\ntimeout: 30\r\nname: harbour\r\n"));

        const QString second = newRun().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(m_database, m_libraryId);
        try {
            tool(second, QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("network.yaml")}, {QStringLiteral("edits"), QVariantList{edit(QStringLiteral("retries: 5"), QStringLiteral("retries: 6"))}}});
            QFAIL("a missing oldText must fail");
        } catch (const AITools::ToolError &error) {
            QCOMPARE(error.code(), QStringLiteral("invalid_input"));
            QCOMPARE(error.details().value(QStringLiteral("reason")).toString(), QStringLiteral("not_found"));
            const QVariantMap closest = error.details().value(QStringLiteral("closestLines")).toList().value(0).toMap();
            QCOMPARE(closest.value(QStringLiteral("line")).toInt(), 1);
        }
        try {
            tool(second, QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("twice.txt")}, {QStringLiteral("edits"), QVariantList{edit(QStringLiteral("x = 1"), QStringLiteral("x = 2"))}}});
            QFAIL("an ambiguous oldText must fail");
        } catch (const AITools::ToolError &error) {
            QCOMPARE(error.details().value(QStringLiteral("reason")).toString(), QStringLiteral("ambiguous"));
            QCOMPARE(error.details().value(QStringLiteral("lines")).toList(), (QVariantList{1, 2}));
        }
        QCOMPARE(readFile(QStringLiteral("twice.txt")), QByteArray("x = 1\nx = 1\n"));
        QCOMPARE(toolErrorCode(second, QStringLiteral("edit_file"), {{QStringLiteral("path"), QStringLiteral("twice.txt")}, {QStringLiteral("edits"), QVariantList{}}}), QStringLiteral("invalid_input"));
    }

    void staleProposalsDoNotWrite()
    {
        writeFile(QStringLiteral("alpha.txt"), "original\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const QVariantMap patched = tool(runId, QStringLiteral("patch_file"), {{QStringLiteral("path"), QStringLiteral("alpha.txt")}, {QStringLiteral("content"), QStringLiteral("changed\n")}});
        const QString proposalId = patched.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});

        writeFile(QStringLiteral("alpha.txt"), "edited by hand\n");
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink()); }),
            QStringLiteral("The AI edit proposal is stale and was not executed.")
        );
        QCOMPARE(AIEditProposals::requireProposal(m_database, proposalId).value(QStringLiteral("status")).toString(), QStringLiteral("stale"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("edited by hand\n"));
        QVERIFY(m_events.contains(QStringLiteral("edit.stale")));
    }

    void rejectsProposals()
    {
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const QVariantMap created = tool(runId, QStringLiteral("create_file"), {{QStringLiteral("path"), QStringLiteral("gamma.txt")}, {QStringLiteral("content"), QStringLiteral("x")}});
        const QString proposalId = created.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        const QVariantMap rejected = AIEditTransactions::reject(m_database, proposalId, sink());
        QCOMPARE(rejected.value(QStringLiteral("status")).toString(), QStringLiteral("rejected"));
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::reject(m_database, proposalId, sink()); }),
            QStringLiteral("This AI edit proposal has already been reviewed.")
        );
        QCOMPARE(readFile(QStringLiteral("gamma.txt")), QByteArray("<missing>"));
    }
    // M1 7b (G7): a tool cancelled with its Run is stored as cancelled, not
    // failed, and every lifecycle event names the execution it belongs to.
    void cancelledToolsAndExecutionIds()
    {
        writeFile(QStringLiteral("alpha.txt"), "line one\n");
        LibraryFiles::scan(m_database, m_libraryId);
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        QList<QPair<QString, QString>> events;
        AITools::Context context = toolContext(runId);
        context.emitEvent = [&events](const QString &type, const QVariantMap &payload) {
            events.append({type, payload.value(QStringLiteral("executionId")).toString()});
        };

        AITools::execute(context, QStringLiteral("read_file"), QVariantMap{{QStringLiteral("fileId"), QStringLiteral("alpha.txt")}});
        context.cancelled = []() { return true; };
        QString code;
        try {
            AITools::execute(context, QStringLiteral("read_file"), QVariantMap{{QStringLiteral("fileId"), QStringLiteral("alpha.txt")}});
        } catch (const AITools::ToolError &error) {
            code = error.code();
        }
        QCOMPARE(code, QStringLiteral("cancelled"));

        const QVariantList executions = AITools::executionsByRun(m_database, runId);
        QCOMPARE(executions.size(), 2);
        QCOMPARE(executions.at(0).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(executions.at(1).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));
        QCOMPARE(executions.at(1).toMap().value(QStringLiteral("errorCode")).toString(), QStringLiteral("cancelled"));

        QStringList ids;
        for (const QVariant &execution : executions) {
            ids.append(execution.toMap().value(QStringLiteral("id")).toString());
        }
        QStringList types;
        for (const auto &[type, executionId] : events) {
            types.append(type);
            QVERIFY2(ids.contains(executionId), qPrintable(type + QStringLiteral(" names no stored execution")));
        }
        QCOMPARE(types.count(QStringLiteral("tool.requested")), 2);
        QCOMPARE(types.last(), QStringLiteral("tool.cancelled"));
    }

    // M1 7b (G12): the proposal tools refuse unsafe or impossible targets
    // before anything is recorded or written.
    void proposalToolsRefuseUnsafeTargets()
    {
        writeFile(QStringLiteral("Existing.md"), "x\n");
        writeFile(QStringLiteral("gamma.txt"), "g\n");
        QVERIFY(QDir(m_root).mkpath(QStringLiteral("Lore")));
        LibraryFiles::scan(m_database, m_libraryId);
        const QStringList before = libraryEntries();
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        const auto refusal = [&](const QString &toolId, const QVariantMap &input) {
            try {
                tool(runId, toolId, input);
            } catch (const AITools::ToolError &error) {
                return error.message();
            }
            return QStringLiteral("<accepted>");
        };
        const auto file = [](const QString &path) {
            return QVariantMap{{QStringLiteral("path"), path}, {QStringLiteral("content"), QStringLiteral("y")}};
        };
        const auto pair = [](const QString &source, const QString &destination) {
            return QVariantMap{{QStringLiteral("sourcePath"), source}, {QStringLiteral("destinationPath"), destination}};
        };

        QCOMPARE(refusal(QStringLiteral("create_file"), file(QStringLiteral("Existing.md"))), QStringLiteral("The proposed create target already exists."));
        QCOMPARE(refusal(QStringLiteral("create_file"), file(QStringLiteral("../Outside.md"))), QStringLiteral("AI edit paths must be safe Library-relative paths."));
        QCOMPARE(refusal(QStringLiteral("create_file"), file(QStringLiteral("Payload.exe"))), QStringLiteral("This file type is not supported for AI text creation."));
        QCOMPARE(
            refusal(QStringLiteral("create_directory"), {{QStringLiteral("path"), QStringLiteral("Lore")}}),
            QStringLiteral("The proposed directory target already exists.")
        );
        QCOMPARE(
            refusal(QStringLiteral("create_directory"), {{QStringLiteral("path"), QStringLiteral("Blocked.app")}}),
            QStringLiteral("This folder name is not supported for AI directory creation.")
        );
        QCOMPARE(
            refusal(QStringLiteral("rename_file"), pair(QStringLiteral("gamma.txt"), QStringLiteral("Lore/gamma2.txt"))),
            QStringLiteral("rename_file must keep the file in its current directory.")
        );
        QCOMPARE(
            refusal(QStringLiteral("move_file"), pair(QStringLiteral("gamma.txt"), QStringLiteral("Lore/other.txt"))),
            QStringLiteral("move_file must preserve the file name.")
        );
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM ai_edit_proposals")).scalar().toInt(),
            0
        );

        // Two operations on one path in one proposal.
        QCOMPARE(refusal(QStringLiteral("create_file"), file(QStringLiteral("new.md"))), QStringLiteral("<accepted>"));
        QCOMPARE(
            refusal(QStringLiteral("create_file"), file(QStringLiteral("new.md"))),
            QStringLiteral("The active edit proposal already contains an operation affecting \"new.md\".")
        );

        // Only an active Run may propose.
        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});
        QCOMPARE(
            refusal(QStringLiteral("create_file"), file(QStringLiteral("late.md"))),
            QStringLiteral("New edit proposals can only be created by an active AI Run.")
        );
        QCOMPARE(libraryEntries(), before);
    }

    // M1 7b (G13): every proposal primitive in one Run joins one proposal in
    // the order it was asked for, keeps the Run's provenance, reloads from
    // the database, writes nothing, and the trace counts up as it grows.
    void allPrimitivesJoinOneProposal()
    {
        writeFile(QStringLiteral("alpha.txt"), "a\n");
        writeFile(QStringLiteral("beta.txt"), "b\n");
        writeFile(QStringLiteral("gamma.txt"), "g\n");
        QVERIFY(QDir(m_root).mkpath(QStringLiteral("Lore")));
        LibraryFiles::scan(m_database, m_libraryId);
        const QStringList before = libraryEntries();
        const QString runId = newRun().value(QStringLiteral("id")).toString();
        QList<QVariantMap> proposed;
        AITools::Context context = toolContext(runId);
        context.emitEvent = [&proposed](const QString &type, const QVariantMap &payload) {
            if (type == QStringLiteral("edit.proposed")) {
                proposed.append(payload);
            }
        };

        const QList<QPair<QString, QVariantMap>> calls{
            {QStringLiteral("create_file"), {{QStringLiteral("path"), QStringLiteral("new.md")}, {QStringLiteral("content"), QStringLiteral("n")}}},
            {QStringLiteral("patch_file"), {{QStringLiteral("path"), QStringLiteral("alpha.txt")}, {QStringLiteral("content"), QStringLiteral("A\n")}}},
            {QStringLiteral("create_directory"), {{QStringLiteral("path"), QStringLiteral("Notes")}}},
            {QStringLiteral("rename_file"), {{QStringLiteral("sourcePath"), QStringLiteral("beta.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("beta2.txt")}}},
            {QStringLiteral("move_file"), {{QStringLiteral("sourcePath"), QStringLiteral("gamma.txt")}, {QStringLiteral("destinationPath"), QStringLiteral("Lore/gamma.txt")}}},
        };
        QStringList proposalIds;
        QStringList types;
        for (const auto &[toolId, input] : calls) {
            const QVariantMap result = AITools::execute(context, toolId, input);
            proposalIds.append(result.value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString());
            types.append(toolId);
        }
        proposalIds.removeDuplicates();
        QCOMPARE(proposalIds.size(), 1);

        const QVariantMap proposal = AIEditProposals::requireProposal(m_database, proposalIds.first());
        QCOMPARE(proposal.value(QStringLiteral("status")).toString(), QStringLiteral("proposed"));
        QCOMPARE(proposal.value(QStringLiteral("runId")).toString(), runId);
        QCOMPARE(proposal.value(QStringLiteral("chatId")).toString(), m_chatId);
        QCOMPARE(proposal.value(QStringLiteral("libraryId")).toString(), m_libraryId);
        QCOMPARE(proposal.value(QStringLiteral("agentId")).toString(), AgentDefaults::defaultAgentId);
        QCOMPARE(proposal.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-5-mini"));
        QStringList storedTypes;
        int ordinal = 0;
        for (const QVariant &operation : proposal.value(QStringLiteral("operations")).toList()) {
            storedTypes.append(operation.toMap().value(QStringLiteral("type")).toString());
            QCOMPARE(operation.toMap().value(QStringLiteral("ordinal")).toInt(), ++ordinal);
        }
        QCOMPARE(storedTypes, types);
        QCOMPARE(AIEditProposals::requireProposal(m_database, proposalIds.first()), proposal);

        QCOMPARE(proposed.size(), 5);
        for (int index = 0; index < proposed.size(); ++index) {
            QCOMPARE(proposed.at(index).value(QStringLiteral("proposalId")).toString(), proposalIds.first());
            QCOMPARE(proposed.at(index).value(QStringLiteral("operationCount")).toInt(), index + 1);
            QCOMPARE(proposed.at(index).value(QStringLiteral("writesPerformed")).toBool(), false);
        }
        QCOMPARE(libraryEntries(), before);
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("a\n"));
    }
};

QTEST_GUILESS_MAIN(CoreAITest)
#include "core_ai_test.moc"
