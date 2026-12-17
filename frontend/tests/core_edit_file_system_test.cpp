#include "Core/Domains/AI/edit_file_system.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

// The contract every EditFileSystem implementation keeps (M1 4b/4c): each
// call does what it says or throws and leaves the files as they were.
class EditFileSystemTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;

    QString path(const QString &name) const { return m_directory.filePath(name); }

    static QByteArray read(const QString &file)
    {
        QFile handle(file);
        return handle.open(QIODevice::ReadOnly) ? handle.readAll() : QByteArray("<missing>");
    }

    static void write(const QString &file, const QByteArray &content)
    {
        QFile handle(file);
        QVERIFY(handle.open(QIODevice::WriteOnly | QIODevice::Truncate));
        handle.write(content);
    }

    template<typename Work>
    static EditFileSystem::Error errorFrom(Work &&work)
    {
        try {
            work();
        } catch (const EditFileSystem::Error &error) {
            return error;
        }
        return EditFileSystem::Error(EditFileSystem::Code::Other, QStringLiteral("none"), QStringLiteral("no error was thrown"), {}, QStringLiteral("ENONE: none"));
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        for (const QString &entry : QDir(m_directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
            QFileInfo info(path(entry));
            if (info.isDir() && !info.isSymLink()) {
                QDir(path(entry)).removeRecursively();
            } else {
                QFile::remove(path(entry));
            }
        }
    }

    void writesANewFileOnlyOnce()
    {
        EditFileSystem::writeExclusive(path(QStringLiteral("new.txt")), QStringLiteral("hello ✓\n"));
        QCOMPARE(read(path(QStringLiteral("new.txt"))), QStringLiteral("hello ✓\n").toUtf8());

        const auto error = errorFrom([&]() { EditFileSystem::writeExclusive(path(QStringLiteral("new.txt")), QStringLiteral("again")); });
        QCOMPARE(error.kind(), EditFileSystem::Code::Exists);
        QCOMPARE(error.message(), QStringLiteral("EEXIST: file already exists, open '%1'").arg(path(QStringLiteral("new.txt"))));
        QCOMPARE(read(path(QStringLiteral("new.txt"))), QStringLiteral("hello ✓\n").toUtf8());
    }

    void unicodeNamesWork()
    {
        const QString name = path(QStringLiteral("ünïcødé 文件.txt"));
        EditFileSystem::writeExclusive(name, QStringLiteral("ü"));
        EditFileSystem::link(name, path(QStringLiteral("Ωmega.txt")));
        EditFileSystem::unlink(name);
        QCOMPARE(read(path(QStringLiteral("Ωmega.txt"))), QByteArray("\xc3\xbc"));
        QCOMPARE(read(name), QByteArray("<missing>"));
    }

#ifdef Q_OS_UNIX
    void neverWritesThroughALink()
    {
        QVERIFY(QFile::link(path(QStringLiteral("target.txt")), path(QStringLiteral("dangling"))));
        const auto error = errorFrom([&]() { EditFileSystem::writeExclusive(path(QStringLiteral("dangling")), QStringLiteral("x")); });
        QCOMPARE(error.kind(), EditFileSystem::Code::Exists);
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("target.txt"))));
    }

    void keepsPermissionBits()
    {
        EditFileSystem::writeExclusive(path(QStringLiteral("private.txt")), QStringLiteral("x"), 0600);
        QCOMPARE(EditFileSystem::mode(path(QStringLiteral("private.txt"))), EditFileSystem::Mode(0600));
    }
