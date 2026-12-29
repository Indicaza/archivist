// Forge's management rules, against a fake Archivist (fake_app.cpp) in a
// throwaway Forge home and a throwaway "system" profile. Nothing here
// reaches a real profile: HOME, XDG folders and the system profile all
// point into the test's temporary folder before anything runs.

#include "Core/forge_backup.h"
#include "Core/forge_install.h"
#include "Core/forge_jobs.h"
#include "Core/forge_service.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <sqlite3.h>

#ifndef Q_OS_WIN
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

using namespace Forge;

namespace
{
int userVersion(const QString &path)
{
    return Sqlite::userVersion(path);
}

void exec(const QString &path, const QString &sql)
{
    sqlite3 *db = nullptr;
    QCOMPARE(sqlite3_open(path.toUtf8().constData(), &db), SQLITE_OK);
    char *error = nullptr;
    const int rc = sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &error);
    if (error) {
        qWarning() << error;
        sqlite3_free(error);
    }
    sqlite3_close(db);
    QCOMPARE(rc, SQLITE_OK);
}

int count(const QString &path, const QString &table)
{
    sqlite3 *db = nullptr;
    sqlite3_open_v2(path.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr);
    sqlite3_stmt *statement = nullptr;
    int n = -1;
    if (sqlite3_prepare_v2(db, QStringLiteral("SELECT count(*) FROM %1").arg(table).toUtf8().constData(), -1, &statement, nullptr) == SQLITE_OK
        && sqlite3_step(statement) == SQLITE_ROW) {
        n = sqlite3_column_int(statement, 0);
    }
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return n;
}

Actor person()
{
    Actor a;
    a.name = QStringLiteral("tester");
    return a;
}

Actor agent()
{
    Actor a;
    a.kind = QStringLiteral("agent");
    a.name = QStringLiteral("test-agent");
    return a;
}

QString errorCategory(const QJsonObject &response)
{
    return response.value(QStringLiteral("error")).toObject().value(QStringLiteral("category")).toString();
}
} // namespace

// A real filesystem link. On Windows QFile::link writes a .lnk shortcut,
// which is not a link to the filesystem, so directories get a junction and
// files a symbolic link (which needs Developer Mode or elevation).
static bool makeLink(const QString &target, const QString &link, bool directory)
{
#if defined(Q_OS_WIN)
    QStringList arguments{QStringLiteral("/c"), QStringLiteral("mklink")};
    if (directory) {
        arguments.append(QStringLiteral("/J"));
    }
    arguments << QDir::toNativeSeparators(link) << QDir::toNativeSeparators(target);
    QProcess mklink;
    mklink.start(QStringLiteral("cmd"), arguments);
    return mklink.waitForFinished(15000) && mklink.exitStatus() == QProcess::NormalExit && mklink.exitCode() == 0;
#else
    Q_UNUSED(directory);
    return QFile::link(target, link);
#endif
}

class ForgeCoreTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_root;
    QString m_system; // the fake app's "system" profile, i.e. Stable's data
    int m_staged = 0;

    QString m_homeName = QStringLiteral("forge");
    Home home() const { return Home(m_root.filePath(m_homeName)); }
    QString database() const { return QDir(m_system).filePath(QStringLiteral("archivist.db")); }

    // A packaged build, made from the fake app. `flags` are files placed
    // beside the executable: fake-fail-migration, fake-crash, ...
    Installation installFake(const QString &channel, int schema, const QStringList &flags = {}, bool verified = true)
    {
        const QString staging = m_root.filePath(QStringLiteral("staging-%1").arg(++m_staged));
        const QString exe = QDir(staging).filePath(executableRelativePath());
        QDir().mkpath(QFileInfo(exe).absolutePath());
        if (!QFile::copy(QStringLiteral(FORGE_FAKE_APP), exe)) {
            qFatal("couldn't copy the fake app");
        }
        QFile::setPermissions(exe, QFile::permissions(exe) | QFileDevice::ExeOwner);
#if defined(Q_OS_WIN)
        // The fake app's SQLite DLL travels with it, as a packaged app's
        // does; otherwise Windows loads whichever sqlite3.dll is on PATH.
        const QDir built = QFileInfo(QStringLiteral(FORGE_FAKE_APP)).absoluteDir();
        for (const QString &dll : built.entryList({QStringLiteral("sqlite3*.dll")}, QDir::Files)) {
            QFile::copy(built.filePath(dll), QDir(QFileInfo(exe).absolutePath()).filePath(dll));
        }
#endif
        auto writeBeside = [&](const QString &name, const QByteArray &content) {
            QFile f(QDir(QFileInfo(exe).absolutePath()).filePath(name));
            if (!f.open(QIODevice::WriteOnly)) qFatal("cannot write fixture");
            f.write(content);
        };
        writeBeside(QStringLiteral("fake-schema.txt"), QByteArray::number(schema));
        for (const QString &flag : flags) {
            writeBeside(flag, "1");
        }
        InstallRequest request;
        request.stagingDirectory = staging;
        request.channel = channel;
        request.label = QStringLiteral("%1 v%2").arg(channel).arg(schema);
        request.manifest = QJsonObject{{QStringLiteral("source"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("commit")},
                                                                               {QStringLiteral("sha"), QStringLiteral("%1").arg(schema, 40, 10, QLatin1Char('0'))}}},
                                       {QStringLiteral("schema"), QJsonObject{{QStringLiteral("latest"), schema}}}};
        Result<Installation> installed = install(home(), request, *loadSettings(home()).value);
        if (!installed.ok()) {
            qFatal("install failed: %s", qPrintable(installed.error.message));
        }
        Installation i = *installed.value;
        i.latestSchema = schema;
        if (verified) {
            i.verificationStatus = QStringLiteral("passed");
            i.verifiedArtifactSha256 = i.artifactSha256;
        }
        Registry(home()).save(i);
        return i;
    }

    QJsonObject runInline(QJsonObject (*call)(Service &, const QString &), const QString &id, const Actor &actor = person())
    {
        Service service(home(), actor);
        service.setInlineWorkers(true);
        return call(service, id);
    }

    Operation operationOf(const QJsonObject &response)
    {
        const QString id = response.value(QStringLiteral("result")).toObject().value(QStringLiteral("operation")).toString();
        Result<Operation> op = Operations(home()).load(id);
        if (!op.ok()) {
            qFatal("no operation in %s", QJsonDocument(response).toJson().constData());
        }
        return *op.value;
    }

    // Stable at schema 42 holding real-looking data.
    Installation makeStable()
    {
        const Installation preview = installFake(channelPreview, 42);
        Service service(home(), person());
        service.setInlineWorkers(true);
        const Operation op = operationOf(service.promote(preview.id, false, false, QStringLiteral("first stable")));
        if (op.state != opSucceeded) {
            qFatal("first promotion failed: %s", qPrintable(op.error.message));
        }
        // What the first launch would have created, with a note in it.
        QDir().mkpath(m_system);
        exec(database(), QStringLiteral("PRAGMA user_version = 42; CREATE TABLE notes(text TEXT); INSERT INTO notes VALUES ('kept');"));
        QFile key(QDir(m_system).filePath(QStringLiteral("credential-vault.key")));
        if (!key.open(QIODevice::WriteOnly)) qFatal("cannot write fixture key");
        key.write("synthetic-key-material");
        return *Registry(home()).installation(Registry(home()).channels().value->stable).value;
    }

