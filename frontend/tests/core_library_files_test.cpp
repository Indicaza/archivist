#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Libraries/library_text_chunker.h"
#include "Core/Support/core_values.h"
#include "Core/core_error.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <filesystem>
#include <thread>
#include <system_error>

using namespace CoreValues;

class CoreLibraryFilesTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_root;
    QString m_libraryId;

    void writeFile(const QString &relativePath, const QByteArray &content)
    {
        const QString path = QDir(m_root).filePath(relativePath);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QVariantMap fileNamed(const QVariantList &files, const QString &relativePath)
    {
        for (const QVariant &value : files) {
            if (value.toMap().value(QStringLiteral("relativePath")).toString() == relativePath) {
                return value.toMap();
            }
        }

        return {};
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

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_root = m_directory.filePath(newId());
        QDir().mkpath(m_root);
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();

        writeFile(QStringLiteral("README.md"), "# Archivist\n\nLocal first.\n");
        writeFile(QStringLiteral("src/main.cpp"), "int main() {\r\n  return 0;\r\n}\r\n");
        writeFile(QStringLiteral("src/empty.txt"), "   \n");
        writeFile(QStringLiteral("notes/.hidden.md"), "hidden but cataloged\n");
        writeFile(QStringLiteral("node_modules/pkg/index.js"), "ignored\n");
        writeFile(QStringLiteral("build/out.txt"), "ignored\n");
        writeFile(QStringLiteral(".DS_Store"), "x");
        writeFile(QStringLiteral("setup.exe"), "MZ");
        writeFile(QStringLiteral("image.png"), QByteArray("\x89PNG\0\0", 6));
        writeFile(QStringLiteral("binary.txt"), QByteArray("a\0b", 3));
        writeFile(QStringLiteral("Tool.app/Contents/Info.plist"), "<plist/>");
        writeFile(QStringLiteral("Photos.photoslibrary/originals/a.jpg"), "jpg");
        writeFile(QStringLiteral("Photos.photoslibrary/database/db.sqlite"), "db");
        // A real symbolic link: on Windows QFile::link makes a shell
        // shortcut instead, an ordinary file named link.md. Windows refuses
        // symlinks without Developer Mode or elevation; then there is simply
        // no link.md, which the scan must not list either way.
        std::error_code linkError;
        std::filesystem::create_symlink(
            QDir(m_root).filePath(QStringLiteral("README.md")).toStdWString(),
            QDir(m_root).filePath(QStringLiteral("link.md")).toStdWString(),
            linkError
        );
#ifndef Q_OS_WIN
        QVERIFY2(!linkError, linkError.message().c_str());
#endif

        m_libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), m_root}})
                          .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
    }

    void cleanup()
    {
        m_database.close();
    }

    void chunksMatchTheNodeIndexer()
    {
        QFile file(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/library_chunks.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray cases = QJsonDocument::fromJson(file.readAll()).array();
        QVERIFY(cases.size() > 50);
        int caseIndex = 0;

        for (const QJsonValue &value : cases) {
            const QJsonObject testCase = value.toObject();
            const QJsonArray expected = testCase.value(QStringLiteral("chunks")).toArray();
            const QString fileId = expected.isEmpty()
                ? QStringLiteral("unused")
                : expected.first().toObject().value(QStringLiteral("libraryFileId")).toString();
            const auto chunks = LibraryTextChunker::chunk(
                QStringLiteral("lib-1"),
                fileId,
                testCase.value(QStringLiteral("extension")).toString(),
                testCase.value(QStringLiteral("content")).toString()
            );

            QVERIFY2(chunks.size() == expected.size(), qPrintable(QStringLiteral("case %1").arg(caseIndex)));

            for (qsizetype index = 0; index < chunks.size(); ++index) {
                const QJsonObject want = expected.at(index).toObject();
                const auto &got = chunks.at(index);
                QCOMPARE(got.startLine, want.value(QStringLiteral("startLine")).toInt());
                QCOMPARE(got.endLine, want.value(QStringLiteral("endLine")).toInt());
                QCOMPARE(got.ordinal, want.value(QStringLiteral("ordinal")).toInt());
                QCOMPARE(got.estimatedTokens, want.value(QStringLiteral("estimatedTokens")).toInt());
                QCOMPARE(got.contentHash, want.value(QStringLiteral("contentHash")).toString());
                QCOMPARE(got.id, want.value(QStringLiteral("id")).toString());
            }

            ++caseIndex;
        }
    }

    void scansCatalogsAndIndexes()
    {
        const QVariantMap result = LibraryFiles::scan(m_database, m_libraryId);
        const QVariantList files = result.value(QStringLiteral("files")).toList();
        QStringList paths;

        for (const QVariant &value : files) {
            paths.append(value.toMap().value(QStringLiteral("relativePath")).toString());
        }

        QCOMPARE(
            paths,
            (QStringList{
                QStringLiteral("binary.txt"),
                QStringLiteral("image.png"),
                QStringLiteral("notes/.hidden.md"),
                QStringLiteral("Photos.photoslibrary/originals/a.jpg"),
                QStringLiteral("README.md"),
                QStringLiteral("src/empty.txt"),
                QStringLiteral("src/main.cpp"),
            })
        );

        const QVariantMap scan = result.value(QStringLiteral("scan")).toMap();
        QCOMPARE(scan.value(QStringLiteral("status")).toString(), QStringLiteral("complete"));
        QCOMPARE(scan.value(QStringLiteral("catalogedFileCount")).toInt(), 7);
        QCOMPARE(scan.value(QStringLiteral("discoveredFileCount")).toInt(), 7);
        // link.md, .DS_Store, setup.exe, node_modules, build, Tool.app.
        // Windows without Developer Mode or elevation makes no link.md (see
        // init), so there is one fewer entry to ignore.
        const bool linkExists = QFileInfo(QDir(m_root).filePath(QStringLiteral("link.md"))).isSymLink();
        QCOMPARE(scan.value(QStringLiteral("ignoredEntryCount")).toInt(), linkExists ? 6 : 5);

        const QVariantMap readme = fileNamed(files, QStringLiteral("README.md"));
        QCOMPARE(readme.value(QStringLiteral("extension")).toString(), QStringLiteral(".md"));
        QCOMPARE(readme.value(QStringLiteral("status")).toString(), QStringLiteral("available"));
        QVERIFY(readme.value(QStringLiteral("modifiedAt")).toString().endsWith(QLatin1Char('Z')));

        const QVariantMap index = result.value(QStringLiteral("index")).toMap();
        QCOMPARE(index.value(QStringLiteral("processedFileCount")).toInt(), 5);
        QCOMPARE(index.value(QStringLiteral("indexedFileCount")).toInt(), 3);
        QCOMPARE(index.value(QStringLiteral("emptyFileCount")).toInt(), 1);
        QCOMPARE(index.value(QStringLiteral("failedFileCount")).toInt(), 1);
        QCOMPARE(
            index.value(QStringLiteral("issues")).toList().first().toMap().value(QStringLiteral("message")).toString(),
            QStringLiteral("This file appears to be binary.")
        );

        // Full-text search sees the indexed chunks through the FTS triggers.
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'Archivist'"))
                .scalar()
                .toInt(),
            1
        );

        // A second scan reuses unchanged documents.
        const QVariantMap again = LibraryFiles::scan(m_database, m_libraryId).value(QStringLiteral("index")).toMap();
        QCOMPARE(again.value(QStringLiteral("unchangedFileCount")).toInt(), 4);
        QCOMPARE(again.value(QStringLiteral("indexedFileCount")).toInt(), 0);

        // Deleted files are marked missing.
        QVERIFY(QFile::remove(QDir(m_root).filePath(QStringLiteral("src/main.cpp"))));
        const QVariantList afterDelete = LibraryFiles::scan(m_database, m_libraryId).value(QStringLiteral("files")).toList();
        QCOMPARE(fileNamed(afterDelete, QStringLiteral("src/main.cpp")).value(QStringLiteral("status")).toString(), QStringLiteral("missing"));
    }

    // Preparation: a catalog-only scan lists every file at once, and keyword
    // indexing catches up in bounded steps that reuse unchanged documents.
    void catalogFirstThenIndexesInSteps()
    {
        const QVariantMap result = LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        QCOMPARE(result.value(QStringLiteral("files")).toList().size(), 7);
        QVERIFY(result.value(QStringLiteral("index")).toMap().isEmpty());
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_documents")).scalar().toInt(), 0);

        // binary.txt, README.md, notes/.hidden.md, src/empty.txt, src/main.cpp.
        QVariantMap progress = LibraryFiles::keywordProgress(m_database, m_libraryId);
        QCOMPARE(progress.value(QStringLiteral("textFiles")).toInt(), 5);
        QCOMPARE(progress.value(QStringLiteral("pendingFiles")).toInt(), 5);

        QVariantMap step = LibraryFiles::indexPending(m_database, m_libraryId, 2);
        QCOMPARE(step.value(QStringLiteral("processedFileCount")).toInt(), 2);
        QCOMPARE(step.value(QStringLiteral("remaining")).toInt(), 3);

        step = LibraryFiles::indexPending(m_database, m_libraryId, 100);
        QCOMPARE(step.value(QStringLiteral("remaining")).toInt(), 0);
        progress = LibraryFiles::keywordProgress(m_database, m_libraryId);
        QCOMPARE(progress.value(QStringLiteral("pendingFiles")).toInt(), 0);
        // The binary file failed; it is not retried until it changes.
        QCOMPARE(progress.value(QStringLiteral("failedFiles")).toInt(), 1);
        QCOMPARE(LibraryFiles::indexPending(m_database, m_libraryId, 100).value(QStringLiteral("processedFileCount")).toInt(), 0);
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'Archivist'"))
                .scalar()
                .toInt(),
            1
        );

        // An edit makes exactly that file pending again.
        writeFile(QStringLiteral("README.md"), "# Archivist\n\nLocal first, now with background preparation.\n");
        LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        QCOMPARE(LibraryFiles::keywordProgress(m_database, m_libraryId).value(QStringLiteral("pendingFiles")).toInt(), 1);
        step = LibraryFiles::indexPending(m_database, m_libraryId, 100);
        QCOMPARE(step.value(QStringLiteral("indexedFileCount")).toInt(), 1);
        QCOMPARE(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'background'"))
                .scalar()
                .toInt(),
            1
        );

        // A deleted file leaves the pending set.
        QVERIFY(QFile::remove(QDir(m_root).filePath(QStringLiteral("src/main.cpp"))));
        LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        LibraryFiles::indexPending(m_database, m_libraryId, 100);
        QCOMPARE(LibraryFiles::keywordProgress(m_database, m_libraryId).value(QStringLiteral("pendingFiles")).toInt(), 0);
    }

    // Audit of 83c845b: every indexing step and every idle check read the
    // whole catalog into C++ to find a few text files, so a Library of
    // photos made each small batch cost a full walk of the catalog.
    void keywordIndexingFiltersTheCatalogInSql()
    {
        writeFile(QStringLiteral("Makefile"), "all:\n\techo make\n");
        writeFile(QStringLiteral("docs/UPPER.MD"), "# Upper\n");
        LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        const int before = LibraryFiles::keywordProgress(m_database, m_libraryId).value(QStringLiteral("textFiles")).toInt();
        QCOMPARE(before, 7); // the 5 above, the Makefile and the upper-case .MD

        m_database.transaction([&]() {
            auto insert = m_database.prepare(QStringLiteral(
                "INSERT INTO library_files (id, library_id, relative_path, name, extension, size_bytes, modified_at) VALUES (?, ?, ?, ?, '.jpg', 1, '2026-01-01T00:00:00.000Z')"));
            for (int index = 0; index < 60000; ++index) {
                const QString name = QStringLiteral("photo-%1.jpg").arg(index);
                insert.bind(1, QStringLiteral("photo-%1").arg(index)).bind(2, m_libraryId).bind(3, QStringLiteral("photos/") + name).bind(4, name).run();
                insert.reset();
            }
        });
        QCOMPARE(LibraryFiles::keywordProgress(m_database, m_libraryId).value(QStringLiteral("textFiles")).toInt(), before);
        QVERIFY(LibraryFiles::hasPendingKeyword(m_database, m_libraryId));

        // Indexing in steps of 2 the way Preparation does, then idle checks.
        QElapsedTimer timer;
        timer.start();
        int steps = 0;
        while (LibraryFiles::hasPendingKeyword(m_database, m_libraryId)) {
            const QVariantMap step = LibraryFiles::indexPending(m_database, m_libraryId, 2);
            QVERIFY(step.value(QStringLiteral("processedFileCount")).toInt() > 0);
            QVERIFY(++steps < 10);
        }
        for (int check = 0; check < 20; ++check) {
            QVERIFY(!LibraryFiles::hasPendingKeyword(m_database, m_libraryId));
            (void)LibraryFiles::keywordProgress(m_database, m_libraryId);
        }
        const qint64 elapsed = timer.elapsed();
        qInfo().noquote() << QStringLiteral("PERF %1 steps and 20 idle checks over a 60,000-file catalog: %2 ms").arg(steps).arg(elapsed);
        QCOMPARE(steps, 4);
        QVERIFY2(elapsed < 2500, qPrintable(QString::number(elapsed)));

        const QVariantMap progress = LibraryFiles::keywordProgress(m_database, m_libraryId);
        QCOMPARE(progress.value(QStringLiteral("pendingFiles")).toInt(), 0);
        QCOMPARE(progress.value(QStringLiteral("indexedFiles")).toInt() + progress.value(QStringLiteral("failedFiles")).toInt(), before);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'make'")).scalar().toInt(), 1);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'upper'")).scalar().toInt(), 1);
    }

    // Zach's crash (Dec 31 2026): another connection held the write lock
    // while files were indexed, and each file was marked failed for good.
    void aLockedDatabaseNeverMarksFilesFailed()
    {
        // Text files only, so the first file's indexing is what meets the lock.
        QVERIFY(QFile::remove(QDir(m_root).filePath(QStringLiteral("binary.txt"))));
        LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        // The lock outlasts the wait for indexing a file (200 ms) but not
        // the wait that follows for recording the outcome.
        std::atomic<bool> locked{false};
        std::thread holder([&]() {
            CoreDatabase other;
            other.open(m_database.path());
            other.exec(QStringLiteral("BEGIN IMMEDIATE"));
            locked = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            other.exec(QStringLiteral("ROLLBACK"));
        });
        while (!locked) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        m_database.setBusyTimeout(200);

        bool busy = false;
        try {
            LibraryFiles::indexPending(m_database, m_libraryId, 100);
        } catch (const std::exception &error) {
            busy = CoreDatabase::isBusy(error);
        }

        holder.join();
        QVERIFY(busy);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_documents WHERE status = 'failed'")).scalar().toInt(), 0);

        // Files an earlier version marked failed because of the lock are
        // indexed again.
        const QVariantMap readme = *m_database.prepare(QStringLiteral("SELECT id, modified_at, size_bytes FROM library_files WHERE relative_path = 'README.md'")).one();
        LibraryFileRepository::markTextDocument(m_database, readme.value(QStringLiteral("id")).toString(), m_libraryId, QStringLiteral("failed"),
                                                readme.value(QStringLiteral("modified_at")).toString(), readme.value(QStringLiteral("size_bytes")).toLongLong(),
                                                QStringLiteral("SQLite exec failed (5): database is locked · BEGIN IMMEDIATE"));

        // Once the lock is gone everything is indexed.
        m_database.setBusyTimeout(CoreDatabase::defaultBusyTimeoutMs);
        QCOMPARE(LibraryFiles::indexPending(m_database, m_libraryId, 100).value(QStringLiteral("remaining")).toInt(), 0);
        QCOMPARE(LibraryFiles::keywordProgress(m_database, m_libraryId).value(QStringLiteral("failedFiles")).toInt(), 0);
    }

    // Re-indexing one file read the whole keyword index once per deleted
    // chunk (an UNINDEXED FTS column); in Zach's profile that held the write
    // lock for 79 s (Dec 31 2026). Migration 45 deletes by rowid.
    void replacingAFilesChunksDoesNotReadTheWholeIndex()
    {
        LibraryFiles::scan(m_database, m_libraryId, {.index = false});
        const QString big = m_database.prepare(QStringLiteral("SELECT id FROM library_files WHERE relative_path = 'README.md'")).scalar().toString();
        const QString small = m_database.prepare(QStringLiteral("SELECT id FROM library_files WHERE relative_path = 'src/main.cpp'")).scalar().toString();
        auto insert = [&](const QString &fileId, int count, const QString &prefix) {
            m_database.transaction([&]() {
                LibraryFileRepository::markTextDocument(m_database, fileId, m_libraryId, QStringLiteral("indexed"), QString(), 0, QString());
                auto statement = m_database.prepare(QStringLiteral(
                    "INSERT INTO library_chunks (id, library_file_id, library_id, ordinal, start_line, end_line, content, estimated_tokens, content_hash) "
                    "VALUES (?, ?, ?, ?, 1, 1, ?, 10, ?)"));
                for (int index = 0; index < count; ++index) {
                    statement.bind(1, prefix + QString::number(index)).bind(2, fileId).bind(3, m_libraryId).bind(4, index)
                        .bind(5, QStringLiteral("passage %1 about archives and keyword search with some more words to index").arg(index))
                        .bind(6, prefix + QString::number(index)).run();
                    statement.reset();
                }
            });
        };
        insert(big, 40000, QStringLiteral("big-"));
        insert(small, 2000, QStringLiteral("small-"));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search")).scalar().toInt(), 42000);

        QElapsedTimer timer;
        timer.start();
        m_database.transaction([&]() { m_database.prepare(QStringLiteral("DELETE FROM library_chunks WHERE library_file_id = ?")).bind(1, small).run(); });
        const qint64 elapsed = timer.elapsed();
        qInfo().noquote() << QStringLiteral("PERF deleting 2000 of 42000 chunks: %1 ms").arg(elapsed);
        QVERIFY2(elapsed < 3000, qPrintable(QString::number(elapsed)));

        // Exactly that file's search rows went; the rest still match.
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search")).scalar().toInt(), 40000);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_file_id = ?")).bind(1, small).scalar().toInt(), 0);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'archives'")).scalar().toInt(), 40000);

        // An edited chunk replaces its own row only.
        m_database.prepare(QStringLiteral("UPDATE library_chunks SET content = 'changed zebra text' WHERE id = 'big-7'")).run();
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT chunk_id FROM library_chunk_search WHERE library_chunk_search MATCH 'zebra'")).scalar().toString(), QStringLiteral("big-7"));
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search")).scalar().toInt(), 40000);
    }

    // A crash during a scan left it "running", and every later scan of the
    // Library was refused as "already being scanned".
    void aScanCutOffByACrashDoesNotBlockTheNext()
    {
        m_database.prepare(QStringLiteral("INSERT INTO library_scans (id, library_id, status, started_at) VALUES (?, ?, 'running', '2026-01-01T00:00:00.000Z')"))
            .bind(1, newId())
            .bind(2, m_libraryId)
            .run();
        QCOMPARE(LibraryFiles::scan(m_database, m_libraryId, {.index = false}).value(QStringLiteral("files")).toList().size(), 7);

        // At start-up every scan still running is from an earlier session.
        m_database.prepare(QStringLiteral("INSERT INTO library_scans (id, library_id, status) VALUES (?, ?, 'running')")).bind(1, newId()).bind(2, m_libraryId).run();
        QCOMPARE(LibraryFileRepository::closeInterruptedScans(m_database), 1);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_scans WHERE status = 'running'")).scalar().toInt(), 0);
    }

    // A large Library's scan is written in short transactions, so another
    // connection that waits a little never gives up on the lock.
    void aLargeScanLetsOtherWritersIn()
    {
        const QString big = m_directory.filePath(QStringLiteral("big"));
        for (int folder = 0; folder < 60; ++folder) {
            QDir().mkpath(QDir(big).filePath(QStringLiteral("d%1").arg(folder)));
            for (int file = 0; file < 500; ++file) {
                QFile out(QDir(big).filePath(QStringLiteral("d%1/n%2.md").arg(folder).arg(file)));
                QVERIFY(out.open(QIODevice::WriteOnly));
                out.write("note\n");
            }
        }
        const QString libraryId = LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), big}})
                                    .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();

        std::atomic<bool> done{false};
        std::atomic<int> writes{0};
        std::atomic<int> refused{0};
        std::atomic<qint64> longestWaitMs{0};
        std::thread writer([&]() {
            CoreDatabase other;
            other.open(m_database.path());
            // What the interface's connection waits before it fails.
            other.setBusyTimeout(CoreDatabase::defaultBusyTimeoutMs);
            while (!done) {
                QElapsedTimer wait;
                wait.start();
                try {
                    other.transaction([&]() { other.exec(QStringLiteral("UPDATE libraries SET updated_at = updated_at WHERE id = 'none'")); });
                    ++writes;
                } catch (const std::exception &) {
                    ++refused;
                }
                longestWaitMs = std::max<qint64>(longestWaitMs, wait.elapsed());
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });

        QElapsedTimer timer;
        timer.start();
        QVariantMap result;
        QString failure;
        try {
            result = LibraryFiles::scan(m_database, libraryId, {.index = false});
        } catch (const std::exception &error) {
            failure = QString::fromUtf8(error.what());
        }
        const qint64 elapsed = timer.elapsed();
        done = true;
        writer.join();
        QVERIFY2(failure.isEmpty(), qPrintable(failure));

        QCOMPARE(result.value(QStringLiteral("files")).toList().size(), 30000);
        qInfo().noquote() << QStringLiteral("PERF scan of 30000 files: %1 ms, %2 other writes, %3 refused, longest wait %4 ms")
                                 .arg(elapsed).arg(writes.load()).arg(refused.load()).arg(longestWaitMs.load());
        QCOMPARE(refused.load(), 0);
        QVERIFY(writes.load() > 0);
        // The longest wait is reported, not asserted: it depends on the
        // machine and its load (18 ms idle on Linux, 1.4 s on a Mac running
        // 16 test programs at once). What matters is that no one gives up.

        // A rescan of an unchanged Library (what opening it does) writes no
        // file rows, so it can't hold the lock at all. Before, every rescan
        // rewrote every row in one transaction.
        const QString lastWrite = m_database.prepare(QStringLiteral("SELECT MAX(updated_at) FROM library_files WHERE library_id = ?")).bind(1, libraryId).scalar().toString();
        QTest::qWait(5);
        LibraryFiles::scan(m_database, libraryId, {.index = false});
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT MAX(updated_at) FROM library_files WHERE library_id = ?")).bind(1, libraryId).scalar().toString(), lastWrite);

        // Files gone since the last scan are still marked missing.
        QVERIFY(QDir(QDir(big).filePath(QStringLiteral("d0"))).removeRecursively());
        LibraryFiles::scan(m_database, libraryId, {.index = false});
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_files WHERE library_id = ? AND status = 'missing'")).bind(1, libraryId).scalar().toInt(), 500);
    }

    void readsTextAndListsDirectories()
    {
        const QVariantList files = LibraryFiles::scan(m_database, m_libraryId).value(QStringLiteral("files")).toList();
        const QString mainId = fileNamed(files, QStringLiteral("src/main.cpp")).value(QStringLiteral("id")).toString();
        const QVariantMap preview = LibraryFiles::readText(m_database, m_libraryId, mainId);
        QCOMPARE(preview.value(QStringLiteral("content")).toString(), QStringLiteral("int main() {\r\n  return 0;\r\n}\r\n"));
        QCOMPARE(preview.value(QStringLiteral("lineCount")).toInt(), 4);
        QCOMPARE(preview.value(QStringLiteral("encoding")).toString(), QStringLiteral("utf-8"));

        const QString imageId = fileNamed(files, QStringLiteral("image.png")).value(QStringLiteral("id")).toString();
        QCOMPARE(
            errorFrom([&] { (void)LibraryFiles::readText(m_database, m_libraryId, imageId); }),
            QStringLiteral("This file type is not supported for text preview.")
        );

        QCOMPARE(
            LibraryFiles::directories(m_database, m_libraryId),
            (QStringList{QStringLiteral("notes"), QStringLiteral("src")})
        );

        const QVariantMap catalog = LibraryFiles::catalogWithDirectories(m_database, m_libraryId);
        QCOMPARE(catalog.value(QStringLiteral("files")).toList().size(), 7);
        QCOMPARE(catalog.value(QStringLiteral("directories")).toList().size(), 2);
        QVERIFY(!isNullish(catalog.value(QStringLiteral("latestScan"))));
    }

    void reportsGitStatus()
    {
        const QVariantMap notRepository = LibraryFiles::gitStatus(m_database, m_libraryId);
        QCOMPARE(notRepository.value(QStringLiteral("repository")).toBool(), false);

        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QSKIP("git is not installed");
        }

        auto git = [&](const QStringList &arguments) {
            QProcess process;
            process.setWorkingDirectory(m_root);
            process.start(QStringLiteral("git"), arguments);
            QVERIFY(process.waitForFinished(10000));
        };

        git({QStringLiteral("init"), QStringLiteral("-q")});
        git({QStringLiteral("-c"), QStringLiteral("user.email=t@t"), QStringLiteral("-c"), QStringLiteral("user.name=t"),
             QStringLiteral("add"), QStringLiteral("README.md")});
        git({QStringLiteral("-c"), QStringLiteral("user.email=t@t"), QStringLiteral("-c"), QStringLiteral("user.name=t"),
             QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("init")});
        writeFile(QStringLiteral("README.md"), "# Changed\n");

        const QVariantMap status = LibraryFiles::gitStatus(m_database, m_libraryId);
        QVERIFY(status.value(QStringLiteral("repository")).toBool());
        QVERIFY(status.value(QStringLiteral("dirty")).toBool());
        QCOMPARE(status.value(QStringLiteral("counts")).toMap().value(QStringLiteral("modified")).toInt(), 1);
        QVERIFY(status.value(QStringLiteral("counts")).toMap().value(QStringLiteral("untracked")).toInt() > 0);

        bool sawReadme = false;

        for (const QVariant &value : status.value(QStringLiteral("entries")).toList()) {
            const QVariantMap entry = value.toMap();

            if (entry.value(QStringLiteral("path")).toString() == QStringLiteral("README.md")) {
                sawReadme = true;
                QCOMPARE(entry.value(QStringLiteral("status")).toString(), QStringLiteral("modified"));
                QCOMPARE(entry.value(QStringLiteral("worktreeStatus")).toString(), QStringLiteral("M"));
            }
        }

        QVERIFY(sawReadme);
    }
};

QTEST_GUILESS_MAIN(CoreLibraryFilesTest)
#include "core_library_files_test.moc"
