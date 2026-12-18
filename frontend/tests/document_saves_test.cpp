// M1 9e: unsaved editor text always saves to its own Library (worktree), or
// fails visibly and stays unsaved. DocumentStore and LibraryStore are wired
// as in main.cpp, over a running core and a disposable git repository with
// one extra worktree; each Library is one checkout.
#include "App/Domains/Documents/document_store.h"
#include "App/Domains/Library/library_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace CoreValues;

class DocumentSavesTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    QString m_mainRoot;
    QString m_worktreeRoot;
    QString m_mainLibrary;
    QString m_worktreeLibrary;
    QString m_mainFile;
    QString m_worktreeFile;
    QString m_collectionId = QStringLiteral("collection-1");
    std::unique_ptr<CoreRuntime> m_core;
    std::unique_ptr<LibraryStore> m_libraries;
    std::unique_ptr<DocumentStore> m_documents;

    static bool git(const QString &directory, const QStringList &arguments)
    {
        QProcess process;
        process.setWorkingDirectory(directory);
        process.start(QStringLiteral("git"), arguments);
        if (!process.waitForFinished(20000) || process.exitCode() != 0) {
            qWarning().noquote() << "git" << arguments.join(QLatin1Char(' ')) << process.readAllStandardError();
            return false;
        }
        return true;
    }

    static QByteArray readFile(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    }

    static void writeFile(const QString &path, const QByteArray &content)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QString fileIdFor(CoreDatabase &database, const QString &libraryId)
    {
        return database.prepare(QStringLiteral("SELECT id FROM library_files WHERE library_id = ? AND relative_path = 'notes.md'"))
            .bind(1, libraryId)
            .scalar()
            .toString();
    }

    QString open(const QString &libraryId, const QString &fileId, const QString &viewId = QStringLiteral("view-1"))
    {
        const QString documentId = DocumentStore::documentIdFor(m_collectionId, libraryId, fileId);
        QSignalSpy loaded(m_documents.get(), &DocumentStore::documentLoaded);
        m_documents->retain(documentId, viewId, {
            {QStringLiteral("collectionId"), m_collectionId},
            {QStringLiteral("libraryId"), libraryId},
            {QStringLiteral("fileId"), fileId},
            {QStringLiteral("path"), QStringLiteral("notes.md")},
            {QStringLiteral("language"), QStringLiteral("markdown")},
        });
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(m_documents->snapshot(documentId).value(QStringLiteral("loaded")).toBool(), 10000); }();
        return documentId;
    }

    void edit(const QString &documentId, const QString &text)
    {
        const double version = m_documents->snapshot(documentId).value(QStringLiteral("version")).toDouble();
        const QVariantMap result = m_documents->replaceText(documentId, QStringLiteral("host-1"), version, text);
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("error")).toString()));
        QVERIFY(m_documents->isDirty(documentId));
    }

    // Saves and waits for the outcome: "" on success, else the message.
    QString save(const QString &documentId)
    {
        QSignalSpy saved(m_documents.get(), &DocumentStore::documentSaved);
        QSignalSpy failed(m_documents.get(), &DocumentStore::saveFailed);
        m_documents->save(documentId);
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(saved.count() + failed.count() > 0, 10000); }();
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(!m_documents->isSaving(documentId), 10000); }();
        if (!failed.isEmpty()) {
            return failed.first().at(1).toString().isEmpty() ? QStringLiteral("<failed>") : failed.first().at(1).toString();
        }
        return {};
    }

