// M1 9c: LibraryStore::previewFilePathFromLibrary, through the running core.
// Rapid requests across Libraries settle on the last one (the request
// revision guard), a missing path says so, and a path outside the Library
// does nothing.
#include "App/Domains/Library/library_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace CoreValues;

class LibraryStorePreviewPathTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    QString m_libraryA;
    QString m_libraryB;
    std::unique_ptr<CoreRuntime> m_core;

    static void writeFile(const QString &root, const QString &relativePath)
    {
        const QString path = QDir(root).filePath(relativePath);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("# " + relativePath.toUtf8() + "\n");
    }

    static void catalog(CoreDatabase &database, const QString &libraryId, const QString &relativePath)
    {
        database
            .prepare(QStringLiteral(
                "INSERT INTO library_files (id, library_id, relative_path, name, extension, size_bytes, modified_at) "
                "VALUES (?, ?, ?, ?, '.md', 1, '2026-01-01T00:00:00.000Z')"
            ))
            .bind(1, newId())
            .bind(2, libraryId)
            .bind(3, relativePath)
            .bind(4, relativePath.section(QLatin1Char('/'), -1))
            .run();
    }

    QString addLibrary(CoreDatabase &database, const QString &name, const QStringList &files)
    {
        const QString root = m_directory.filePath(name);
        QDir().mkpath(root);
        const QString id = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), root}})
                               .value(QStringLiteral("library"))
                               .toMap()
                               .value(QStringLiteral("id"))
                               .toString();
        for (const QString &file : files) {
            writeFile(root, file);
            catalog(database, id, file);
        }
        return id;
    }

    static QString selectedPath(const LibraryStore &store)
    {
        return store.selectedFile().value(QStringLiteral("relativePath")).toString();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_directory.isValid());
        m_databasePath = m_directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(m_databasePath);
            database.runMigrations();
            m_libraryA = addLibrary(database, QStringLiteral("alpha"), {QStringLiteral("a.md"), QStringLiteral("sub/shared.md")});
            m_libraryB = addLibrary(database, QStringLiteral("beta"), {QStringLiteral("b.md"), QStringLiteral("sub/shared.md")});
        }
        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
    }

    void cleanupTestCase()
    {
        m_core.reset();
    }

    void rapidRequestsSettleOnTheLastLibrary()
    {
        LibraryStore store;
        store.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(store.libraries().size(), 2, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingFiles(), 10000);

        QStringList seen;
        connect(&store, &LibraryStore::selectedFileChanged, this, [&]() { seen << selectedPath(store); });

        store.previewFilePathFromLibrary(m_libraryA, QStringLiteral("a.md"));
        store.previewFilePathFromLibrary(m_libraryB, QStringLiteral("sub/shared.md"));
        store.previewFilePathFromLibrary(m_libraryA, QStringLiteral("sub/shared.md"));
        store.previewFilePathFromLibrary(m_libraryB, QStringLiteral("./sub//shared.md"));

        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingFilePreview() && !store.filePreview().isEmpty(), 10000);
        QCOMPARE(store.activeFileLibraryId(), m_libraryB);
        QCOMPARE(selectedPath(store), QStringLiteral("sub/shared.md"));
        QVERIFY(store.filePreviewError().isEmpty());
        // Only the last request was applied: a.md never became the selection.
        QVERIFY2(!seen.contains(QStringLiteral("a.md")), qPrintable(seen.join(QStringLiteral(", "))));
    }

    void aMissingPathSaysSo()
    {
        LibraryStore store;
        store.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(store.libraries().size(), 2, 10000);

        store.previewFilePathFromLibrary(m_libraryA, QStringLiteral("b.md")); // only in the other Library
        QTRY_COMPARE_WITH_TIMEOUT(store.filePreviewError(), QStringLiteral("The requested file is not cataloged in this Library."), 10000);
        QVERIFY(!store.loadingFilePreview());

        store.previewFilePathFromLibrary(m_libraryA, QStringLiteral("A.md")); // case is kept
        QTRY_VERIFY_WITH_TIMEOUT(!store.loadingFilePreview(), 10000);
        QCOMPARE(store.filePreviewError(), QStringLiteral("The requested file is not cataloged in this Library."));

        // A later good request clears the error.
        store.previewFilePathFromLibrary(m_libraryA, QStringLiteral("a.md"));
        QTRY_COMPARE_WITH_TIMEOUT(selectedPath(store), QStringLiteral("a.md"), 10000);
        QVERIFY(store.filePreviewError().isEmpty());
    }

    void pathsOutsideTheLibraryDoNothing()
    {
        LibraryStore store;
        store.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(store.libraries().size(), 2, 10000);
        QSignalSpy loading(&store, &LibraryStore::loadingFilePreviewChanged);

        for (const QString &bad : {QString(), QStringLiteral(".."), QStringLiteral("../beta/b.md"), QStringLiteral("/etc/hosts")}) {
            store.previewFilePathFromLibrary(m_libraryA, bad);
        }
        store.previewFilePathFromLibrary(QStringLiteral("not-a-library"), QStringLiteral("a.md"));
        QTest::qWait(100);
        QCOMPARE(loading.count(), 0);
        QVERIFY(store.filePreviewError().isEmpty());
    }
};

QTEST_MAIN(LibraryStorePreviewPathTest)
#include "library_store_preview_path_test.moc"
