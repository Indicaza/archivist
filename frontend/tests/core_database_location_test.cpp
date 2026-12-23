#include "Core/Support/database_location.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

// M1 7f: which database the app opens. Each fixture is a temporary
// checkout and app data folder; nothing here touches a real Library.
class DatabaseLocationTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_root;
    QString m_checkout;
    QString m_appData;

    QString repositoryDatabase() const
    {
        return QDir(m_checkout).filePath(QStringLiteral("backend/data/archivist.db"));
    }

    QString appDataDatabase() const
    {
        return QDir(m_appData).filePath(QStringLiteral("archivist.db"));
    }

    static void touch(const QString &path)
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("SQLite format 3");
    }

    DatabaseLocationInputs inputs() const
    {
        DatabaseLocationInputs result;
        result.repositoryRoot = m_checkout;
        result.appDataDirectory = m_appData;
        return result;
    }

private slots:
    void init()
    {
        QVERIFY(m_root.isValid());
        static int fixture = 0;
        ++fixture;
        m_checkout = QDir(m_root.path()).filePath(QStringLiteral("checkout-%1").arg(fixture));
        m_appData = QDir(m_root.path()).filePath(QStringLiteral("appdata-%1").arg(fixture));
        QVERIFY(QDir().mkpath(m_checkout));
    }

    // A local profile other than the default one opens only its own
    // database, even with the development and app-data databases present.
    void aLocalProfileUsesItsOwnFolder()
    {
        touch(repositoryDatabase());
        touch(appDataDatabase());
        DatabaseLocationInputs given = inputs();
        given.localProfileDirectory = QDir(m_appData).filePath(QStringLiteral("profiles/p1"));
        const DatabaseLocation location = DatabaseLocations::resolve(given);
        QCOMPARE(location.source, QStringLiteral("local-profile"));
        QCOMPARE(location.path, QDir(given.localProfileDirectory).filePath(QStringLiteral("archivist.db")));
        QVERIFY(location.unused.isEmpty());
        QVERIFY(location.notice.isEmpty());

        given.explicitPath = QDir(m_root.path()).filePath(QStringLiteral("explicit.db"));
        QCOMPARE(DatabaseLocations::resolve(given).source, QStringLiteral("environment"));
    }

    void neitherExistsUsesAppData()
    {
        const DatabaseLocation location = DatabaseLocations::resolve(inputs());
        QCOMPARE(location.path, appDataDatabase());
        QCOMPARE(location.source, QStringLiteral("app-data"));
        QVERIFY(location.unused.isEmpty());
        QVERIFY(location.notice.isEmpty());
        // Nothing is created by asking.
        QVERIFY(!QFileInfo::exists(appDataDatabase()));
        QVERIFY(!QFileInfo::exists(repositoryDatabase()));
    }

    void appDataOnly()
    {
        touch(appDataDatabase());
        const DatabaseLocation location = DatabaseLocations::resolve(inputs());
        QCOMPARE(location.path, appDataDatabase());
        QCOMPARE(location.source, QStringLiteral("app-data"));
        QVERIFY(location.notice.isEmpty());
    }

    void legacyOnlyKeepsTheDevelopmentDatabase()
    {
        touch(repositoryDatabase());
        const DatabaseLocation location = DatabaseLocations::resolve(inputs());
        QCOMPARE(location.path, repositoryDatabase());
        QCOMPARE(location.source, QStringLiteral("repository"));
        QVERIFY(location.unused.isEmpty());
        QVERIFY(location.notice.isEmpty());
        // The key may still come from backend/.env beside it.
        QCOMPARE(QFileInfo(location.envFile).absoluteFilePath(), QDir(m_checkout).filePath(QStringLiteral("backend/.env")));
    }

    void bothPicksTheDevelopmentDatabaseAndSaysSo()
    {
        touch(repositoryDatabase());
        touch(appDataDatabase());
        const DatabaseLocation location = DatabaseLocations::resolve(inputs());
        QCOMPARE(location.path, repositoryDatabase());
        QCOMPARE(location.unused, QStringList {appDataDatabase()});
        QVERIFY2(location.notice.contains(QDir::toNativeSeparators(appDataDatabase())), qPrintable(location.notice));
    }

    void releaseBuildsNeverLookInTheCheckout()
    {
        touch(repositoryDatabase());
        DatabaseLocationInputs release = inputs();
        release.repositoryRoot.clear();
        const DatabaseLocation location = DatabaseLocations::resolve(release);
        QCOMPARE(location.path, appDataDatabase());
        QCOMPARE(location.source, QStringLiteral("app-data"));
    }

    void anExplicitPathWins()
    {
        touch(repositoryDatabase());
        touch(appDataDatabase());
        DatabaseLocationInputs explicitInputs = inputs();
        explicitInputs.explicitPath = QDir(m_root.path()).filePath(QStringLiteral("chosen/archivist.db"));
        const DatabaseLocation location = DatabaseLocations::resolve(explicitInputs);
        QCOMPARE(location.path, explicitInputs.explicitPath);
        QCOMPARE(location.source, QStringLiteral("environment"));
        QCOMPARE(location.unused.size(), 2);
        QVERIFY(!location.notice.isEmpty());

        // Naming the usual database explicitly is not a conflict.
        explicitInputs.explicitPath = repositoryDatabase();
        const DatabaseLocation same = DatabaseLocations::resolve(explicitInputs);
        QCOMPARE(same.unused, QStringList {appDataDatabase()});
    }

    void aProfileNeverFallsBackToThePersonsDatabase()
    {
        touch(repositoryDatabase());
        touch(appDataDatabase());
        DatabaseLocationInputs profileInputs = inputs();
        profileInputs.profileDirectory = QDir(m_root.path()).filePath(QStringLiteral("profile"));
        const DatabaseLocation location = DatabaseLocations::resolve(profileInputs);
        QCOMPARE(location.path, QDir(profileInputs.profileDirectory).filePath(QStringLiteral("archivist.db")));
        QCOMPARE(location.source, QStringLiteral("profile"));
        QVERIFY(location.unused.isEmpty());
        QVERIFY(location.notice.isEmpty());
        // The .env lookup lands beside the profile, never in the checkout.
        QVERIFY(!location.envFile.startsWith(m_checkout));

        // An explicit path outside the profile breaks isolation; say so.
        profileInputs.explicitPath = appDataDatabase();
        const DatabaseLocation leaking = DatabaseLocations::resolve(profileInputs);
        QCOMPARE(leaking.source, QStringLiteral("environment"));
        QVERIFY2(leaking.notice.contains(QStringLiteral("not isolated")), qPrintable(leaking.notice));
    }

    void aRestartOpensTheSameDatabase()
    {
        // First launch on a fresh machine creates the app data database;
        // the next launch must pick it again, not anything else.
        const DatabaseLocation first = DatabaseLocations::resolve(inputs());
        touch(first.path);
        const DatabaseLocation second = DatabaseLocations::resolve(inputs());
        QCOMPARE(second.path, first.path);
        QCOMPARE(second.source, first.source);

        // A developer with a checkout database keeps it across restarts,
        // even after the app data one appears.
        touch(repositoryDatabase());
        const DatabaseLocation development = DatabaseLocations::resolve(inputs());
        QCOMPARE(development.path, repositoryDatabase());
        QCOMPARE(DatabaseLocations::resolve(inputs()).path, development.path);
    }

    void rollingBackMatchesThePreviousRule()
    {
        // The rule before 7f, written out: explicit, profile, existing
        // repository database, app data. Every fixture must agree with it,
        // so going back to an older build opens the same database.
        const auto previousRule = [](const DatabaseLocationInputs &in) {
            if (!in.explicitPath.isEmpty()) return in.explicitPath;
            if (!in.profileDirectory.isEmpty()) return QDir(in.profileDirectory).filePath(QStringLiteral("archivist.db"));
            const QString repository = QDir(in.repositoryRoot).filePath(QStringLiteral("backend/data/archivist.db"));
            if (!in.repositoryRoot.isEmpty() && QFileInfo::exists(repository)) return repository;
            return QDir(in.appDataDirectory).filePath(QStringLiteral("archivist.db"));
        };
        for (const bool repository : {false, true}) {
            for (const bool appData : {false, true}) {
                QFile::remove(repositoryDatabase());
                QFile::remove(appDataDatabase());
                if (repository) touch(repositoryDatabase());
                if (appData) touch(appDataDatabase());
                QCOMPARE(DatabaseLocations::resolve(inputs()).path, previousRule(inputs()));
            }
        }
    }
};

QTEST_GUILESS_MAIN(DatabaseLocationTest)
#include "core_database_location_test.moc"
