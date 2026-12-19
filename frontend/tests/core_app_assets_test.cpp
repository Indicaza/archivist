#include "Core/Support/app_assets.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

// Where the app finds the IDE bundle and the Observatory page on each
// platform's layout.
class AppAssetsTest : public QObject
{
    Q_OBJECT

    static void page(const QString &dir)
    {
        QVERIFY(QDir().mkpath(dir));
        QFile file(QDir(dir).filePath(QStringLiteral("index.html")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<!doctype html><html></html>");
    }

    static const char *variable() { return "ARCHIVIST_APP_ASSETS_TEST_DIR"; }

    static AppAssets::Location find(const QString &appDir, const QString &repository = QStringLiteral("/nonexistent-repository"))
    {
        return AppAssets::locate(QStringLiteral("ide"), QStringLiteral("index.html"), QString::fromLatin1(variable()),
                                 QStringLiteral("frontend/dist/ide"), appDir, repository);
    }

private slots:
    void cleanup()
    {
        qunsetenv(variable());
    }

    void theMacBundleUsesResources()
    {
        QTemporaryDir root;
        const QString app = root.filePath(QStringLiteral("Archivist.app/Contents/MacOS"));
        QVERIFY(QDir().mkpath(app));
        page(root.filePath(QStringLiteral("Archivist.app/Contents/Resources/ide")));

        const AppAssets::Location location = find(app);
        QCOMPARE(location.source, QStringLiteral("bundle"));
        QCOMPARE(location.path, QDir::cleanPath(root.filePath(QStringLiteral("Archivist.app/Contents/Resources/ide"))));
    }

    void aStagedBuildOrWindowsInstallUsesResourcesBesideTheApp()
    {
        QTemporaryDir root;
        page(root.filePath(QStringLiteral("resources/ide")));

        const AppAssets::Location location = find(root.path());
        QCOMPARE(location.source, QStringLiteral("staged"));
        QCOMPARE(location.path, QDir::cleanPath(root.filePath(QStringLiteral("resources/ide"))));
    }

    void aLinuxInstallUsesShare()
    {
        QTemporaryDir root;
        QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("bin"))));
        page(root.filePath(QStringLiteral("share/archivist/ide")));

        const AppAssets::Location location = find(root.filePath(QStringLiteral("bin")));
        QCOMPARE(location.source, QStringLiteral("installed"));
        QCOMPARE(location.path, QDir::cleanPath(root.filePath(QStringLiteral("share/archivist/ide"))));
    }

    void devBuildsFallBackToTheRepository()
    {
        QTemporaryDir root;
        QTemporaryDir repository;
        page(repository.filePath(QStringLiteral("frontend/dist/ide")));

        const AppAssets::Location location = find(root.path(), repository.path());
        QCOMPARE(location.source, QStringLiteral("repository"));
        QCOMPARE(location.path, QDir::cleanPath(repository.filePath(QStringLiteral("frontend/dist/ide"))));
    }

    void aStagedCopyComesBeforeTheRepository()
    {
        QTemporaryDir root;
        QTemporaryDir repository;
        page(root.filePath(QStringLiteral("resources/ide")));
        page(repository.filePath(QStringLiteral("frontend/dist/ide")));

        QCOMPARE(find(root.path(), repository.path()).source, QStringLiteral("staged"));
    }

    void aFolderWithoutTheMarkerIsSkipped()
    {
        QTemporaryDir root;
        // bin/resources/ide exists but has no index.html.
        QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("bin/resources/ide"))));
        page(root.filePath(QStringLiteral("share/archivist/ide")));

        const AppAssets::Location location = find(root.filePath(QStringLiteral("bin")));
        QCOMPARE(location.source, QStringLiteral("installed"));
    }

    void nothingFoundListsEveryPlaceSearched()
    {
        QTemporaryDir root;
        QTemporaryDir repository;
        const AppAssets::Location location = find(root.path(), repository.path());
        QVERIFY(location.path.isEmpty());
        QVERIFY(location.source.isEmpty());
        QCOMPARE(location.searched.size(), 4);
        QVERIFY(location.searched.contains(QDir::cleanPath(root.filePath(QStringLiteral("resources/ide")))));
        QVERIFY(location.searched.contains(QDir::cleanPath(repository.filePath(QStringLiteral("frontend/dist/ide")))));
        QVERIFY(AppAssets::describeSearch(location).startsWith(QStringLiteral("Looked in: ")));
    }

    void anOverrideWinsEvenWhenEmpty()
    {
        QTemporaryDir root;
        page(root.filePath(QStringLiteral("resources/ide")));
        const QString override = root.filePath(QStringLiteral("custom"));
        qputenv(variable(), override.toUtf8());

        const AppAssets::Location location = find(root.path());
        QCOMPARE(location.source, QStringLiteral("environment"));
        QCOMPARE(location.path, QDir::cleanPath(override));
        QCOMPARE(location.searched, QStringList{QDir::cleanPath(override)});
    }
};

QTEST_GUILESS_MAIN(AppAssetsTest)
#include "core_app_assets_test.moc"
