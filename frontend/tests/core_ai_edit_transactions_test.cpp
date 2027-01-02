// M1 7b (G14-G18): approving and undoing reviewed AI edit proposals, as the
// legacy scripts/test-ai-edit-transactions.mjs checked them against the
// Express backend. Kept apart from the chat, collection and indexing tests.
// Each test builds its own Library in a temporary folder.
#include "Core/Domains/AI/ai_run_repository.h"
#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/edit_proposals.h"
#include "Core/Domains/AI/edit_transactions.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class CoreAIEditTransactionsTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_libraryId;
    QString m_chatId;
    QString m_root;
    QStringList m_events;
    QList<QVariantMap> m_payloads;

    void writeFile(const QString &relativePath, const QByteArray &content)
    {
        QFile file(QDir(m_root).filePath(relativePath));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QByteArray readFile(const QString &relativePath)
    {
        QFile file(QDir(m_root).filePath(relativePath));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    }

    QString fileId(const QString &relativePath)
    {
        const auto file = LibraryFileRepository::fileByRelativePath(m_database, m_libraryId, relativePath);
        return file ? file->value(QStringLiteral("id")).toString() : QString();
    }

    QString fileStatus(const QString &relativePath)
    {
        const auto file = LibraryFileRepository::fileByRelativePath(m_database, m_libraryId, relativePath);
        return file ? file->value(QStringLiteral("status")).toString() : QStringLiteral("<none>");
    }

    int matches(const QString &term)
    {
        return m_database
            .prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH ?"))
            .bind(1, term)
            .scalar()
            .toInt();
    }

    AIEditTransactions::EventSink sink()
    {
        return [this](const QString &, const QString &type, const QVariantMap &payload) {
            m_events.append(type);
            m_payloads.append(payload);
        };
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

    // Runs the tool calls in one finished AI Run and returns the proposal.
    QString propose(const QList<QPair<QString, QVariantMap>> &calls)
    {
        const QString userId = ChatRepository::createMessage(
                                   m_database, m_chatId, {{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), QStringLiteral("Edit")}}
        )
                                   .value(QStringLiteral("id"))
                                   .toString();
        const QString assistantId = ChatRepository::createMessage(
                                        m_database,
                                        m_chatId,
                                        {{QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("content"), QStringLiteral("…")}, {QStringLiteral("status"), QStringLiteral("streaming")}}
        )
                                        .value(QStringLiteral("id"))
                                        .toString();
        const QString runId = AIRunRepository::createRun(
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
        )
                                  .value(QStringLiteral("id"))
                                  .toString();
        AITools::Context context;
        context.database = &m_database;
        context.runId = runId;
        context.chatId = m_chatId;
        context.libraryId = m_libraryId;
        context.emitEvent = [](const QString &, const QVariantMap &) {};
        context.grantedPermissions = AgentPolicy::defaults().value(QStringLiteral("permissions")).toStringList();
        QString proposalId;

        for (const auto &[toolId, input] : calls) {
            proposalId = AITools::execute(context, toolId, input).value(QStringLiteral("output")).toMap().value(QStringLiteral("proposalId")).toString();
        }

        AIRunRepository::completeRun(m_database, runId, QStringLiteral("Done"), {});
        return proposalId;
    }

    static QPair<QString, QVariantMap> create(const QString &path, const QString &content)
    {
        return {QStringLiteral("create_file"), {{QStringLiteral("path"), path}, {QStringLiteral("content"), content}}};
    }

    static QPair<QString, QVariantMap> patch(const QString &path, const QString &content)
    {
        return {QStringLiteral("patch_file"), {{QStringLiteral("path"), path}, {QStringLiteral("content"), content}}};
    }

    static QPair<QString, QVariantMap> relocate(const QString &toolId, const QString &source, const QString &destination)
    {
        return {toolId, {{QStringLiteral("sourcePath"), source}, {QStringLiteral("destinationPath"), destination}}};
    }

    QVariantMap proposal(const QString &proposalId)
    {
        return AIEditProposals::requireProposal(m_database, proposalId);
    }

    QStringList operationStatuses(const QString &proposalId)
    {
        QStringList statuses;

        for (const QVariant &operation : proposal(proposalId).value(QStringLiteral("operations")).toList()) {
            statuses.append(operation.toMap().value(QStringLiteral("status")).toString());
        }

        return statuses;
    }

    QStringList operationIds(const QString &proposalId)
    {
        QStringList ids;

        for (const QVariant &operation : proposal(proposalId).value(QStringLiteral("operations")).toList()) {
            ids.append(operation.toMap().value(QStringLiteral("id")).toString());
        }

        return ids;
    }

    bool git(const QStringList &arguments)
    {
        QProcess process;
        process.setWorkingDirectory(m_root);
        process.start(
            QStringLiteral("git"),
            QStringList{QStringLiteral("-c"), QStringLiteral("user.email=t@t"), QStringLiteral("-c"), QStringLiteral("user.name=t"),
                        QStringLiteral("-c"), QStringLiteral("core.autocrlf=false")}
                + arguments
        );
        return process.waitForFinished(20000) && process.exitCode() == 0;
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(newId());
        QVERIFY(QDir().mkpath(m_root));
        m_events.clear();
        m_payloads.clear();
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), m_root}})
                          .value(QStringLiteral("library"))
                          .toMap()
                          .value(QStringLiteral("id"))
                          .toString();
        m_chatId = ChatRepository::createChat(m_database, {{QStringLiteral("libraryId"), m_libraryId}}).value(QStringLiteral("id")).toString();

        writeFile(QStringLiteral("alpha.txt"), "alpha harbour\n");
        writeFile(QStringLiteral("beta.txt"), "beta\n");
        writeFile(QStringLiteral("gamma.txt"), "gamma\n");
        QVERIFY(QDir(m_root).mkpath(QStringLiteral("Lore")));
        writeFile(QStringLiteral("Lore/keep.md"), "keep\n");
        LibraryFiles::scan(m_database, m_libraryId);
    }

    void cleanup()
    {
        m_database.close();
    }

    // G14: approval and undo keep the catalog, the text index and Git status
    // in step with the files, keep each file's identity across a rename or a
    // move, store final hashes, and leave a full trace.
    void approvalAndUndoKeepDerivedStateInStep()
    {
        const bool haveGit = !QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty();

        if (haveGit) {
            QVERIFY(git({QStringLiteral("init"), QStringLiteral("-q")}));
            QVERIFY(git({QStringLiteral("add"), QStringLiteral("-A")}));
            QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("baseline")}));
            QVERIFY(!LibraryFiles::gitStatus(m_database, m_libraryId).value(QStringLiteral("dirty")).toBool());
        }

        const QString betaId = fileId(QStringLiteral("beta.txt"));
        const QString gammaId = fileId(QStringLiteral("gamma.txt"));
        QVERIFY(!betaId.isEmpty() && !gammaId.isEmpty());
        QCOMPARE(matches(QStringLiteral("harbour")), 1);

        const QString proposalId = propose({
            patch(QStringLiteral("alpha.txt"), QStringLiteral("alpha lighthouse\n")),
            relocate(QStringLiteral("rename_file"), QStringLiteral("beta.txt"), QStringLiteral("beta2.txt")),
            relocate(QStringLiteral("move_file"), QStringLiteral("gamma.txt"), QStringLiteral("Lore/gamma.txt")),
            create(QStringLiteral("new.md"), QStringLiteral("fresh\n")),
        });

        const QVariantMap approved = AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        QCOMPARE(approved.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(operationStatuses(proposalId), QStringList(4, QStringLiteral("completed")));
        QCOMPARE(approved.value(QStringLiteral("synchronization")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("synchronized"));

        // Final hashes match what is on disk.
        for (const QVariant &value : proposal(proposalId).value(QStringLiteral("operations")).toList()) {
            const QVariantMap operation = value.toMap();
            const QString type = operation.value(QStringLiteral("type")).toString();

            if (type == QStringLiteral("patch_file") || type == QStringLiteral("create_file")) {
                const QByteArray content = readFile(operation.value(QStringLiteral("destinationPath")).toString());
                QCOMPARE(
                    operation.value(QStringLiteral("afterHash")).toString(),
                    QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex())
                );
            }
        }

        // Catalog: renamed and moved files keep their identity; the new file is listed.
        QCOMPARE(fileId(QStringLiteral("beta2.txt")), betaId);
        QCOMPARE(fileId(QStringLiteral("Lore/gamma.txt")), gammaId);
        QCOMPARE(fileStatus(QStringLiteral("new.md")), QStringLiteral("available"));
        // Index: the patched text is searchable, the old text is gone.
        QCOMPARE(matches(QStringLiteral("lighthouse")), 1);
        QCOMPARE(matches(QStringLiteral("harbour")), 0);

        if (haveGit) {
            QVERIFY(LibraryFiles::gitStatus(m_database, m_libraryId).value(QStringLiteral("dirty")).toBool());
        }

        for (const char *type : {"edit.approved", "edit.verified", "edit.completed", "edit.synchronized"}) {
            QVERIFY2(m_events.contains(QLatin1String(type)), type);
        }
        QVERIFY(m_events.indexOf(QStringLiteral("edit.approved")) < m_events.indexOf(QStringLiteral("edit.completed")));
        QVERIFY(m_events.indexOf(QStringLiteral("edit.completed")) < m_events.indexOf(QStringLiteral("edit.synchronized")));

        // Undo reverses everything and synchronizes again.
        m_events.clear();
        const QVariantMap undone = AIEditTransactions::undo(m_database, proposalId, sink());
        QCOMPARE(undone.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("undone"));
        QCOMPARE(undone.value(QStringLiteral("synchronization")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("synchronized"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));
        QCOMPARE(readFile(QStringLiteral("beta.txt")), QByteArray("beta\n"));
        QCOMPARE(readFile(QStringLiteral("gamma.txt")), QByteArray("gamma\n"));
        QCOMPARE(readFile(QStringLiteral("new.md")), QByteArray("<missing>"));
        QCOMPARE(fileId(QStringLiteral("beta.txt")), betaId);
        QCOMPARE(fileId(QStringLiteral("gamma.txt")), gammaId);
        QCOMPARE(fileStatus(QStringLiteral("new.md")), QStringLiteral("missing"));
        QCOMPARE(matches(QStringLiteral("harbour")), 1);
        QCOMPARE(matches(QStringLiteral("lighthouse")), 0);

        if (haveGit) {
            QVERIFY(!LibraryFiles::gitStatus(m_database, m_libraryId).value(QStringLiteral("dirty")).toBool());
        }

        for (const char *type : {"edit.undo_verified", "edit.undone", "edit.synchronized"}) {
            QVERIFY2(m_events.contains(QLatin1String(type)), type);
        }
    }

    // G15: approving some operations runs only those and rejects the rest;
    // an invalid selection changes nothing and leaves the proposal open.
    void selectedApprovalRunsOnlyWhatWasChosen()
    {
        const QString proposalId = propose({
            create(QStringLiteral("new.md"), QStringLiteral("fresh\n")),
            patch(QStringLiteral("alpha.txt"), QStringLiteral("changed\n")),
        });
        const QStringList ids = operationIds(proposalId);

        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::approve(m_database, proposalId, QStringList{newId()}, sink()); }),
            QStringLiteral("Approved edit operations must belong to this proposal.")
        );
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::approve(m_database, proposalId, QStringList{}, sink()); }),
            QStringLiteral("At least one edit operation must be approved.")
        );
        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::approve(m_database, proposalId, QStringList{ids.first(), ids.first()}, sink()); }),
            QStringLiteral("Approved edit operation IDs must be unique.")
        );
        QCOMPARE(proposal(proposalId).value(QStringLiteral("status")).toString(), QStringLiteral("proposed"));
        QCOMPARE(operationStatuses(proposalId), (QStringList{QStringLiteral("proposed"), QStringLiteral("proposed")}));
        QCOMPARE(readFile(QStringLiteral("new.md")), QByteArray("<missing>"));

        AIEditTransactions::approve(m_database, proposalId, QStringList{ids.first()}, sink());
        QCOMPARE(proposal(proposalId).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(operationStatuses(proposalId), (QStringList{QStringLiteral("completed"), QStringLiteral("rejected")}));
        QCOMPARE(readFile(QStringLiteral("new.md")), QByteArray("fresh\n"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));

        const QVariantMap approvedEvent = m_payloads.at(m_events.indexOf(QStringLiteral("edit.approved")));
        QCOMPARE(approvedEvent.value(QStringLiteral("approvedOperationIds")).toStringList(), QStringList{ids.first()});
        QCOMPARE(approvedEvent.value(QStringLiteral("rejectedOperationIds")).toStringList(), QStringList{ids.last()});

        // Undoing a partial transaction reverses only what ran.
        AIEditTransactions::undo(m_database, proposalId, sink());
        QCOMPARE(operationStatuses(proposalId), (QStringList{QStringLiteral("undone"), QStringLiteral("rejected")}));
        QCOMPARE(readFile(QStringLiteral("new.md")), QByteArray("<missing>"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));
    }

    // Daily-driver sprint: reorganising means new folders and files moved
    // into them. move_file refused a folder the same proposal creates, so
    // "move plan.md into a new archive folder" could never be proposed.
    void aFolderAndWhatGoesIntoItAreOneProposal()
    {
        const auto folder = [](const QString &path) { return QPair<QString, QVariantMap>{QStringLiteral("create_directory"), {{QStringLiteral("path"), path}}}; };
        const QList<QPair<QString, QVariantMap>> steps{
            folder(QStringLiteral("Archive")),
            folder(QStringLiteral("Archive/2026")),
            relocate(QStringLiteral("move_file"), QStringLiteral("alpha.txt"), QStringLiteral("Archive/2026/alpha.txt")),
            create(QStringLiteral("Archive/index.md"), QStringLiteral("index\n")),
        };
        const QString partial = propose(steps);
        QCOMPARE(proposal(partial).value(QStringLiteral("operations")).toList().size(), 4);
        QVERIFY(!QDir(m_root).exists(QStringLiteral("Archive")));

        // A move approved without its folder fails before any write.
        const QStringList partialIds = operationIds(partial);
        (void)errorFrom([&]() { AIEditTransactions::approve(m_database, partial, QStringList{partialIds.at(2)}, sink()); });
        QCOMPARE(proposal(partial).value(QStringLiteral("status")).toString(), QStringLiteral("stale"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));
        QVERIFY(!QDir(m_root).exists(QStringLiteral("Archive")));

        const QString whole = propose(steps);
        AIEditTransactions::approve(m_database, whole, std::nullopt, sink());
        QCOMPARE(proposal(whole).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(readFile(QStringLiteral("Archive/2026/alpha.txt")), QByteArray("alpha harbour\n"));
        QCOMPARE(readFile(QStringLiteral("Archive/index.md")), QByteArray("index\n"));
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("<missing>"));

        // The person's own file in the new folder keeps the undo from running.
        writeFile(QStringLiteral("Archive/mine.md"), "mine\n");
        QCOMPARE(errorFrom([&]() { AIEditTransactions::undo(m_database, whole, sink()); }), QStringLiteral("The completed AI edit transaction is stale and was not undone."));
        QCOMPARE(readFile(QStringLiteral("Archive/2026/alpha.txt")), QByteArray("alpha harbour\n"));
        QVERIFY(QFile::remove(QDir(m_root).filePath(QStringLiteral("Archive/mine.md"))));

        AIEditTransactions::undo(m_database, whole, sink());
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));
        QVERIFY(!QDir(m_root).exists(QStringLiteral("Archive")));

        // Without the folder step, a missing folder is still refused.
        bool refused = false;
        try {
            (void)propose({relocate(QStringLiteral("move_file"), QStringLiteral("alpha.txt"), QStringLiteral("Nowhere/alpha.txt"))});
        } catch (const std::exception &error) {
            refused = QString::fromUtf8(error.what()).contains(QStringLiteral("Propose create_directory for it first"));
        }
        QVERIFY(refused);
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));

    }

    // G16: only the latest completed transaction in a Library can be undone.
    void undoGoesNewestFirst()
    {
        const QString older = propose({create(QStringLiteral("older.md"), QStringLiteral("1\n"))});
        AIEditTransactions::approve(m_database, older, std::nullopt, sink());
        const QString newer = propose({create(QStringLiteral("newer.md"), QStringLiteral("2\n"))});
        AIEditTransactions::approve(m_database, newer, std::nullopt, sink());

        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::undo(m_database, older, sink()); }),
            QStringLiteral("Only the latest completed AI edit transaction can be undone.")
        );
        QCOMPARE(proposal(older).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QCOMPARE(readFile(QStringLiteral("older.md")), QByteArray("1\n"));

        AIEditTransactions::undo(m_database, newer, sink());
        QCOMPARE(readFile(QStringLiteral("newer.md")), QByteArray("<missing>"));
        AIEditTransactions::undo(m_database, older, sink());
        QCOMPARE(readFile(QStringLiteral("older.md")), QByteArray("<missing>"));
    }

    // G17: undo never removes or overwrites the person's later work, and can
    // be retried once the recorded state is back.
    void undoFailsClosedOverLaterWork()
    {
        const QString folder = propose({{QStringLiteral("create_directory"), {{QStringLiteral("path"), QStringLiteral("Notes")}}}});
        AIEditTransactions::approve(m_database, folder, std::nullopt, sink());
        writeFile(QStringLiteral("Notes/mine.md"), "mine\n");

        QCOMPARE(errorFrom([&]() { AIEditTransactions::undo(m_database, folder, sink()); }), QStringLiteral("The completed AI edit transaction is stale and was not undone."));
        QCOMPARE(readFile(QStringLiteral("Notes/mine.md")), QByteArray("mine\n"));
        QCOMPARE(proposal(folder).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));

        QVERIFY(QFile::remove(QDir(m_root).filePath(QStringLiteral("Notes/mine.md"))));
        AIEditTransactions::undo(m_database, folder, sink());
        QVERIFY(!QDir(m_root).exists(QStringLiteral("Notes")));

        const QString patched = propose({patch(QStringLiteral("alpha.txt"), QStringLiteral("approved\n"))});
        AIEditTransactions::approve(m_database, patched, std::nullopt, sink());
        writeFile(QStringLiteral("alpha.txt"), "edited by hand\n");

        QCOMPARE(
            errorFrom([&]() { AIEditTransactions::undo(m_database, patched, sink()); }),
            QStringLiteral("The completed AI edit transaction is stale and was not undone.")
        );
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("edited by hand\n"));
        QCOMPARE(proposal(patched).value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        QVERIFY(m_events.contains(QStringLiteral("edit.undo_stale")));

        writeFile(QStringLiteral("alpha.txt"), "approved\n");
        AIEditTransactions::undo(m_database, patched, sink());
        QCOMPARE(readFile(QStringLiteral("alpha.txt")), QByteArray("alpha harbour\n"));
        QCOMPARE(proposal(patched).value(QStringLiteral("status")).toString(), QStringLiteral("undone"));
    }

    // G18: a refresh problem after the files changed is a warning, never a
    // rollback of the completed transaction.
    void aRefreshProblemIsOnlyAWarning()
    {
        const QString proposalId = propose({create(QStringLiteral("new.md"), QStringLiteral("fresh\n"))});
        // A binary file the refresh can't index appears meanwhile.
        writeFile(QStringLiteral("binary.txt"), QByteArray("\0\1\2\3", 4));

        const QVariantMap approved = AIEditTransactions::approve(m_database, proposalId, std::nullopt, sink());
        QCOMPARE(approved.value(QStringLiteral("proposal")).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("completed"));
        const QVariantMap synchronization = approved.value(QStringLiteral("synchronization")).toMap();
        QCOMPARE(synchronization.value(QStringLiteral("status")).toString(), QStringLiteral("warning"));
        QVERIFY(!synchronization.value(QStringLiteral("warnings")).toList().isEmpty());
        QVERIFY(m_events.contains(QStringLiteral("edit.sync_warning")));
        QCOMPARE(readFile(QStringLiteral("new.md")), QByteArray("fresh\n"));
    }
};

QTEST_GUILESS_MAIN(CoreAIEditTransactionsTest)
#include "core_ai_edit_transactions_test.moc"
