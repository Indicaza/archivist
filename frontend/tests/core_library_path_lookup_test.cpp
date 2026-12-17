// M1 9c: opening a Library file by path (LibraryStore::previewFilePathFromLibrary)
// uses the (library_id, relative_path) index instead of loading the whole
// catalog. Each case is checked against the old full-catalog comparison, so
// case, separator and Unicode behaviour stay exactly as they were.
#include "Core/Domains/Libraries/library_file_repository.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/core_values.h"

#include <QDir>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <limits>

using namespace CoreValues;

namespace
{
// The lookup as LibraryStore did it before 9c: every row, cleaned, compared.
std::optional<QVariantMap> fullCatalogLookup(CoreDatabase &database, const QString &libraryId, const QString &cleanedPath)
{
    for (const QVariant &value : LibraryFileRepository::files(database, libraryId)) {
        const QVariantMap candidate = value.toMap();
        const QString candidatePath = QDir::fromNativeSeparators(
            QDir::cleanPath(candidate.value(QStringLiteral("relativePath")).toString())
        );
        if (candidatePath == cleanedPath) {
            return candidate;
        }
    }
    return std::nullopt;
}

QString idOf(const std::optional<QVariantMap> &file)
{
    return file ? file->value(QStringLiteral("id")).toString() : QStringLiteral("<none>");
}
}

class CoreLibraryPathLookupTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    CoreDatabase m_database;
    QString m_libraryId;
    QString m_otherLibraryId;

    QString addLibrary()
    {
        const QString root = m_directory.filePath(newId());
        QDir().mkpath(root);
        return LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), root}})
            .value(QStringLiteral("library"))
            .toMap()
            .value(QStringLiteral("id"))
            .toString();
    }

    // Rows are written directly, the way any catalog might hold them.
    QString addFile(const QString &libraryId, const QString &relativePath)
    {
        const QString id = newId();
        m_database
            .prepare(QStringLiteral(
                "INSERT INTO library_files (id, library_id, relative_path, name, extension, size_bytes, modified_at) "
                "VALUES (?, ?, ?, ?, '.md', 1, '2026-01-01T00:00:00.000Z')"
            ))
            .bind(1, id)
            .bind(2, libraryId)
            .bind(3, relativePath)
            .bind(4, relativePath.section(QLatin1Char('/'), -1))
            .run();
        return id;
    }

    void compareWithFullCatalog(const QString &request)
    {
        const QString cleaned = LibraryFileRepository::requestedPath(request);
        const auto indexed = LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, cleaned);
        const auto scanned = cleaned.isEmpty() ? std::nullopt : fullCatalogLookup(m_database, m_libraryId, cleaned);
        QCOMPARE(idOf(indexed), idOf(scanned));
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_database.close();
        m_database.open(m_directory.filePath(newId() + QStringLiteral(".db")));
        m_database.runMigrations();
        m_libraryId = addLibrary();
        m_otherLibraryId = addLibrary();
    }

    void requestedPathRejectsPathsOutsideTheLibrary()
    {
        for (const QString &bad : {QString(), QStringLiteral("."), QStringLiteral(".."), QStringLiteral("../secret.md"),
                                   QStringLiteral("notes/../../secret.md"), QStringLiteral("/etc/passwd")}) {
            QVERIFY2(LibraryFileRepository::requestedPath(bad).isEmpty(), qPrintable(bad));
        }
        QCOMPARE(LibraryFileRepository::requestedPath(QStringLiteral("./notes//a.md")), QStringLiteral("notes/a.md"));
        QCOMPARE(LibraryFileRepository::requestedPath(QStringLiteral("notes/sub/../a.md")), QStringLiteral("notes/a.md"));
        QCOMPARE(LibraryFileRepository::requestedPath(QStringLiteral("notes/a.md/")), QStringLiteral("notes/a.md"));
    }

    void findsTheSameFileAsTheFullCatalogScan()
    {
        const QString plain = addFile(m_libraryId, QStringLiteral("notes/a.md"));
        const QString upper = addFile(m_libraryId, QStringLiteral("Notes/A.md"));
        const QString nfc = addFile(m_libraryId, QStringLiteral("caf\u00e9.md"));
        addFile(m_libraryId, QStringLiteral("deep/x/y/z.md"));
        // The same path in another Library is never returned.
        addFile(m_otherLibraryId, QStringLiteral("only-elsewhere.md"));

        const QStringList requests{
            QStringLiteral("notes/a.md"),
            QStringLiteral("./notes/a.md"),
            QStringLiteral("notes//a.md"),
            QStringLiteral("notes/sub/../a.md"),
            QStringLiteral("Notes/A.md"),
            QStringLiteral("NOTES/a.md"),            // case is kept: no match
            QStringLiteral("caf\u00e9.md"),          // NFC
            QStringLiteral("cafe\u0301.md"),         // NFD: a different path, as before
            QStringLiteral("notes\\a.md"),           // a separator on Windows only
            QStringLiteral("deep/x/y/z.md"),
            QStringLiteral("missing.md"),
            QStringLiteral("only-elsewhere.md"),
        };
        for (const QString &request : requests) {
            compareWithFullCatalog(request);
            if (QTest::currentTestFailed()) {
                qWarning().noquote() << "request:" << request;
                return;
            }
        }

        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("notes/a.md"))), plain);
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("Notes/A.md"))), upper);
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("caf\u00e9.md"))), nfc);
        QVERIFY(!LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("cafe\u0301.md")));
        QVERIFY(!LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("missing.md")));
        QVERIFY(!LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("only-elsewhere.md")));