private slots:
    void secondHomeCannotAdoptStable()
    {
        const auto old = makeStable();
        m_homeName = QStringLiteral("other");
        QVERIFY(home().ensure());
        Settings settings;
        settings.desktopShortcut = false;
        QVERIFY(saveSettings(home(), settings));
        Service other(home(), person());
        other.setInlineWorkers(true);
        const auto result = operationOf(other.promote(installFake(channelPreview, 43).id, false, false));
        QCOMPARE(result.state, opFailed);
        QCOMPARE(result.error.category, Errors::conflict);
        QVERIFY(Registry(home()).channels().value->stable.isEmpty());
        QCOMPARE(userVersion(database()), 42);
        m_homeName = QStringLiteral("forge");
        Service first(home(), person());
        first.setInlineWorkers(true);
        QCOMPARE(Registry(home()).channels().value->stable, old.id);
        QCOMPARE(operationOf(first.promote(installFake(channelPreview, 43).id, false, false)).state, opSucceeded);
    }

    void invalidOwnershipBlocksLaunchAndMaintenance()
    {
        const auto old = makeStable();
        QFile owner(QDir(m_system).filePath(QStringLiteral("forge-owner.json")));
        QVERIFY(owner.open(QIODevice::WriteOnly | QIODevice::Truncate));
        owner.write("{}");
        owner.close();
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto launched = human.launch(old.id);
        if (launched.value(QStringLiteral("ok")).toBool()) human.stop(old.id);
        QVERIFY(!launched.value(QStringLiteral("ok")).toBool());
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opFailed);
        QCOMPARE(userVersion(database()), 42);
    }

#ifndef Q_OS_WIN
    void linkedDatabaseCannotEscapeRollback()
    {
        QTemporaryDir external;
        QVERIFY(external.isValid());
        QVERIFY(QDir().mkpath(m_system));
        const QString target = external.filePath(QStringLiteral("real.db"));
        exec(target, QStringLiteral("PRAGMA user_version = 42; CREATE TABLE notes(text TEXT);"));
        if (!makeLink(target, database(), false)) {
#if defined(Q_OS_WIN)
            QSKIP("Creating a file symbolic link needs Developer Mode or elevation on this Windows account.");
#else
            QFAIL("could not create the link");
#endif
        }
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto candidate = installFake(channelPreview, 43, {QStringLiteral("fake-crash")});
        const auto result = operationOf(human.promote(candidate.id, false, true));
        QCOMPARE(userVersion(target), 42);
        QCOMPARE(result.state, opFailed);
        QCOMPARE(result.error.category, Errors::conflict);
        QVERIFY(!result.result.contains(QStringLiteral("backup")));
        QVERIFY(Registry(home()).channels().value->stable.isEmpty());
    }

    void linkedProfileDirectoryBlocksMaintenance()
    {
        const auto old = makeStable();
        QTemporaryDir external;
        QVERIFY(external.isValid());
        QVERIFY(makeLink(external.path(), QDir(m_system).filePath(QStringLiteral("profiles")), true));
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto result = operationOf(human.promote(installFake(channelPreview, 43).id, false, false));
        QCOMPARE(result.state, opFailed);
        QCOMPARE(Registry(home()).channels().value->stable, old.id);
        QCOMPARE(userVersion(database()), 42);
    }