private slots:
    void initTestCase()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git is not installed");
        }
        QVERIFY(m_directory.isValid());
        m_mainRoot = m_directory.filePath(QStringLiteral("repo"));
        m_worktreeRoot = m_directory.filePath(QStringLiteral("repo-feature"));
        QDir().mkpath(m_mainRoot);
        writeFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md")), "main\n");
        QVERIFY(git(m_mainRoot, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git(m_mainRoot, {QStringLiteral("add"), QStringLiteral("notes.md")}));
        QVERIFY(git(m_mainRoot, {QStringLiteral("-c"), QStringLiteral("user.name=Test"), QStringLiteral("-c"), QStringLiteral("user.email=test@example.invalid"),
                                 QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("start")}));
        QVERIFY(git(m_mainRoot, {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("feature"), m_worktreeRoot}));

        m_databasePath = m_directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(m_databasePath);
            database.runMigrations();
            m_mainLibrary = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), m_mainRoot}})
                                .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            m_worktreeLibrary = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), m_worktreeRoot}})
                                    .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            LibraryFiles::scan(database, m_mainLibrary);
            LibraryFiles::scan(database, m_worktreeLibrary);
            m_mainFile = fileIdFor(database, m_mainLibrary);
            m_worktreeFile = fileIdFor(database, m_worktreeLibrary);
        }
        QVERIFY(!m_mainFile.isEmpty());
        QVERIFY(!m_worktreeFile.isEmpty());

        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
    }

    void init()
    {
        writeFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md")), "main\n");
        writeFile(QDir(m_worktreeRoot).filePath(QStringLiteral("notes.md")), "main\n");
        // Wired as in main.cpp.
        m_libraries = std::make_unique<LibraryStore>();
        m_documents = std::make_unique<DocumentStore>();
        LibraryStore *libraries = m_libraries.get();
        m_documents->setSaver([libraries](const QString &libraryId, const QString &fileId, const QString &text, const QString &expectedModifiedAt) {
            libraries->saveDocumentContent(libraryId, fileId, text, expectedModifiedAt);
        });
        connect(libraries, &LibraryStore::fileSaved, m_documents.get(), &DocumentStore::noteFileSaved);
        connect(libraries, &LibraryStore::fileSaveFailed, m_documents.get(), &DocumentStore::noteFileSaveFailed);
        m_libraries->refresh();
        QTRY_COMPARE_WITH_TIMEOUT(m_libraries->libraries().size(), 2, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_libraries->loadingFiles(), 10000);
    }

    void cleanup()
    {
        m_documents.reset();
        m_libraries.reset();
    }

    void cleanupTestCase()
    {
        m_core.reset();
    }

    // The same path in two checkouts is two documents: an edit in one never
    // shows in, dirties or saves to the other.
    void theSamePathInTwoWorktreesIsTwoDocuments()
    {
        const QString main = open(m_mainLibrary, m_mainFile);
        const QString feature = open(m_worktreeLibrary, m_worktreeFile, QStringLiteral("view-2"));
        QVERIFY(main != feature);
        QCOMPARE(DocumentStore::libraryIdOf(feature), m_worktreeLibrary);

        edit(feature, QStringLiteral("feature edit\n"));
        QVERIFY(!m_documents->isDirty(main));
        QCOMPARE(m_documents->snapshot(main).value(QStringLiteral("text")).toString(), QStringLiteral("main\n"));
        QCOMPARE(m_documents->dirtyDocuments(), QStringList{feature});

        QCOMPARE(save(feature), QString());
        QCOMPARE(readFile(QDir(m_worktreeRoot).filePath(QStringLiteral("notes.md"))), QByteArray("feature edit\n"));
        QCOMPARE(readFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))), QByteArray("main\n"));
        QVERIFY(!m_documents->isDirty(feature));
    }

    // Edit in the worktree, switch the UI to the main checkout, then save:
    // the text goes to the worktree it came from.
    void savingAfterSwitchingWorktreesWritesTheOriginal()
    {
        m_libraries->selectLibrary(m_worktreeLibrary);
        QTRY_COMPARE_WITH_TIMEOUT(m_libraries->selectedLibraryId(), m_worktreeLibrary, 10000);
        const QString feature = open(m_worktreeLibrary, m_worktreeFile);
        edit(feature, QStringLiteral("written in feature\n"));

        m_libraries->selectLibrary(m_mainLibrary);
        QTRY_COMPARE_WITH_TIMEOUT(m_libraries->selectedLibraryId(), m_mainLibrary, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_libraries->loadingFiles(), 10000);
        m_libraries->previewFileFromLibrary(m_mainLibrary, m_mainFile, {});
        QTRY_COMPARE_WITH_TIMEOUT(m_libraries->selectedFileId(), m_mainFile, 10000);

        QCOMPARE(save(feature), QString());
        QCOMPARE(readFile(QDir(m_worktreeRoot).filePath(QStringLiteral("notes.md"))), QByteArray("written in feature\n"));
        QCOMPARE(readFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))), QByteArray("main\n"));
        QVERIFY(!m_documents->isDirty(feature));
    }

    // The file changed on disk after the editor loaded it: the save is
    // refused, the edits stay, and keeping them then saves them.
    void aStaleLoadIsRefusedNotOverwritten()
    {
        const QString main = open(m_mainLibrary, m_mainFile);
        edit(main, QStringLiteral("my edit\n"));
        QTest::qWait(1100); // a modification time the save can tell apart
        writeFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md")), "changed outside\n");

        const QString error = save(main);
        QVERIFY2(!error.isEmpty(), "a save over an outside change must fail visibly");
        QVERIFY(m_documents->isDirty(main));
        QCOMPARE(m_documents->snapshot(main).value(QStringLiteral("text")).toString(), QStringLiteral("my edit\n"));
        QCOMPARE(readFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))), QByteArray("changed outside\n"));
        QTRY_VERIFY_WITH_TIMEOUT(m_documents->snapshot(main).value(QStringLiteral("diskChanged")).toBool(), 10000);

        m_documents->keepUnsavedOverDisk(main);
        QCOMPARE(save(main), QString());
        QCOMPARE(readFile(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))), QByteArray("my edit\n"));
        QVERIFY(!m_documents->isDirty(main));
    }

    // The file was deleted under unsaved edits: the save fails visibly and
    // the text is kept.
    void aMissingFileKeepsTheText()
    {
        const QString main = open(m_mainLibrary, m_mainFile);
        edit(main, QStringLiteral("keep me\n"));
        QVERIFY(QFile::remove(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))));

        const QString error = save(main);
        QCOMPARE(error, QStringLiteral("The file no longer exists. Rescan the Library to refresh its catalog."));
        QVERIFY(m_documents->isDirty(main));
        QCOMPARE(m_documents->snapshot(main).value(QStringLiteral("text")).toString(), QStringLiteral("keep me\n"));
        QVERIFY(!QFile::exists(QDir(m_mainRoot).filePath(QStringLiteral("notes.md"))));
    }

    // The write itself fails (the path is now a folder; this fails for
    // every user, root included): visible error, text kept, nothing lost.
    void aFailedWriteKeepsTheText()
    {
        const QString main = open(m_mainLibrary, m_mainFile);
        edit(main, QStringLiteral("unsaved work\n"));
        const QString path = QDir(m_mainRoot).filePath(QStringLiteral("notes.md"));
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkpath(path));

        QSignalSpy failures(m_libraries.get(), &LibraryStore::fileSaveFailed);
        const QString error = save(main);
        QVERIFY2(!error.isEmpty(), "a failed write must say so");
        QCOMPARE(failures.count(), 1);
        QVERIFY(!m_libraries->fileSaveError().isEmpty());
        QVERIFY(m_documents->isDirty(main));
        QCOMPARE(m_documents->snapshot(main).value(QStringLiteral("text")).toString(), QStringLiteral("unsaved work\n"));
        QVERIFY(QFileInfo(path).isDir());

        QCOMPARE(error, QStringLiteral("The cataloged path is no longer a regular file."));

        // Once the path is a file again with its old content, the same
        // edits save over it.
        QVERIFY(QDir(path).removeRecursively());
        writeFile(path, "main\n");
        const int before = m_documents->revision();
        m_documents->reload(main);
        QTRY_VERIFY_WITH_TIMEOUT(m_documents->revision() > before, 10000);
        // Same content as when it was opened, only a new time: no conflict
        // to resolve, so the edits save as they are (M1 9e fix).
        QVERIFY(!m_documents->snapshot(main).value(QStringLiteral("diskChanged")).toBool());
        QVERIFY(m_documents->isDirty(main));
        QCOMPARE(save(main), QString());
        QCOMPARE(readFile(path), QByteArray("unsaved work\n"));
    }
};

QTEST_MAIN(DocumentSavesTest)
#include "document_saves_test.moc"