#if defined(Q_OS_WIN)
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, LibraryFileRepository::requestedPath(QStringLiteral("notes\\a.md")))), plain);
#else
        QVERIFY(!LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, LibraryFileRepository::requestedPath(QStringLiteral("notes\\a.md"))));
#endif
    }

    void rowsStoredWithUncleanPathsStillMatch()
    {
        // Not written by today's scanner, but an older catalog could hold them.
        const QString doubled = addFile(m_libraryId, QStringLiteral("docs//b.md"));
        const QString dotted = addFile(m_libraryId, QStringLiteral("./c.md"));
        const QString backslashed = addFile(m_libraryId, QStringLiteral("win\\d.md"));

        for (const QString &request : {QStringLiteral("docs/b.md"), QStringLiteral("c.md"), QStringLiteral("win/d.md"),
                                       QStringLiteral("win\\d.md")}) {
            compareWithFullCatalog(request);
        }
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("docs/b.md"))), doubled);
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("c.md"))), dotted);
#if defined(Q_OS_WIN)
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("win/d.md"))), backslashed);
#else
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("win\\d.md"))), backslashed);
#endif
    }

    void usesTheIndexAndIsFasterOnALargeCatalog()
    {
        const auto plan = m_database
                              .prepare(QStringLiteral(
                                  "EXPLAIN QUERY PLAN SELECT id FROM library_files WHERE library_id = ? AND relative_path = ?"
                              ))
                              .bind(1, m_libraryId)
                              .bind(2, QStringLiteral("x"))
                              .all();
        QStringList details;
        for (const QVariantMap &row : plan) {
            details << row.value(QStringLiteral("detail")).toString();
        }
        qInfo().noquote() << "Query plan:" << details.join(QStringLiteral(" | "));
        QVERIFY2(details.join(QLatin1Char(' ')).contains(QStringLiteral("USING INDEX")), qPrintable(details.join(QLatin1Char(' '))));

        constexpr int fileCount = 50000;
        m_database.transaction([&]() {
            for (int index = 0; index < fileCount; ++index) {
                addFile(m_libraryId, QStringLiteral("area-%1/folder-%2/note-%3.md").arg(index % 40).arg(index % 700).arg(index));
            }
        });
        const QString target = QStringLiteral("area-%1/folder-%2/note-%3.md").arg(31).arg(31071 % 700).arg(31071);

        // The fastest of a few runs, so a cold cache or a checkpoint doesn't
        // decide it. The full-catalog version takes about a second, so it
        // runs twice.
        auto time = [](auto &&work, int runs = 5) {
            qint64 best = std::numeric_limits<qint64>::max();
            for (int run = 0; run < runs; ++run) {
                QElapsedTimer timer;
                timer.start();
                work();
                best = std::min(best, timer.nsecsElapsed() / 1000);
            }
            return best;
        };
        const qint64 scanHit = time([&] { QVERIFY(fullCatalogLookup(m_database, m_libraryId, target)); }, 2);
        const qint64 indexHit = time([&] { QVERIFY(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, target)); });
        const qint64 scanMiss = time([&] { QVERIFY(!fullCatalogLookup(m_database, m_libraryId, QStringLiteral("nope.md"))); }, 2);
        const qint64 indexMiss = time([&] { QVERIFY(!LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, QStringLiteral("nope.md"))); });
        qInfo().noquote() << QStringLiteral("%1 files: found by full catalog %2 us, by index %3 us; missing by full catalog %4 us, by index %5 us")
                                 .arg(fileCount).arg(scanHit).arg(indexHit).arg(scanMiss).arg(indexMiss);
        QCOMPARE(idOf(LibraryFileRepository::fileForRequestedPath(m_database, m_libraryId, target)),
                 idOf(fullCatalogLookup(m_database, m_libraryId, target)));
        // Generous: the indexed path does far less work, whatever the machine.
        QVERIFY2(indexHit * 5 < scanHit, "the indexed lookup should be much faster than loading the catalog");
        QVERIFY2(indexMiss * 2 < scanMiss, "a missing file should not cost a full catalog load");
    }
};

QTEST_GUILESS_MAIN(CoreLibraryPathLookupTest)
#include "core_library_path_lookup_test.moc"
