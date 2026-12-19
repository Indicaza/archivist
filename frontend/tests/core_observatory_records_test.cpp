#include "Core/Domains/Observatory/observatory_control.h"
#include "Core/Domains/Observatory/observatory_records.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <filesystem>
#include <system_error>

// The IDE host's read-only view of Observatory records for the dashboard
// panel. These mirror the Node dashboard server's tests.
class ObservatoryRecordsTest : public QObject
{
    Q_OBJECT

private:
    static constexpr auto Build = "20261021T090000-000Z-build-00000b";
    static constexpr auto Broken = "20261028T100000-000Z-ui-sidebar-000014";

    static void write(const QString &path, const QByteArray &content)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(content);
    }

    QTemporaryDir m_root;

    QString run(const QString &runId) const
    {
        return QDir(m_root.path()).filePath(QStringLiteral("runs/") + runId);
    }

    static QJsonObject json(const Observatory::Response &response)
    {
        return QJsonDocument::fromJson(response.body).object();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_root.isValid());
        write(run(Build) + QStringLiteral("/summary.json"),
            R"({"schemaVersion":1,"kind":"build","label":"fixture: build","totalDurationMs":12000,
                "artifacts":{"log":"build.log","escape":"../../outside.txt","absolute":"/etc/hosts","gone":"missing.log","link":"link.log"}})");
        write(run(Build) + QStringLiteral("/build.log"), "line 1\n<script>alert(1)</script>\n");
        write(run(Broken) + QStringLiteral("/summary.json"), "{ this is not json");
        write(QDir(m_root.path()).filePath(QStringLiteral("outside.txt")), "private");
        // A real symbolic link out of the run (QFile::link makes a harmless
        // shell shortcut on Windows). Without Developer Mode or elevation
        // Windows refuses it, and the artifact is simply missing: 404 too.
        std::error_code linkError;
        std::filesystem::create_symlink(
            QDir(m_root.path()).filePath(QStringLiteral("outside.txt")).toStdWString(),
            (run(Build) + QStringLiteral("/link.log")).toStdWString(),
            linkError
        );
#ifndef Q_OS_WIN
        QVERIFY2(!linkError, linkError.message().c_str());
