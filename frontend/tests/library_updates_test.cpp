// M1 10d: scan, save, move, rename, AI edit and undo each update the derived
// state (file list, semantic index, Living Wiki) once. LibraryStore and
// ChatStore are real, over a running core and a disposable Library; the
// derived stores are counted through LibraryUpdates::Targets.
#include "App/Domains/Chat/chat_store.h"
#include "App/Domains/Library/library_store.h"
#include "App/Services/library_updates.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Knowledge/knowledge_service.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/js_compat.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

class LibraryUpdatesTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_root;
    QString m_libraryId;
    QString m_otherLibraryId;
    std::unique_ptr<CoreRuntime> m_core;
    std::unique_ptr<LibraryStore> m_library;
    std::unique_ptr<ChatStore> m_chat;
    std::unique_ptr<LibraryUpdates> m_updates;
    QStringList m_semantic;
    QStringList m_wiki;
    QList<bool> m_busy;
    QStringList m_catalogs;
    int m_fileLoads = 0;

    static void writeFile(const QString &path, const QByteArray &content)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QString fileId(const QString &relativePath) const
    {
        for (const QVariant &entry : m_library->files()) {
            const QVariantMap file = entry.toMap();
            if (file.value(QStringLiteral("relativePath")).toString() == relativePath) {
                return file.value(QStringLiteral("id")).toString();
            }
        }
        return {};
    }

    // Lets queued work and late signals land, then clears the counters.
    void settle()
    {
        QTest::qWait(150);
        QTRY_VERIFY_WITH_TIMEOUT(!m_library->loadingFiles() && !m_library->scanning(), 10000);
        QTest::qWait(150);
    }

    void reset()
    {
        m_semantic.clear();
        m_wiki.clear();
        m_busy.clear();
        m_catalogs.clear();
        m_fileLoads = 0;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(QStringLiteral("library"));
        writeFile(QDir(m_root).filePath(QStringLiteral("notes.md")), "first\n");
        writeFile(QDir(m_root).filePath(QStringLiteral("docs/guide.md")), "guide\n");

        const QString databasePath = m_directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(databasePath);
            database.runMigrations();
            m_libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), m_root}})
                              .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            LibraryFiles::scan(database, m_libraryId);
            const QString other = m_directory.filePath(QStringLiteral("other"));
            writeFile(QDir(other).filePath(QStringLiteral("other.md")), "other\n");
            m_otherLibraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), other}})
                                   .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            LibraryFiles::scan(database, m_otherLibraryId);
        }
        QVERIFY(!m_libraryId.isEmpty());

        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(databasePath));
    }

    void init()
    {
        m_library = std::make_unique<LibraryStore>();
        m_chat = std::make_unique<ChatStore>();
        m_library->refresh();
        QTRY_COMPARE_WITH_TIMEOUT(m_library->libraries().size(), 2, 10000);
        m_library->selectLibrary(m_libraryId);
        QTRY_VERIFY_WITH_TIMEOUT(!fileId(QStringLiteral("notes.md")).isEmpty(), 10000);
        settle();

        m_updates = std::make_unique<LibraryUpdates>(*m_library, *m_chat, LibraryUpdates::Targets{
            [this](const QString &libraryId) { m_semantic.append(libraryId); },
            [this](const QString &libraryId) { m_wiki.append(libraryId); },
            [this](bool busy) { m_busy.append(busy); },
            [this](const QString &libraryId) { m_catalogs.append(libraryId); },
        });
        connect(m_library.get(), &LibraryStore::loadingFilesChanged, this, [this]() {
            if (m_library->loadingFiles()) {
                ++m_fileLoads;
            }
        });
        reset();
    }

    void cleanup()
    {
        m_updates.reset();
        m_chat.reset();
        m_library.reset();
    }

    void scanSyncsIndexAndWikiOnce()
    {
        m_library->scanSelectedLibrary();
        QTRY_VERIFY_WITH_TIMEOUT(m_library->scanning(), 10000);
        settle();
        QCOMPARE(m_semantic, QStringList{m_libraryId});
        QCOMPARE(m_wiki, QStringList{m_libraryId});
    }

    // Adding a Library selects it and scans it; the project then reloads the
    // file list while that scan runs. The reload used to replace the scan's
    // result with the catalog from before the scan, so a new Library showed
    // "No cataloged files yet" until the app restarted.
    void aRefreshDuringAScanKeepsTheScannedFiles()
    {
        // Enough new files that the scan outlasts a catalog read.
        for (int index = 0; index < 1500; ++index) {
            writeFile(QDir(m_root).filePath(QStringLiteral("bulk/%1.md").arg(index)), "bulk\n");
        }
        writeFile(QDir(m_root).filePath(QStringLiteral("added.md")), "added\n");
        QVERIFY(fileId(QStringLiteral("added.md")).isEmpty());
        m_library->scanSelectedLibrary();
        QVERIFY(m_library->scanning());
        m_library->refreshSelectedFiles();
        settle();
        QVERIFY2(!fileId(QStringLiteral("added.md")).isEmpty(), "the scanned file is listed");
        QVERIFY(m_library->errorMessage().isEmpty());
        QFile::remove(QDir(m_root).filePath(QStringLiteral("added.md")));
        QDir(QDir(m_root).filePath(QStringLiteral("bulk"))).removeRecursively();
        m_library->scanSelectedLibrary();
        settle();
    }

    // Audit of 83c845b: a scan that finished after the person switched
    // Libraries marked the newly shown Library's catalog fresh (so its own
    // walk was skipped) and synced the wrong Library.
    void aScanReportsTheLibraryItScanned()
    {
        for (int index = 0; index < 1500; ++index) {
            writeFile(QDir(m_root).filePath(QStringLiteral("bulk/%1.md").arg(index)), "bulk\n");
        }
        m_library->scanSelectedLibrary();
        QVERIFY(m_library->scanning());
        m_library->selectLibrary(m_otherLibraryId);
        QTRY_COMPARE_WITH_TIMEOUT(m_library->selectedLibraryId(), m_otherLibraryId, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_library->scanning(), 20000);
        settle();
        QCOMPARE(m_catalogs, QStringList{m_libraryId});
        QVERIFY(m_semantic.contains(m_libraryId));
        QVERIFY(!m_semantic.contains(m_otherLibraryId));

        QDir(QDir(m_root).filePath(QStringLiteral("bulk"))).removeRecursively();
        m_library->selectLibrary(m_libraryId);
        QTRY_COMPARE_WITH_TIMEOUT(m_library->selectedLibraryId(), m_libraryId, 10000);
        m_library->scanSelectedLibrary();
        settle();
    }

    // Audit of 83c845b: scans never indexed, even when Preparation (which
    // indexes in the background) wasn't running, so keyword search stopped.
    void withoutPreparationAScanIndexesItself()
    {
        CoreDatabase database;
        database.open(m_directory.filePath(QStringLiteral("archivist.db")));
        auto pending = [&]() { return LibraryFiles::keywordProgress(database, m_libraryId).value(QStringLiteral("pendingFiles")).toInt(); };

        m_library->setBackgroundIndexing(true);
        writeFile(QDir(m_root).filePath(QStringLiteral("later.md")), "later\n");
        m_library->scanSelectedLibrary();
        settle();
        QCOMPARE(pending(), 1); // left for Preparation

        m_library->setBackgroundIndexing(false);
        writeFile(QDir(m_root).filePath(QStringLiteral("now.md")), "now\n");
        m_library->scanSelectedLibrary();
        settle();
        QCOMPARE(pending(), 0);
        QCOMPARE(database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'now'")).scalar().toInt(), 1);

        QFile::remove(QDir(m_root).filePath(QStringLiteral("later.md")));
        QFile::remove(QDir(m_root).filePath(QStringLiteral("now.md")));
        m_library->scanSelectedLibrary();
        settle();
        database.close();
    }

    void saveSyncsIndexAndWikiOnce()
    {
        const QString id = fileId(QStringLiteral("notes.md"));
        const QString path = QDir(m_root).filePath(QStringLiteral("notes.md"));
        QSignalSpy saved(m_library.get(), &LibraryStore::fileSaved);
        m_library->saveDocumentContent(m_libraryId, id, QStringLiteral("saved\n"), JsCompat::isoTimestamp(QFileInfo(path).lastModified()));
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 10000);
        settle();
        QCOMPARE(m_semantic, QStringList{m_libraryId});
        QCOMPARE(m_wiki, QStringList{m_libraryId});
    }

    // Vectors belong to chunk text, so a move or rename only tells the Wiki.
    void moveAndRenameTellOnlyTheWiki()
    {
        QSignalSpy moved(m_library.get(), &LibraryStore::fileMoved);
        m_library->moveFile(fileId(QStringLiteral("docs/guide.md")), QString());
        QTRY_COMPARE_WITH_TIMEOUT(moved.count(), 1, 10000);
        settle();
        QCOMPARE(m_semantic, QStringList{});
        QCOMPARE(m_wiki, QStringList{m_libraryId});

        reset();
        QSignalSpy renamed(m_library.get(), &LibraryStore::fileRenamed);
        m_library->renameFile(fileId(QStringLiteral("guide.md")), QStringLiteral("handbook.md"));
        QTRY_COMPARE_WITH_TIMEOUT(renamed.count(), 1, 10000);
        settle();
        QCOMPARE(m_semantic, QStringList{});
        QCOMPARE(m_wiki, QStringList{m_libraryId});
        QVERIFY(!fileId(QStringLiteral("handbook.md")).isEmpty());
    }

    // ChatStore reports an applied edit and an undo the same way; each
    // reloads the shown file list once and syncs the index and Wiki once.
    void aiEditAndUndoUpdateEverythingOnce()
    {
        for (const char *step : {"edit", "undo"}) {
            reset();
            emit m_chat->editTransactionSynchronized(m_libraryId);
            settle();
            QVERIFY2(m_fileLoads == 1, step);
            QVERIFY2(m_semantic == QStringList{m_libraryId}, step);
            QVERIFY2(m_wiki == QStringList{m_libraryId}, step);
        }
    }

    // An edit in a Library that isn't shown leaves the file list alone.
    void aiEditElsewhereDoesNotReloadTheFileList()
    {
        emit m_chat->editTransactionSynchronized(QStringLiteral("another-library"));
        settle();
        QCOMPARE(m_fileLoads, 0);
        QCOMPARE(m_semantic, QStringList{QStringLiteral("another-library")});
        QCOMPARE(m_wiki, QStringList{QStringLiteral("another-library")});
    }

    void chatActivityAndWikiChangesReachTheirTargets()
    {
        emit m_chat->activeRunChanged();
        QCOMPARE(m_busy, QList<bool>{false});

        Knowledge::KnowledgeService wiki;
        m_updates->watchKnowledge(wiki);
        emit wiki.knowledgeChanged(m_libraryId);
        QCOMPARE(m_semantic, QStringList{m_libraryId});
        QCOMPARE(m_wiki, QStringList{});
    }

    void cleanupTestCase()
    {
        m_core.reset();
    }
};

QTEST_MAIN(LibraryUpdatesTest)

#include "library_updates_test.moc"
