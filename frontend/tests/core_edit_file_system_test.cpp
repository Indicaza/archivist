#include "Core/Domains/AI/edit_file_system.h"
#include "Core/Support/file_identity.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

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

    void readOnlyFilesKeepTheirModeAndCanBeRemoved()
    {
        const QString file = path(QStringLiteral("locked-down.txt"));
        EditFileSystem::writeExclusive(file, QStringLiteral("keep"), 0444);
        QCOMPARE(EditFileSystem::mode(file), EditFileSystem::Mode(0444));
        QCOMPARE(read(file), QByteArray("keep"));
#ifdef Q_OS_UNIX
        const bool superuser = ::geteuid() == 0;
#else
        const bool superuser = false;
#endif
        if (!superuser) {
            QVERIFY(!EditFileSystem::writable(file));
        }

        // POSIX unlink ignores the file's own permission bits; Windows must
        // remove a read-only name the same way.
        EditFileSystem::unlink(file);
        QVERIFY(!QFileInfo::exists(file));
    }

    void aFailedWriteLeavesNothingBehind()
    {
        const QString file = path(QStringLiteral("half.txt"));
        EditFileSystem::setFaultHookForTesting([](const QString &syscall, const QString &at) {
            if (syscall == QStringLiteral("write")) {
                throw EditFileSystem::Error(EditFileSystem::Code::NoSpace, syscall, at);
            }
        });
        const auto error = errorFrom([&]() { EditFileSystem::writeExclusive(file, QStringLiteral("content")); });
        EditFileSystem::setFaultHookForTesting({});
        QCOMPARE(error.kind(), EditFileSystem::Code::NoSpace);
        QVERIFY(!QFileInfo::exists(file));
    }

    void unlinkRefusesDirectories()
    {
        const QString folder = path(QStringLiteral("folder"));
        EditFileSystem::mkdir(folder);
        const auto error = errorFrom([&]() { EditFileSystem::unlink(folder); });
        QVERIFY2(error.kind() == EditFileSystem::Code::IsDirectory || error.kind() == EditFileSystem::Code::Permission, qPrintable(error.message()));
        QVERIFY(QFileInfo(folder).isDir());
    }

    // Past Windows' 260-character limit, with non-ASCII names at each level.
    void longUnicodePathsWork()
    {
        QString folder = m_directory.path();
        for (int level = 0; level < 6; ++level) {
            folder += QStringLiteral("/Ordner-\u00e4\u00f6\u00fc-\u65e5\u672c-%1-").arg(level) + QString(30, QLatin1Char('x'));
            EditFileSystem::mkdir(folder);
        }
        QVERIFY(folder.size() > 300);

        const QString file = folder + QStringLiteral("/\u00e9t\u00e9.txt");
        const QString renamed = folder + QStringLiteral("/\u00e9t\u00e9-2.txt");
        EditFileSystem::writeExclusive(file, QStringLiteral("long"));
        EditFileSystem::link(file, renamed);
        EditFileSystem::unlink(file);
        QCOMPARE(read(renamed), QByteArray("long"));
        QVERIFY(EditFileSystem::writable(renamed));
        EditFileSystem::unlink(renamed);

        for (int level = 0; level < 6; ++level) {
            EditFileSystem::rmdir(folder);
            folder = QFileInfo(folder).path();
        }
        QCOMPARE(QDir(m_directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(), 0);
    }

#ifdef Q_OS_WIN
    // Another program holding the file open: the change fails as Busy and
    // the file keeps its content.
    void lockedFilesAreBusyAndKept()
    {
        const QString file = path(QStringLiteral("open-elsewhere.txt"));
        write(file, "original");
        write(path(QStringLiteral("replacement.txt")), "replacement");

        QFile holder(file);
        QVERIFY(holder.open(QIODevice::ReadOnly));
        const auto renameError = errorFrom([&]() { EditFileSystem::rename(path(QStringLiteral("replacement.txt")), file); });
        const auto unlinkError = errorFrom([&]() { EditFileSystem::unlink(file); });
        holder.close();

        QVERIFY2(renameError.kind() == EditFileSystem::Code::Busy || renameError.kind() == EditFileSystem::Code::Access, qPrintable(renameError.message()));
        QVERIFY2(unlinkError.kind() == EditFileSystem::Code::Busy, qPrintable(unlinkError.message()));
        QCOMPARE(read(file), QByteArray("original"));
        QCOMPARE(read(path(QStringLiteral("replacement.txt"))), QByteArray("replacement"));
    }

    void windowsErrorsKeepTheirNumber()
    {
        const auto error = errorFrom([&]() { EditFileSystem::rmdir(path(QStringLiteral("missing"))); });
        QCOMPARE(error.kind(), EditFileSystem::Code::NotFound);
        QVERIFY2(error.message().startsWith(QStringLiteral("ENOENT: no such file or directory, rmdir '")), qPrintable(error.message()));
    }
#endif

    void fileIdentityFollowsTheFileNotTheName()
    {
        write(path(QStringLiteral("one.txt")), "1");
        write(path(QStringLiteral("two.txt")), "1");
        EditFileSystem::link(path(QStringLiteral("one.txt")), path(QStringLiteral("alias.txt")));
        QVERIFY(FileIdentity::sameFile(path(QStringLiteral("one.txt")), path(QStringLiteral("alias.txt"))));
        QVERIFY(!FileIdentity::sameFile(path(QStringLiteral("one.txt")), path(QStringLiteral("two.txt"))));
        QVERIFY(!FileIdentity::sameFile(path(QStringLiteral("one.txt")), path(QStringLiteral("missing.txt"))));
        QVERIFY(FileIdentity::sameFile(m_directory.path(), m_directory.path() + QStringLiteral("/.")));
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