#endif

    void formerStableCannotLaunchBeforeOrAfterRollback()
    {
        const auto old = makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opSucceeded);
        const QString newer = Registry(home()).channels().value->stable;
        const auto olderLaunch = human.launch(old.id);
        if (olderLaunch.value(QStringLiteral("ok")).toBool()) human.stop(old.id);
        QCOMPARE(errorCategory(olderLaunch), Errors::conflict);
        QCOMPARE(operationOf(human.rollback(old.id, false, false)).state, opSucceeded);
        const auto newerLaunch = human.launch(newer);
        if (newerLaunch.value(QStringLiteral("ok")).toBool()) human.stop(newer);
        QCOMPARE(errorCategory(newerLaunch), Errors::conflict);
        QCOMPARE(userVersion(database()), 42);
        const auto current = human.launch(old.id);
        QVERIFY(current.value(QStringLiteral("ok")).toBool());
        QVERIFY(human.stop(old.id).value(QStringLiteral("ok")).toBool());
    }

    void legacyWriterBlocksStableChanges()
    {
        const auto old = makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 42).id, false, false)).state, opSucceeded);
        const QString current = Registry(home()).channels().value->stable;
        QProcess legacy;
        legacy.setProcessEnvironment(Processes::scrubbed(QProcessEnvironment::systemEnvironment()));
        legacy.start(old.executablePath(home()), QStringList{});
        QVERIFY(legacy.waitForStarted());
        auto cleanup = qScopeGuard([&] { legacy.kill(); legacy.waitForFinished(); });
        QTRY_VERIFY(runtimeState(home(), old).running());
        auto blocked = [](const Operation &op) { return op.state == opFailed && op.error.category == Errors::conflict; };
        QVERIFY(blocked(operationOf(human.promote(installFake(channelPreview, 43).id, true, false))));
        QVERIFY(blocked(operationOf(human.rollback(old.id, true, false))));
        const QString source = m_root.filePath(QStringLiteral("copy.db"));
        exec(source, QStringLiteral("PRAGMA user_version=42;"));
        QVERIFY(blocked(operationOf(human.importDevelopmentData(source, true))));
        QCOMPARE(Registry(home()).channels().value->stable, current);
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        QVERIFY(runtimeState(home(), old).running());
    }

    void profileLockBlocksChangesAcrossForgeHomes()
    {
        makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QLockFile other(QDir(m_system).filePath(QStringLiteral("forge-profile.lock")));
        QVERIFY(other.tryLock());
        const auto candidate = installFake(channelPreview, 43);
        const auto blocked = operationOf(human.promote(candidate.id, false, false));
        QCOMPARE(blocked.state, opFailed);
        QCOMPARE(blocked.error.category, Errors::conflict);
        QCOMPARE(userVersion(database()), 42);
        other.unlock();
        QLockFile writer(QDir(m_system).filePath(QStringLiteral("forge-writer-%1.lock").arg(QCoreApplication::applicationPid())));
        QVERIFY(writer.tryLock());
        const auto busy = operationOf(human.promote(candidate.id, false, false));
        QCOMPARE(busy.state, opFailed);
        QCOMPARE(busy.error.category, Errors::conflict);
        QCOMPARE(userVersion(database()), 42);
        writer.unlock();
        QCOMPARE(operationOf(human.promote(candidate.id, false, false)).state, opSucceeded);
    }

    void stableSettingsRejectOverlappingPaths()
    {
        Service human(home(), person());
        auto choose = [&](const QString &path) {
            return human.updateSettings({{QStringLiteral("stableProfile"),
                                          QJsonObject{{QStringLiteral("mode"), QStringLiteral("directory")},
                                                      {QStringLiteral("path"), path}}}});
        };
        QCOMPARE(errorCategory(choose(home().profilesDir() + QStringLiteral("/new"))), Errors::invalidArgument);
        QCOMPARE(errorCategory(choose(m_root.path())), Errors::invalidArgument);
        QVERIFY(choose(home().root() + QStringLiteral("-sibling")).value(QStringLiteral("ok")).toBool());
    }

    void cleanupWorkerRechecksQueuedPaths()
    {
        const QString path = QDir(home().profilesDir()).filePath(QStringLiteral("orphan"));
        QVERIFY(QDir().mkpath(path));
        Service human(home(), person());
        const auto items = human.cleanupPlan().value(QStringLiteral("result")).toObject().value(QStringLiteral("items")).toArray();
        QCOMPARE(items.size(), 1);
        auto queued = Operations(home()).create(QStringLiteral("cleanup"), person(), {{QStringLiteral("items"), items}}, {});
        QVERIFY(queued.ok());
        Settings settings = *loadSettings(home()).value;
        settings.stableProfileMode = QStringLiteral("directory");
        settings.stableProfilePath = path;
        QVERIFY(saveSettings(home(), settings));
        const auto db = QDir(path).filePath(QStringLiteral("archivist.db"));
        exec(db, QStringLiteral("PRAGMA user_version=42;"));
        QVERIFY(Worker(home(), queued.value->id).run() != 0);
        QCOMPARE(userVersion(db), 42);
    }

    void agentCanStillRemoveAnExperimentalBuild()
    {
        const auto experimental = installFake(channelExperimental, 42);
        Service robot(home(), agent());
        robot.setInlineWorkers(true);
        QCOMPARE(operationOf(robot.remove(experimental.id)).state, opSucceeded);
        QVERIFY(!QFileInfo::exists(experimental.profilePath));
        QVERIFY(!QFileInfo::exists(experimental.root(home())));
    }

    void cleanupProtectsCustomStable()
    {
        m_system = QDir(home().profilesDir()).filePath(QStringLiteral("legacy/stable"));
        Settings settings = *loadSettings(home()).value;
        settings.stableProfileMode = QStringLiteral("directory");
        settings.stableProfilePath = m_system;
        QVERIFY(saveSettings(home(), settings));
        const auto stable = makeStable();
        Service human(home(), person());
        Service robot(home(), agent());
        human.setInlineWorkers(true);
        robot.setInlineWorkers(true);
        const QString item = QStringLiteral("orphan-profile:legacy");
        const auto result = robot.cleanup({item});
        QVERIFY(QFileInfo::exists(database()));
        QVERIFY(!result.value(QStringLiteral("ok")).toBool());
        settings.stableProfileMode = QStringLiteral("system");
        settings.stableProfilePath.clear();
        QVERIFY(saveSettings(home(), settings));
        QVERIFY(!human.cleanup({item}).value(QStringLiteral("ok")).toBool());
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
    }

    void agentsCannotRemoveUnownedProfiles()
    {
        const QString path = QDir(home().profilesDir()).filePath(QStringLiteral("unknown"));
        QVERIFY(QDir().mkpath(path));
        Service robot(home(), agent());
        robot.setInlineWorkers(true);
        QCOMPARE(errorCategory(robot.cleanup({QStringLiteral("orphan-profile:unknown")})), Errors::unauthorized);
        QVERIFY(QFileInfo::exists(path));
    }

    void rollbackChecksEveryProfile()
    {
        const auto old = makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opSucceeded);
        const QString sub = QDir(m_system).filePath(QStringLiteral("profiles/second"));
        QVERIFY(QDir().mkpath(sub));
        const QString nested = QDir(sub).filePath(QStringLiteral("archivist.db"));
        exec(nested, QStringLiteral("PRAGMA user_version=43; CREATE TABLE notes(text TEXT);"));
        exec(database(), QStringLiteral("PRAGMA user_version=42;"));
        const auto result = operationOf(human.rollback(old.id, false, false));
        QCOMPARE(result.state, opSucceeded);
        QVERIFY(result.result.value(QStringLiteral("dataRestored")).toBool());
        QVERIFY(!QFileInfo::exists(nested));
        const QString kept = Backups(home()).folder(result.result.value(QStringLiteral("preservedBackup")).toString());
        QCOMPARE(userVersion(QDir(kept).filePath(QStringLiteral("profile/profiles/second/archivist.db"))), 43);
    }

    void rollbackRejectsIncompatibleBackup()
    {
        const auto old = makeStable();
        const QString sub = QDir(m_system).filePath(QStringLiteral("profiles/second"));
        QVERIFY(QDir().mkpath(sub));
        exec(QDir(sub).filePath(QStringLiteral("archivist.db")), QStringLiteral("PRAGMA user_version=43;"));
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opSucceeded);
        const QString current = Registry(home()).channels().value->stable;
        QCOMPARE(operationOf(human.rollback(old.id, false, false)).state, opFailed);
        QCOMPARE(Registry(home()).channels().value->stable, current);
        QCOMPARE(userVersion(database()), 43);
    }

    void recoveryOutlivesRecentActivity()
    {
        makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto c = installFake(channelPreview, 43, {QStringLiteral("fake-crash"), QStringLiteral("fake-block-restore")});
        const auto interrupted = operationOf(human.promote(c.id, false, true));
        QCOMPARE(interrupted.state, opInterrupted);
        auto pending = [&] { return human.status().value(QStringLiteral("result")).toObject().value(QStringLiteral("recovery")).toArray().size(); };
        QCOMPARE(pending(), 1);
        QTest::qWait(1050);
        Operations ops(home());
        for (int i = 0; i < 61; ++i) {
            auto op = ops.create(QStringLiteral("verify"), person(), {}, {});
            QVERIFY(op.ok());
            op.value->state = opSucceeded;
            QVERIFY(ops.save(*op.value));
        }
        QCOMPARE(pending(), 1);
        QVERIFY(QDir(m_system).rmdir(QStringLiteral("credential-vault.key")));
        QCOMPARE(operationOf(human.recover(interrupted.id)).state, opSucceeded);
        QCOMPARE(pending(), 0);
    }

    void init()
    {
        m_homeName = QStringLiteral("forge");
        QVERIFY(m_root.isValid());
        // Everything a stray write could reach points into the temp folder.
        for (const char *name : {"HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "APPDATA", "LOCALAPPDATA"}) {
            qputenv(name, m_root.filePath(QStringLiteral("home")).toUtf8());
        }
        QDir(m_root.path()).removeRecursively();
        QDir().mkpath(m_root.path());
        m_system = m_root.filePath(QStringLiteral("system-profile"));
        qputenv("FAKEAPP_SYSTEM_DIR", m_system.toUtf8());
        QVERIFY(home().ensure());
        Settings settings;
        settings.desktopShortcut = false;
        QVERIFY(saveSettings(home(), settings));
    }

    // ---- containment ----------------------------------------------------

    void deepBuildFoldersAreRefusedBeforeBuilding()
    {
        // The real failure: ninja stopped at 263 characters in a 63-character Forge home.
        const QString source = m_root.filePath(QStringLiteral("slot"));
        const QString qml = QStringLiteral("frontend/qml/App/Workbench/Section.qml");
        QVERIFY(QDir().mkpath(QFileInfo(QDir(source).filePath(qml)).absolutePath()));
        QFile file(QDir(source).filePath(qml));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const int deepest = int(source.size()) + int(qstrlen("/build/frontend-package/.rcc/qmlcache/archivist-qt_qml/App/Workbench/Section_qml.cpp.aotstats"));
        QCOMPARE(buildPathProblem(source, deepest), QString());
        const QString problem = buildPathProblem(source, deepest - 3);
        QVERIFY2(problem.contains(QStringLiteral("3 characters too deep")), qPrintable(problem));
        QCOMPARE(buildPathProblem(m_root.filePath(QStringLiteral("no-sources"))), QString());
    }

    void managesOnlyItsOwnFolders()
    {
        const Home h = home();
        QVERIFY(h.manages(h.installsDir(), QDir(h.installsDir()).filePath(QStringLiteral("x"))));
        QVERIFY(!h.manages(h.installsDir(), h.installsDir()));
        QVERIFY(!h.manages(h.installsDir(), h.installsDir() + QStringLiteral("/../profiles/x")));
        QVERIFY(!h.manages(h.installsDir(), m_system));
        QVERIFY(!h.manages(m_system, QDir(m_system).filePath(QStringLiteral("archivist.db")))); // not an area of Forge's
        // A symlink inside Forge's folder that points outside is not Forge's.
        const QString outside = m_root.filePath(QStringLiteral("outside"));
        QDir().mkpath(outside);
        QFile marker(QDir(outside).filePath(QStringLiteral("precious")));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        const QString link = QDir(h.installsDir()).filePath(QStringLiteral("escape"));
        QVERIFY(makeLink(outside, link, true));
        QVERIFY(!h.manages(h.installsDir(), QDir(link).filePath(QStringLiteral("precious"))));
        QString error;
        removeManaged(h, h.installsDir(), link, &error);
        QVERIFY(!QFileInfo(link).exists() || QFileInfo(link).isSymLink() || QFileInfo(link).isJunction());
        QVERIFY(QFileInfo::exists(QDir(outside).filePath(QStringLiteral("precious"))));
        // Removing one of Forge's folders removes a link inside it as a
        // link: what it points to stays.
        const QString victim = QDir(h.installsDir()).filePath(QStringLiteral("victim"));
        QVERIFY(QDir().mkpath(victim + QStringLiteral("/nested")));
        QVERIFY(makeLink(outside, victim + QStringLiteral("/nested/inner"), true));
        QVERIFY2(removeManaged(h, h.installsDir(), victim, &error), qPrintable(error));
        QVERIFY(!QFileInfo::exists(victim));
        QVERIFY(QFileInfo::exists(QDir(outside).filePath(QStringLiteral("precious"))));
    }

    // ---- installation and isolation ------------------------------------

    void installsWithIsolatedProfileAndIntegrity()
    {
        const Installation exp = installFake(channelExperimental, 42);
        QCOMPARE(exp.profileMode, QStringLiteral("directory"));
        QVERIFY(exp.profilePath.startsWith(home().profilesDir() + QLatin1Char('/')));
        const QJsonObject identity = readJson(QDir(exp.root(home())).filePath(identityFileName)).value.value();
        QCOMPARE(identity.value(QStringLiteral("channel")).toString(), channelExperimental);
        QCOMPARE(identity.value(QStringLiteral("allowEnvironmentCredentials")).toBool(true), false);
        QCOMPARE(checkIntegrity(home(), exp), QString());
        // The fake app resolves its own profile, not the system one.
        const Result<QJsonObject> info = installationInfo(exp, home());
        QVERIFY(info.ok());
        QCOMPARE(info.value->value(QStringLiteral("identity")).toObject().value(QStringLiteral("profileDirectory")).toString(), exp.profilePath);
        // Any change to the artifact is caught.
        QFile extra(QFileInfo(exp.executablePath(home())).absolutePath() + QStringLiteral("/tampered"));
        QVERIFY(extra.open(QIODevice::WriteOnly));
        extra.close();
        QVERIFY(!checkIntegrity(home(), exp).isEmpty());
    }

    // ---- policy ----------------------------------------------------------

    void agentsCantTouchStableOrApprove()
    {
        const Installation stable = makeStable();
        const Installation candidate = installFake(channelExperimental, 43);
        Service robot(home(), agent());

        QCOMPARE(errorCategory(robot.build(QStringLiteral("main"), channelPreview)), Errors::unauthorized);
        QCOMPARE(errorCategory(robot.build(QStringLiteral("main"), channelStable)), Errors::invalidArgument);
        QCOMPARE(errorCategory(robot.launch(stable.id)), Errors::unauthorized);
        QCOMPARE(errorCategory(robot.stop(stable.id)), Errors::unauthorized);
        QCOMPARE(errorCategory(robot.updateSettings({{QStringLiteral("repository"), QStringLiteral("/")}})), Errors::unauthorized);
        QCOMPARE(errorCategory(robot.importDevelopmentData(database(), true)), Errors::unauthorized);
        QCOMPARE(errorCategory(robot.remove(stable.id)), Errors::unauthorized);

        // Promotion becomes a request, nothing more.
        const QJsonObject asked = robot.promote(candidate.id, false, false, QStringLiteral("faster search"));
        QCOMPARE(errorCategory(asked), Errors::approvalRequired);
        const QString approvalId = asked.value(QStringLiteral("approval")).toString();
        QVERIFY2(!approvalId.isEmpty(), QJsonDocument(asked).toJson().constData());
        // Asking again for the same change reuses the open request.
        const qsizetype requests = robot.approvals().value(QStringLiteral("result")).toArray().size();
        QCOMPARE(robot.promote(candidate.id, false, false, QStringLiteral("faster search")).value(QStringLiteral("approval")).toString(), approvalId);
        QCOMPARE(robot.approvals().value(QStringLiteral("result")).toArray().size(), requests);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);

        // An agent can't approve, even its own request, and a person must
        // confirm interactively.
        QCOMPARE(errorCategory(robot.decide(approvalId, true, true)), Errors::unauthorized);
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(errorCategory(human.decide(approvalId, true, false)), Errors::approvalRequired);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);

        // Approved by a person: it runs, once.
        const Operation op = operationOf(human.decide(approvalId, true, true));
        QCOMPARE(op.state, opSucceeded);
        QVERIFY(Registry(home()).channels().value->stable != stable.id);
        QCOMPARE(errorCategory(human.decide(approvalId, true, true)), Errors::conflict);
    }

    void approvalIsBoundToTheArtifact()
    {
        makeStable();
        Installation candidate = installFake(channelExperimental, 43);
        Service robot(home(), agent());
        const QJsonObject asked = robot.promote(candidate.id, false, false, {});
        const QString approvalId = asked.value(QStringLiteral("approval")).toString();
        QVERIFY2(!approvalId.isEmpty(), QJsonDocument(asked).toJson().constData());
        // The candidate's artifact changes after the request.
        candidate.artifactSha256 = QStringLiteral("0").repeated(64);
        candidate.verifiedArtifactSha256 = candidate.artifactSha256;
        Registry(home()).save(candidate);
        Service human(home(), person());
        human.setInlineWorkers(true);
        const QJsonObject decided = human.decide(approvalId, true, true);
        QVERIFY2(!decided.value(QStringLiteral("ok")).toBool(), QJsonDocument(decided).toJson().constData());
    }

    void unverifiedOrDamagedBuildsArentPromoted()
    {
        const Installation stable = makeStable();
        const Installation unverified = installFake(channelPreview, 43, {}, false);
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(errorCategory(human.promote(unverified.id, false, false)), Errors::verificationFailed);

        const Installation tampered = installFake(channelPreview, 43);
        QFile extra(QFileInfo(tampered.executablePath(home())).absolutePath() + QStringLiteral("/tampered"));
        QVERIFY(extra.open(QIODevice::WriteOnly));
        extra.close();
        const Operation op = operationOf(human.promote(tampered.id, false, false));
        QCOMPARE(op.state, opFailed);
        QCOMPARE(op.error.category, Errors::integrity);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        QCOMPARE(userVersion(database()), 42);
    }

    // ---- promotion -------------------------------------------------------

    void firstPromotionProtectsExistingSystemProfile()
    {
        QVERIFY(QDir().mkpath(m_system));
        exec(database(), QStringLiteral("PRAGMA user_version = 42; CREATE TABLE notes(text TEXT);"));
        Service human(home(), person());
        human.setInlineWorkers(true);
        const Installation broken = installFake(channelPreview, 43, {QStringLiteral("fake-fail-migration")});
        const Operation failed = operationOf(human.promote(broken.id, false, false));
        QCOMPARE(failed.state, opFailed);
        QVERIFY(Registry(home()).channels().value->stable.isEmpty());
        QCOMPARE(userVersion(database()), 42);
        QVERIFY(!QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-owner.json"))));
        const Operation ok = operationOf(human.promote(installFake(channelPreview, 43).id, false, false));
        QCOMPARE(ok.state, opSucceeded);
        QVERIFY(!ok.result.value(QStringLiteral("backup")).toString().isEmpty());
        QCOMPARE(userVersion(database()), 43);
    }

    void failedFirstLaunchRestoresExistingData()
    {
        QVERIFY(QDir().mkpath(m_system));
        exec(database(), QStringLiteral("PRAGMA user_version = 42; CREATE TABLE notes(text TEXT); INSERT INTO notes VALUES ('kept');"));
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto candidate = installFake(channelPreview, 43, {QStringLiteral("fake-crash")});
        const Operation result = operationOf(human.promote(candidate.id, false, true));
        QCOMPARE(result.state, opFailed);
        QVERIFY(result.result.value(QStringLiteral("rolledBack")).toBool());
        QVERIFY(!QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-owner.json"))));
        QVERIFY(Registry(home()).channels().value->stable.isEmpty());
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
    }

    void failedMarkerStopsPromotion()
    {
        const Installation stable = makeStable();
        QVERIFY(QDir().mkpath(QDir(m_system).filePath(QStringLiteral("forge-maintenance.json"))));
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opFailed);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        QCOMPARE(userVersion(database()), 42);
    }

    void restoreFailureRequiresRecovery()
    {
        const Installation stable = makeStable();
        const Installation crashing = installFake(channelPreview, 43, {QStringLiteral("fake-crash"), QStringLiteral("fake-block-restore")});
        Service human(home(), person());
        human.setInlineWorkers(true);
        const Operation op = operationOf(human.promote(crashing.id, false, true));
        QVERIFY(!op.result.value(QStringLiteral("rolledBack")).toBool());
        QCOMPARE(op.state, opInterrupted);
        QVERIFY(QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-maintenance.json"))));
        QVERIFY(QDir(m_system).rmdir(QStringLiteral("credential-vault.key")));
        QCOMPARE(operationOf(human.recover(op.id)).state, opSucceeded);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        QCOMPARE(userVersion(database()), 42);
        QVERIFY(QFileInfo(QDir(m_system).filePath(QStringLiteral("credential-vault.key"))).isFile());
        QCOMPARE(operationOf(human.recover(op.id)).state, opFailed);
    }

    void promotesWithBackupAndMigration()
    {
        const Installation stable = makeStable();
        const Installation candidate = installFake(channelPreview, 43);
        Service human(home(), person());
        human.setInlineWorkers(true);
        const Operation op = operationOf(human.promote(candidate.id, false, false, QStringLiteral("test")));
        QVERIFY2(op.state == opSucceeded, qPrintable(op.error.message));

        const Registry::Channels channels = *Registry(home()).channels().value;
        const Installation promoted = *Registry(home()).installation(channels.stable).value;
        QCOMPARE(promoted.channel, channelStable);
        QCOMPARE(promoted.promotedFrom, candidate.id);
        QCOMPARE(promoted.artifactSha256, candidate.artifactSha256); // the same verified files
        QCOMPARE(channels.lastKnownGood, stable.id);
        QCOMPARE(userVersion(database()), 43);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        QVERIFY(!QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-maintenance.json"))));

        // The backup holds the data as it was, at schema 42, with the key.
        const QList<BackupManifest> backups = Backups(home()).list();
        QVERIFY(!backups.isEmpty());
        const BackupManifest &before = backups.first();
        QCOMPARE(before.schema, 42);
        QCOMPARE(Backups(home()).verify(before), QString());
        bool hasKey = false;
        for (const QJsonValue &f : before.files) {
            hasKey = hasKey || f.toObject().value(QStringLiteral("path")).toString().endsWith(QStringLiteral("credential-vault.key"));
        }
        QVERIFY(hasKey);
    }

    void failedTrialMigrationLeavesStableAlone()
    {
        const Installation stable = makeStable();
        const QByteArray before = [&] { QFile f(database()); if (!f.open(QIODevice::ReadOnly)) qFatal("cannot read fixture"); return f.readAll(); }();
        const Installation broken = installFake(channelPreview, 43, {QStringLiteral("fake-fail-migration")});
        Service human(home(), person());
        human.setInlineWorkers(true);
        const Operation op = operationOf(human.promote(broken.id, false, false));
        QCOMPARE(op.state, opFailed);
        bool trialFailed = false;
        for (const Stage &s : op.stages) {
            trialFailed = trialFailed || (s.id == QLatin1String("trial") && s.state == QLatin1String("failed"));
        }
        QVERIFY2(trialFailed, qPrintable(op.error.message));
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        QCOMPARE(userVersion(database()), 42);
        QFile after(database());
        QVERIFY(after.open(QIODevice::ReadOnly));
        QCOMPARE(after.readAll(), before);
        QVERIFY(!QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-maintenance.json"))));
    }

    void crashingNewStableIsRolledBack()
    {
        const Installation stable = makeStable();
        const Installation crashing = installFake(channelPreview, 43, {QStringLiteral("fake-crash")});
        Service human(home(), person());
        human.setInlineWorkers(true);
        const Operation op = operationOf(human.promote(crashing.id, false, true)); // launch to confirm
        QCOMPARE(op.state, opFailed);
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        // The copy that never became Stable is gone; the candidate stays.
        int stables = 0;
        for (const Installation &i : Registry(home()).installations()) {
            stables += i.channel == channelStable ? 1 : 0;
        }
        QCOMPARE(stables, 1);
        QVERIFY(Registry(home()).installation(crashing.id).ok());
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
    }

    void rollbackKeepsNewerData()
    {
        const Installation old = makeStable();
        const Installation candidate = installFake(channelPreview, 43);
        Service human(home(), person());
        human.setInlineWorkers(true);
        // With one Stable there is nothing to go back to, and nothing to recover.
        QCOMPARE(human.rollback(QString(), false, false, QString()).value(QStringLiteral("error")).toObject().value(QStringLiteral("category")).toString(), Errors::notFound);
        QCOMPARE(human.recover(QString()).value(QStringLiteral("error")).toObject().value(QStringLiteral("category")).toString(), Errors::notFound);
        QCOMPARE(operationOf(human.promote(candidate.id, false, false)).state, opSucceeded);
        // Work done on the new Stable.
        exec(database(), QStringLiteral("INSERT INTO notes VALUES ('written after the upgrade');"));
        QCOMPARE(count(database(), QStringLiteral("notes")), 2);

        // No target named: the Stable before this one.
        const Operation op = operationOf(human.rollback(QString(), false, false, QStringLiteral("regression")));
        QVERIFY2(op.state == opSucceeded, qPrintable(op.error.message));
        QCOMPARE(Registry(home()).channels().value->stable, old.id);
        // The old build can't open schema 43, so the data from before the
        // upgrade comes back...
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        // ...and today's data is kept in a backup, not lost.
        bool kept = false;
        for (const BackupManifest &b : Backups(home()).list()) {
            if (b.schema == 43) {
                QTemporaryDir copy;
                QCOMPARE(Backups(home()).materialize(b, copy.path()).message, QString());
                kept = count(QDir(copy.path()).filePath(QStringLiteral("archivist.db")), QStringLiteral("notes")) == 2;
            }
        }
        QVERIFY(kept);
    }

    void failedRollbackCanRestoreTheNewerProfile()
    {
        const auto old = makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.promote(installFake(channelPreview, 43).id, false, false)).state, opSucceeded);
        const QString current = Registry(home()).channels().value->stable;
        const QString key = QDir(m_system).filePath(QStringLiteral("credential-vault.key"));
        QVERIFY(QFile::remove(key));
        QVERIFY(QDir().mkdir(key));
        const auto op = operationOf(human.rollback(old.id, false, false));
        QCOMPARE(op.state, opInterrupted);
        QVERIFY(QDir().rmdir(key));
        QCOMPARE(operationOf(human.recover(op.id)).state, opSucceeded);
        QCOMPARE(Registry(home()).channels().value->stable, current);
        QCOMPARE(userVersion(database()), 43);
    }

    void importMigratesACopyAndRejectsSelfImport()
    {
        makeStable();
        Service human(home(), person());
        human.setInlineWorkers(true);
        QCOMPARE(operationOf(human.importDevelopmentData(database(), true)).state, opFailed);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        const QString source = m_root.filePath(QStringLiteral("dev.db"));
        exec(source, QStringLiteral("PRAGMA user_version = 41; CREATE TABLE notes(text TEXT); INSERT INTO notes VALUES ('a'),('b');"));
        QCOMPARE(operationOf(human.importDevelopmentData(source, false)).state, opFailed);
        QCOMPARE(operationOf(human.importDevelopmentData(source, true)).state, opSucceeded);
        QCOMPARE(userVersion(source), 41);
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 2);
    }

    void failedImportLeavesStableIntact()
    {
        Service human(home(), person());
        human.setInlineWorkers(true);
        const auto broken = installFake(channelPreview, 42, {QStringLiteral("fake-fail-migration")});
        QCOMPARE(operationOf(human.promote(broken.id, false, false)).state, opSucceeded);
        exec(database(), QStringLiteral("PRAGMA user_version = 42; CREATE TABLE notes(text TEXT); INSERT INTO notes VALUES ('kept');"));
        const QString source = m_root.filePath(QStringLiteral("dev.db"));
        exec(source, QStringLiteral("PRAGMA user_version = 41;"));
        QCOMPARE(operationOf(human.importDevelopmentData(source, true)).state, opFailed);
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
    }

    void interruptedPromotionIsRecovered()
    {
#ifdef Q_OS_WIN
        QSKIP("Uses POSIX signals to interrupt the worker; Windows recovery awaits OS verification.");
#else
        const Installation stable = makeStable();
        const Installation slow = installFake(channelPreview, 43, {QStringLiteral("fake-slow-migration")});
        Service human(home(), person()); // a real detached worker this time
        const QJsonObject started = human.promote(slow.id, false, false);
        QVERIFY2(started.value(QStringLiteral("ok")).toBool(), QJsonDocument(started).toJson().constData());
        const QString id = started.value(QStringLiteral("result")).toObject().value(QStringLiteral("operation")).toString();
        // Wait for the trial migration (slow) to start, then kill the
        // worker and everything it started, as a power cut would.
        Operation op;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            op = *Operations(home()).load(id).value;
            for (const Stage &s : op.stages) {
                if (s.id == QLatin1String("trial") && s.state == QLatin1String("running")) {
                    return op.workerPid > 0;
                }
            }
            return false;
        }()), 20000);
        ::kill(-pid_t(op.workerPid), SIGKILL);
        ::kill(pid_t(op.workerPid), SIGKILL);
        QTRY_VERIFY_WITH_TIMEOUT(!Processes::alive(op.workerPid), 5000);

        op = *Operations(home()).load(id).value;
        QVERIFY(Operations(home()).settleIfStale(op));
        QCOMPARE(op.state, opInterrupted);
        const QJsonArray recovery = human.status().value(QStringLiteral("result")).toObject().value(QStringLiteral("recovery")).toArray();
        QCOMPARE(recovery.size(), 1);

        Service inlineHuman(home(), person());
        inlineHuman.setInlineWorkers(true);
        const Operation recovered = operationOf(inlineHuman.recover(id));
        QVERIFY2(recovered.state == opSucceeded, qPrintable(recovered.error.message));
        // Interrupted before the switch: Stable is exactly as it was.
        QCOMPARE(Registry(home()).channels().value->stable, stable.id);
        QCOMPARE(userVersion(database()), 42);
        QCOMPARE(count(database(), QStringLiteral("notes")), 1);
        QVERIFY(!QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("forge-maintenance.json"))));
        QCOMPARE(inlineHuman.status().value(QStringLiteral("result")).toObject().value(QStringLiteral("recovery")).toArray().size(), 0);