#endif

    void aSecondNameNeverOverwrites()
    {
        write(path(QStringLiteral("a.txt")), "a");
        write(path(QStringLiteral("b.txt")), "b");
        const auto error = errorFrom([&]() { EditFileSystem::link(path(QStringLiteral("a.txt")), path(QStringLiteral("b.txt"))); });
        QCOMPARE(error.kind(), EditFileSystem::Code::Exists);
        QCOMPARE(error.message(), QStringLiteral("EEXIST: file already exists, link '%1' -> '%2'").arg(path(QStringLiteral("a.txt")), path(QStringLiteral("b.txt"))));
        QCOMPARE(read(path(QStringLiteral("a.txt"))), QByteArray("a"));
        QCOMPARE(read(path(QStringLiteral("b.txt"))), QByteArray("b"));
    }

    void renameReplacesTheDestination()
    {
        write(path(QStringLiteral("draft.tmp")), "new");
        write(path(QStringLiteral("file.txt")), "old");
        EditFileSystem::rename(path(QStringLiteral("draft.tmp")), path(QStringLiteral("file.txt")));
        QCOMPARE(read(path(QStringLiteral("file.txt"))), QByteArray("new"));
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("draft.tmp"))));
    }

    void missingFilesAreReported()
    {
        const auto unlinked = errorFrom([&]() { EditFileSystem::unlink(path(QStringLiteral("gone.txt"))); });
        QCOMPARE(unlinked.kind(), EditFileSystem::Code::NotFound);
        QCOMPARE(unlinked.message(), QStringLiteral("ENOENT: no such file or directory, unlink '%1'").arg(path(QStringLiteral("gone.txt"))));
        QCOMPARE(errorFrom([&]() { (void)EditFileSystem::mode(path(QStringLiteral("gone.txt"))); }).kind(), EditFileSystem::Code::NotFound);
        QCOMPARE(errorFrom([&]() { EditFileSystem::rename(path(QStringLiteral("gone.txt")), path(QStringLiteral("x.txt"))); }).kind(), EditFileSystem::Code::NotFound);
        QCOMPARE(errorFrom([&]() { EditFileSystem::writeExclusive(path(QStringLiteral("no/such/dir.txt")), QStringLiteral("x")); }).kind(), EditFileSystem::Code::NotFound);
    }

    void directoriesAreCreatedAndRemovedOneAtATime()
    {
        EditFileSystem::mkdir(path(QStringLiteral("notes")));
        QVERIFY(QFileInfo(path(QStringLiteral("notes"))).isDir());
        QCOMPARE(errorFrom([&]() { EditFileSystem::mkdir(path(QStringLiteral("notes"))); }).kind(), EditFileSystem::Code::Exists);
        QCOMPARE(errorFrom([&]() { EditFileSystem::mkdir(path(QStringLiteral("a/b"))); }).kind(), EditFileSystem::Code::NotFound);

        write(path(QStringLiteral("notes/keep.md")), "k");
        QCOMPARE(errorFrom([&]() { EditFileSystem::rmdir(path(QStringLiteral("notes"))); }).kind(), EditFileSystem::Code::NotEmpty);
        QCOMPARE(read(path(QStringLiteral("notes/keep.md"))), QByteArray("k"));

        EditFileSystem::unlink(path(QStringLiteral("notes/keep.md")));
        EditFileSystem::rmdir(path(QStringLiteral("notes")));
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("notes"))));
    }

    void reportsWhetherAPathIsWritable()
    {
        write(path(QStringLiteral("plain.txt")), "x");
        QVERIFY(EditFileSystem::writable(path(QStringLiteral("plain.txt"))));
        QVERIFY(EditFileSystem::writable(m_directory.path()));
        QVERIFY(!EditFileSystem::writable(path(QStringLiteral("missing.txt"))));
    }

    void unknownErrorsKeepThePlatformCode()
    {
        const EditFileSystem::Error error(EditFileSystem::Code::Other, QStringLiteral("open"), QStringLiteral("/x"), {}, QStringLiteral("E123: something odd"));
        QCOMPARE(error.code(), QStringLiteral("E123"));
        QCOMPARE(error.message(), QStringLiteral("E123: something odd, open '/x'"));
    }
};

QTEST_GUILESS_MAIN(EditFileSystemTest)
#include "core_edit_file_system_test.moc"
