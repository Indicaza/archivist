#include "Core/Support/app_profile.h"
#include "Core/Support/secret_store.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

// The disposable profile the Observatory UI Lab runs in.
class AppProfileTest : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("ARCHIVIST_DB_PATH");
    }

    void inactiveWithoutTheVariable()
    {
        QVERIFY(!AppProfile::active());
        QVERIFY(AppProfile::directory().isEmpty());
        QVERIFY(!AppProfile::contains(QDir::tempPath()));
    }

    void keepsDataInsideTheProfile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", dir.path().toUtf8());

        QVERIFY(AppProfile::active());
        QCOMPARE(AppProfile::dataLocation(), QDir::cleanPath(dir.path()));
        // Never the repository's database, even when it exists.
        QCOMPARE(CoreRuntime::defaultDatabasePath(), QDir(dir.path()).filePath(QStringLiteral("archivist.db")));
        QVERIFY(AppProfile::contains(CoreRuntime::defaultDatabasePath()));
        QVERIFY(AppProfile::contains(QDir(dir.path()).filePath(QStringLiteral("not/yet/made.json"))));
        QVERIFY(!AppProfile::contains(QDir(dir.path()).filePath(QStringLiteral("../elsewhere.db"))));
        QVERIFY(!AppProfile::contains(dir.path() + QStringLiteral("-sibling/archivist.db")));

        QVERIFY(AppProfile::isolateSettings());
        QSettings settings;
        settings.setValue(QStringLiteral("lab/check"), 1);
        settings.sync();
        QVERIFY2(AppProfile::contains(settings.fileName()), qPrintable(settings.fileName()));
    }

    // A test run never reads or changes the person's own Keychain items:
    // secrets go to the profile's settings file on every platform.
    void secretsStayInTheProfile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // QSettings() needs the names main() sets.
        QCoreApplication::setOrganizationName(QStringLiteral("Archivist"));
        QCoreApplication::setApplicationName(QStringLiteral("Archivist"));
        qputenv("ARCHIVIST_PROFILE_DIR", dir.path().toUtf8());
        QVERIFY(AppProfile::isolateSettings());

        const QString account = QStringLiteral("archivist-profile-test");
        QVERIFY(SecretStore::read(account).isEmpty());
        QString error;
        QVERIFY2(SecretStore::write(account, QStringLiteral("disposable"), &error), qPrintable(error));
        QCOMPARE(SecretStore::read(account), QStringLiteral("disposable"));
        QCOMPARE(SecretStore::locationName(), QStringLiteral("test profile settings"));
        {
            QSettings settings;
            QVERIFY2(AppProfile::contains(settings.fileName()), qPrintable(settings.fileName()));
            QCOMPARE(settings.value(QStringLiteral("secrets/") + account).toString(), QStringLiteral("disposable"));
        }
        SecretStore::remove(account);
        QVERIFY(SecretStore::read(account).isEmpty());
    }

    void anExplicitDatabaseStillWins()
    {
        QTemporaryDir dir;
        qputenv("ARCHIVIST_PROFILE_DIR", dir.path().toUtf8());
        qputenv("ARCHIVIST_DB_PATH", "/somewhere/else.db");
        // The UI Lab rejects this one: it is outside the profile.
        QCOMPARE(CoreRuntime::defaultDatabasePath(), QStringLiteral("/somewhere/else.db"));
        QVERIFY(!AppProfile::contains(CoreRuntime::defaultDatabasePath()));
    }
};

QTEST_GUILESS_MAIN(AppProfileTest)
#include "core_app_profile_test.moc"