#endif
        QDir().mkpath(QDir(m_root.path()).filePath(QStringLiteral("runs/not-a-run")));
    }

    void cleanup()
    {
        qunsetenv("ARCHIVIST_OBSERVATORY_DIR");
    }

    void listsRawSummariesNewestFirst()
    {
        const Observatory::Response response = Observatory::handle(m_root.path(), QString(), QStringLiteral("api/runs"));
        QCOMPARE(response.status, 200);
        const QJsonObject body = json(response);
        QCOMPARE(body.value(QStringLiteral("root")).toString(), m_root.path());
        const QJsonArray runs = body.value(QStringLiteral("runs")).toArray();
        QCOMPARE(runs.size(), 2);  // not-a-run is ignored
        QCOMPARE(runs.at(0).toObject().value(QStringLiteral("runId")).toString(), QString::fromLatin1(Broken));
        QVERIFY(runs.at(0).toObject().value(QStringLiteral("summary")).isNull());
        QVERIFY(runs.at(0).toObject().value(QStringLiteral("error")).toString().startsWith(QStringLiteral("summary.json is unreadable")));
        const QJsonObject build = runs.at(1).toObject();
        QCOMPARE(build.value(QStringLiteral("summary")).toObject().value(QStringLiteral("totalDurationMs")).toInt(), 12000);
        QVERIFY(build.value(QStringLiteral("error")).isNull());
    }

    // A long history is cut to the newest runs plus those a baseline names,
    // and the body says how many were left out (as the Node server does).
    void aLongHistoryListsTheNewestAndTheBaselineRuns()
    {
        QTemporaryDir root;
        const auto make = [&](const QString &runId) {
            write(QDir(root.path()).filePath(QStringLiteral("runs/%1/summary.json").arg(runId)), R"({"schemaVersion":1,"kind":"build"})");
        };
        const QStringList ids{
            QStringLiteral("20261001T000000-000Z-build-000001"), QStringLiteral("20261002T000000-000Z-build-000002"),
            QStringLiteral("20261003T000000-000Z-build-000003"), QStringLiteral("20261004T000000-000Z-build-000004"),
            QStringLiteral("20261005T000000-000Z-build-000005"),
        };
        for (const QString &id : ids) {
            make(id);
        }
        write(QDir(root.path()).filePath(QStringLiteral("baselines.json")),
              R"({"schema":"archivist.observatory.baselines","baselines":{"build.incremental":{"runIds":["20261001T000000-000Z-build-000001","20261099T000000-000Z-build-00dead"]}}})");

        const QJsonObject body = json(Observatory::runsListing(root.path(), 2));
        QStringList listed;
        for (const QJsonValue &entry : body.value(QStringLiteral("runs")).toArray()) {
            listed.append(entry.toObject().value(QStringLiteral("runId")).toString());
        }
        QCOMPARE(listed, (QStringList{ids[4], ids[3], ids[0]}));
        QCOMPARE(body.value(QStringLiteral("total")).toInt(), 5);
        QCOMPARE(body.value(QStringLiteral("omitted")).toInt(), 2);
        QCOMPARE(body.value(QStringLiteral("limit")).toInt(), 2);
        QCOMPARE(json(Observatory::runsListing(root.path())).value(QStringLiteral("omitted")).toInt(), 0);
    }

    void aMissingFolderListsNothing()
    {
        const QJsonObject body = json(Observatory::runsListing(QDir(m_root.path()).filePath(QStringLiteral("nowhere"))));
        QCOMPARE(body.value(QStringLiteral("runs")).toArray().size(), 0);
    }

    void servesListedArtifactsAsText()
    {
        const Observatory::Response response = Observatory::handle(m_root.path(), QString(), QStringLiteral("api/runs/%1/artifacts/log").arg(QString::fromLatin1(Build)));
        QCOMPARE(response.status, 200);
        QVERIFY(response.contentType.startsWith("text/plain"));
        QCOMPARE(response.body, QByteArray("line 1\n<script>alert(1)</script>\n"));
        QVERIFY(response.headers.contains("X-Content-Type-Options: nosniff"));
    }

    void refusesEverythingElse()
    {
        const QString build = QString::fromLatin1(Build);
        const auto status = [this](const QString &path) {
            return Observatory::handle(m_root.path(), QString(), path).status;
        };
        QCOMPARE(status(QStringLiteral("api/runs/not-a-run/artifacts/log")), 400);
        QCOMPARE(status(QStringLiteral("api/runs/../../x/artifacts/log")), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/summary").arg(build)), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/escape").arg(build)), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/absolute").arg(build)), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/gone").arg(build)), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/link").arg(build)), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1/artifacts/log").arg(QString::fromLatin1(Broken))), 404);
        QCOMPARE(status(QStringLiteral("api/runs/%1").arg(build)), 404);
    }

    void servesOnlyThePageFiles()
    {
        QTemporaryDir page;
        write(QDir(page.path()).filePath(QStringLiteral("index.html")), "<!doctype html>");
        write(QDir(page.path()).filePath(QStringLiteral("app.js")), "start()");
        write(QDir(page.path()).filePath(QStringLiteral("secret.txt")), "no");

        const Observatory::Response index = Observatory::handle(m_root.path(), page.path(), QString());
        QCOMPARE(index.status, 200);
        QVERIFY(index.contentType.startsWith("text/html"));
        QVERIFY(std::any_of(index.headers.cbegin(), index.headers.cend(), [](const QByteArray &header) {
            return header.startsWith("Content-Security-Policy: default-src 'self'");
        }));
        QCOMPARE(Observatory::handle(m_root.path(), page.path(), QStringLiteral("app.js")).contentType, QByteArray("text/javascript; charset=utf-8"));
        QCOMPARE(Observatory::handle(m_root.path(), page.path(), QStringLiteral("secret.txt")).status, 404);
        QCOMPARE(Observatory::handle(m_root.path(), page.path(), QStringLiteral("../index.html")).status, 404);
        QCOMPARE(Observatory::handle(m_root.path(), page.path(), QStringLiteral("charts.js")).status, 404);  // listed but absent
        QCOMPARE(Observatory::handle(m_root.path(), QString(), QStringLiteral("index.html")).status, 404);
    }

    void readsBaselinesAndBudgets()
    {
        QTemporaryDir page;
        QTemporaryDir root;
        // Budgets fall back to the repository copy two folders above the page.
        QDir().mkpath(QDir(page.path()).filePath(QStringLiteral("dashboard/public")));
        write(QDir(page.path()).filePath(QStringLiteral("budgets.json")), R"({"schemaVersion":1,"categories":{}})");
        const QString pagePath = QDir(page.path()).filePath(QStringLiteral("dashboard/public"));

        QJsonObject body = json(Observatory::handle(root.path(), pagePath, QStringLiteral("api/baselines")));
        QVERIFY(body.value(QStringLiteral("baselines")).isNull());
        QVERIFY(body.value(QStringLiteral("baselinesError")).isNull());
        QCOMPARE(body.value(QStringLiteral("budgets")).toObject().value(QStringLiteral("schemaVersion")).toInt(), 1);
        QVERIFY(body.value(QStringLiteral("budgetsSource")).toString().endsWith(QStringLiteral("budgets.json")));

        // A local budgets file wins; a damaged baselines file is reported, not served.
        write(QDir(root.path()).filePath(QStringLiteral("budgets.json")), R"({"schemaVersion":1,"local":true})");
        write(QDir(root.path()).filePath(QStringLiteral("baselines.json")), "{ broken");
        body = json(Observatory::handle(root.path(), pagePath, QStringLiteral("api/baselines")));
        QVERIFY(body.value(QStringLiteral("budgets")).toObject().value(QStringLiteral("local")).toBool());
        QVERIFY(body.value(QStringLiteral("baselines")).isNull());
        QVERIFY(body.value(QStringLiteral("baselinesError")).toString().contains(QStringLiteral("baselines.json")));
    }

    void runIds()
    {
        QVERIFY(Observatory::isRunId(QString::fromLatin1(Build)));
        QVERIFY(!Observatory::isRunId(QStringLiteral("../20261021T090000-000Z-build-00000b")));
        QVERIFY(!Observatory::isRunId(QString()));
    }

    // The panel's test controls: the key, the operation names, and the hand-off
    // to scripts/observatory (the controller itself is tested in Node).
    void controlKeysAndOperationNames()
    {
        const QByteArray key = Observatory::newControlToken();
        QVERIFY(key.size() >= 32);
        QVERIFY(key != Observatory::newControlToken());
        QVERIFY(Observatory::sameControlToken(key, key));
        // Change the last character to one it is not (a random key ends in
        // "x" now and then, which made this check fail about 1 run in 64).
        QByteArray altered = key;
        altered.back() = altered.back() == 'x' ? 'y' : 'x';
        QVERIFY(!Observatory::sameControlToken(altered, key));
        QVERIFY(!Observatory::sameControlToken(QByteArray(), QByteArray()));
        QVERIFY(Observatory::isControlOperationName(QStringLiteral("observatory.tests.run")));
        QVERIFY(Observatory::isControlOperationName(QStringLiteral("observatory.capabilities")));
        QVERIFY(!Observatory::isControlOperationName(QStringLiteral("observatory.tests.run; rm -rf /")));
        QVERIFY(!Observatory::isControlOperationName(QStringLiteral("../cli.mjs")));
        QVERIFY(!Observatory::isControlOperationName(QStringLiteral("--help")));

        const Observatory::Response refused = Observatory::runControlOperation(m_root.path(), QStringLiteral("--eval"), "{}");
        QCOMPARE(refused.status, 404);
        QCOMPARE(json(refused).value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("unknown-operation"));
    }

    void runsControlOperationsThroughTheScript()
    {
        if (Observatory::controlScriptPath().isEmpty() || Observatory::nodeExecutable().isEmpty()) {
            QSKIP("Needs a development build and node on PATH.");
        }
        const QJsonObject list = json(Observatory::runControlOperation(m_root.path(), QStringLiteral("observatory.scenarios.list"), "{}"));
        QVERIFY(list.value(QStringLiteral("ok")).toBool());
        QVERIFY(!list.value(QStringLiteral("result")).toObject().value(QStringLiteral("scenarios")).toArray().isEmpty());

        const QJsonObject bad = json(Observatory::runControlOperation(m_root.path(), QStringLiteral("observatory.tests.run"), R"({"repeat":99})"));
        QVERIFY(!bad.value(QStringLiteral("ok")).toBool());
        QCOMPARE(bad.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("invalid-input"));
    }

    void rootFollowsTheEnvironment()
    {
        qputenv("ARCHIVIST_OBSERVATORY_DIR", m_root.path().toUtf8());
        QCOMPARE(Observatory::defaultRoot(), QDir::cleanPath(m_root.path()));
        qunsetenv("ARCHIVIST_OBSERVATORY_DIR");
        QVERIFY(Observatory::defaultRoot().toLower().contains(QStringLiteral("observatory")));
    }
};

QTEST_GUILESS_MAIN(ObservatoryRecordsTest)

#include "core_observatory_records_test.moc"