#endif
    }

    // A script or agent that captures Forge's output must get control back
    // when Forge exits, not when the detached worker finishes. So the worker
    // may not inherit the caller's output pipe.
    void detachedWorkerDoesNotHoldTheCallersOutput()
    {
        makeStable();
        const Installation slow = installFake(channelPreview, 43, {QStringLiteral("fake-slow-migration")});
        Service human(home(), person()); // a real detached worker

        // Stand in for a caller's pipe: make it this process's stdout while
        // the worker starts, then close our writing end. The pipe reaches
        // its end only if nothing else (the worker) still holds it open.
#ifdef Q_OS_WIN
        HANDLE readEnd = nullptr;
        HANDLE writeEnd = nullptr;
        QVERIFY(CreatePipe(&readEnd, &writeEnd, nullptr, 0));
        QVERIFY(SetHandleInformation(writeEnd, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT));
        const HANDLE realOut = GetStdHandle(STD_OUTPUT_HANDLE);
        SetStdHandle(STD_OUTPUT_HANDLE, writeEnd);
        const QJsonObject started = human.promote(slow.id, false, false);
        SetStdHandle(STD_OUTPUT_HANDLE, realOut);
        CloseHandle(writeEnd);
#else
        int ends[2] = {-1, -1};
        QCOMPARE(::pipe(ends), 0);
        ::fcntl(ends[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(ends[1], F_SETFD, FD_CLOEXEC);
        fflush(stdout);
        const int realOut = ::fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
        QVERIFY(realOut >= 0);
        ::dup2(ends[1], STDOUT_FILENO);
        const QJsonObject started = human.promote(slow.id, false, false);
        fflush(stdout);
        ::dup2(realOut, STDOUT_FILENO);
        ::close(realOut);
        ::close(ends[1]);
#endif
        const QString id = started.value(QStringLiteral("result")).toObject().value(QStringLiteral("operation")).toString();
        Operation op;
        const bool workerStarted = started.value(QStringLiteral("ok")).toBool() && QTest::qWaitFor([&] {
            const auto loaded = Operations(home()).load(id);
            if (loaded.ok()) {
                op = *loaded.value;
            }
            return op.workerPid > 0;
        }, 20000);
        const bool workerStillRunning = workerStarted && Processes::alive(op.workerPid);
#ifdef Q_OS_WIN
        DWORD available = 0;
        const bool pipeEnded = !PeekNamedPipe(readEnd, nullptr, 0, nullptr, &available, nullptr) && GetLastError() == ERROR_BROKEN_PIPE;
        CloseHandle(readEnd);
#else
        pollfd reading{ends[0], POLLIN, 0};
        const bool pipeEnded = ::poll(&reading, 1, 0) == 1 && (reading.revents & POLLHUP);
        ::close(ends[0]);
#endif
        if (op.workerPid > 0) {
            Processes::killTree(op.workerPid);
            Processes::stop(op.workerPid, 0);
            QTRY_VERIFY_WITH_TIMEOUT(!Processes::alive(op.workerPid), 15000);
        }
        QVERIFY2(started.value(QStringLiteral("ok")).toBool(), QJsonDocument(started).toJson().constData());
        QVERIFY(workerStarted);
        QVERIFY2(workerStillRunning, "the worker finished before the check; the slow migration should keep it running");
        QVERIFY2(pipeEnded, "the detached worker still holds the caller's output open");
    }

    // ---- backups ---------------------------------------------------------

    void backupCapturesUncheckpointedWal()
    {
        const QString profile = m_root.filePath(QStringLiteral("wal-profile"));
        QDir().mkpath(profile);
        const QString db = QDir(profile).filePath(QStringLiteral("archivist.db"));
        // A writer that keeps its connection open, so the rows sit in the WAL.
        sqlite3 *writer = nullptr;
        QCOMPARE(sqlite3_open(db.toUtf8().constData(), &writer), SQLITE_OK);
        sqlite3_exec(writer, "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0; PRAGMA user_version=42;"
                             "CREATE TABLE notes(text TEXT); INSERT INTO notes VALUES ('a'),('b'),('c');", nullptr, nullptr, nullptr);
        QVERIFY(QFileInfo(db + QStringLiteral("-wal")).size() > 0);

        ProfileLocation location;
        location.dataDirectory = profile;
        const Result<BackupManifest> backup = Backups(home()).create(location, QStringLiteral("test"), QString());
        sqlite3_close(writer);
        QVERIFY2(!QFileInfo::exists(Backups(home()).folder(backup.value->id) + QStringLiteral("/profile/archivist.db-wal")), "the backup is a single, complete file");
        QVERIFY2(backup.ok(), qPrintable(backup.error.message));
        QCOMPARE(backup.value->schema, 42);
        QTemporaryDir copy;
        QCOMPARE(Backups(home()).materialize(*backup.value, copy.path()).message, QString());
        QVERIFY(!QFileInfo::exists(QDir(copy.path()).filePath(QStringLiteral("archivist.db-wal"))));
        QCOMPARE(count(QDir(copy.path()).filePath(QStringLiteral("archivist.db")), QStringLiteral("notes")), 3);
    }

    void experimentalProfilesGetNoVault()
    {
        makeStable();
        const Installation exp = installFake(channelExperimental, 43);
        QVERIFY(!QFileInfo::exists(QDir(exp.profilePath).filePath(QStringLiteral("credential-vault.key"))));
        QVERIFY(!QFileInfo::exists(QDir(exp.profilePath).filePath(QStringLiteral("archivist.db"))));
        const QJsonObject identity = readJson(QDir(exp.root(home())).filePath(identityFileName)).value.value();
        QCOMPARE(identity.value(QStringLiteral("allowEnvironmentCredentials")).toBool(true), false);
    }

    // ---- cleanup ---------------------------------------------------------

    void cleanupNeverOffersProtectedThings()
    {
        const Installation stable = makeStable();
        Installation pinned = installFake(channelExperimental, 43);
        pinned.pinned = true;
        Registry(home()).save(pinned);
        Settings settings = *loadSettings(home()).value;
        settings.keepExperimental = 1;
        saveSettings(home(), settings);
        const Installation newest = installFake(channelExperimental, 43);
        const Installation old = installFake(channelExperimental, 43);
        Q_UNUSED(newest);
        Q_UNUSED(old);

        Service human(home(), person());
        const QJsonArray items = human.cleanupPlan().value(QStringLiteral("result")).toObject().value(QStringLiteral("items")).toArray();
        QStringList ids;
        for (const QJsonValue &v : items) {
            ids << v.toObject().value(QStringLiteral("id")).toString();
            const QString path = v.toObject().value(QStringLiteral("path")).toString();
            QVERIFY2(path.startsWith(home().root() + QLatin1Char('/')), qPrintable(path));
            QVERIFY(!path.startsWith(m_system));
        }
        for (const QString &id : ids) {
            QVERIFY(!id.contains(stable.id));
            QVERIFY(!id.contains(pinned.id));
            QVERIFY(!id.startsWith(QStringLiteral("backup")));
        }
        QVERIFY2(!ids.isEmpty(), "one old experimental build should be offered");
        // Only plan items can be removed.
        QVERIFY(!human.cleanup(QJsonArray{QStringLiteral("installation:") + stable.id}).value(QStringLiteral("ok")).toBool());
        QVERIFY(!human.cleanup(QJsonArray{QStringLiteral("path:") + m_system}).value(QStringLiteral("ok")).toBool());
        // An agent can't remove Stable through cleanup either.
        QVERIFY(!Service(home(), agent()).cleanup(QJsonArray{QStringLiteral("installation:") + stable.id}).value(QStringLiteral("ok")).toBool());

        // Removing an offered build takes its disposable profile with it and
        // leaves Stable's files and profile alone.
        QJsonObject offered;
        for (const QJsonValue &v : items) {
            if (v.toObject().value(QStringLiteral("kind")).toString() == QLatin1String("installation")) {
                offered = v.toObject();
            }
        }
        QVERIFY(!offered.isEmpty());
        const Installation doomed = *Registry(home()).installation(offered.value(QStringLiteral("installation")).toString()).value;
        QCOMPARE(offered.value(QStringLiteral("profile")).toString(), doomed.profilePath);
        QVERIFY(QFileInfo::exists(doomed.profilePath));
        human.setInlineWorkers(true);
        const Operation op = operationOf(human.cleanup(QJsonArray{offered.value(QStringLiteral("id"))}));
        QCOMPARE(op.state, QStringLiteral("succeeded"));
        QVERIFY(!QFileInfo::exists(doomed.root(home())));
        QVERIFY(!QFileInfo::exists(doomed.profilePath));
        QVERIFY(!Registry(home()).installation(doomed.id).ok());
        QVERIFY(QFileInfo::exists(stable.root(home())));
        QVERIFY(QFileInfo::exists(QDir(m_system).filePath(QStringLiteral("archivist.db"))));
        QVERIFY(QFileInfo::exists(pinned.root(home())));
    }
};

QTEST_GUILESS_MAIN(ForgeCoreTest)
#include "forge_core_test.moc"
