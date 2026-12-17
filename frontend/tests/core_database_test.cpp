#include "Core/core_error.h"
#include "Core/core_runtime.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Observatory/live_session.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>


namespace {
QString migrationResources()
{
    return QString::fromLatin1(CoreDatabase::migrationResourceDirectory);
}

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

// The bundled migrations up to and including `version`, copied to `target`
// with a trimmed manifest, so a database can stop at an older schema.
bool copyMigrationsUpTo(int version, const QString &target)
{
    const QDir source(migrationResources());
    QJsonObject manifest = readJson(source.filePath(QStringLiteral("migrations.json")));
    QJsonArray kept;
    for (const QJsonValue &value : manifest.value(QStringLiteral("migrations")).toArray()) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("version")).toInt() > version) {
            continue;
        }
        const QString file = entry.value(QStringLiteral("file")).toString();
        if (!QFile::copy(source.filePath(file), QDir(target).filePath(file))) {
            return false;
        }
        kept.append(entry);
    }
    manifest.insert(QStringLiteral("migrations"), kept);
    manifest.insert(QStringLiteral("latestVersion"), version);
    QFile out(QDir(target).filePath(QStringLiteral("migrations.json")));
    return out.open(QIODevice::WriteOnly) && out.write(QJsonDocument(manifest).toJson()) > 0;
}

// Every table, index, trigger and view with its SQL, in a stable order.
QStringList schemaOf(CoreDatabase &database)
{
    QStringList schema;
    const auto rows = database.prepare(QStringLiteral(
        "SELECT type, name, tbl_name, sql FROM sqlite_master ORDER BY type, name"
    )).all();
    for (const QVariantMap &row : rows) {
        schema.append(QStringLiteral("%1 %2 on %3: %4").arg(
            row.value(QStringLiteral("type")).toString(),
            row.value(QStringLiteral("name")).toString(),
            row.value(QStringLiteral("tbl_name")).toString(),
            row.value(QStringLiteral("sql")).toString()
        ));
    }
    return schema;
}

int countOf(CoreDatabase &database, const QString &sql)
{
    return database.prepare(sql).scalar().toInt();
}
}

class CoreDatabaseTest final : public QObject
{
    Q_OBJECT

private slots:
    // While recording, each job is a db.<kind> span with its queue wait,
    // execution and callback delay as children: a fast write queued behind
    // a slow one waits, but doesn't execute slowly. Reads run on the calling
    // thread. Names are operation names, never SQL or its parameters.
    void queueWaitAndExecutionAreMeasuredApart()
    {
        QTemporaryDir directory;
        CoreRuntime runtime;
        QVERIFY(runtime.start(directory.filePath(QStringLiteral("archivist.db"))));
        runtime.reader().exec(QStringLiteral("CREATE TABLE t (v TEXT)"));
        Live::Session session;
        session.reset(LiveEvents::nowNs());
        LiveEvents::setSink(&session);

        int delivered = 0;
        runtime.write([](CoreDatabase &database) {
            QThread::msleep(150);
            database.exec(QStringLiteral("INSERT INTO t (v) VALUES ('secret-value')"));
            return QVariant();
        }, this, [&](const CoreResult &) { ++delivered; }, "slow-write");
        runtime.write([](CoreDatabase &) { return QVariant(QVariantList{1, 2, 3}); }, this, [&](const CoreResult &) { ++delivered; }, "fast-write");
        runtime.read([](CoreDatabase &) -> QVariant { throw CoreError(QStringLiteral("no")); }, this, [&](const CoreResult &) { ++delivered; });
        QTRY_COMPARE(delivered, 3);
        LiveEvents::setSink(nullptr);

        const QJsonArray events = Live::eventsJson(session.snapshot()).value(QStringLiteral("events")).toArray();
        QHash<quint64, QJsonObject> jobs;
        QMultiHash<quint64, QJsonObject> children;
        for (const QJsonValue &value : events) {
            const QJsonObject event = value.toObject();
            if (event.value(QStringLiteral("category")).toString() != QLatin1String("db")) {
                continue;
            }
            const quint64 parent = static_cast<quint64>(event.value(QStringLiteral("parent")).toDouble());
            if (parent) {
                children.insert(parent, event);
            } else {
                jobs.insert(static_cast<quint64>(event.value(QStringLiteral("id")).toDouble()), event);
            }
        }
        QCOMPARE(jobs.size(), 3);
        const auto child = [&](quint64 job, const char *name) {
            for (const QJsonObject &event : children.values(job)) {
                if (event.value(QStringLiteral("name")).toString() == QLatin1String(name)) {
                    return event;
                }
            }
            return QJsonObject();
        };
        bool sawFast = false, sawRead = false;
        for (auto it = jobs.constBegin(); it != jobs.constEnd(); ++it) {
            const QJsonObject fields = it.value().value(QStringLiteral("fields")).toObject();
            const QString op = fields.value(QStringLiteral("op")).toString();
            if (op == QLatin1String("fast-write")) {
                sawFast = true;
                QVERIFY2(child(it.key(), "queue-wait").value(QStringLiteral("durationMs")).toDouble() >= 100, "waited behind the slow write");
                QVERIFY(child(it.key(), "execute").value(QStringLiteral("durationMs")).toDouble() < 50);
                QCOMPARE(child(it.key(), "execute").value(QStringLiteral("thread")).toString(), QStringLiteral("ArchivistCoreWriter"));
                QCOMPARE(fields.value(QStringLiteral("rows")).toInt(), 3);
                QVERIFY(!child(it.key(), "callback-delay").isEmpty());
            }
            if (it.value().value(QStringLiteral("name")).toString() == QLatin1String("read")) {
                sawRead = true;
                QCOMPARE(op, QStringLiteral("CoreDatabaseTest"));
                QCOMPARE(child(it.key(), "execute").value(QStringLiteral("thread")).toString(), QStringLiteral("main"));
                QCOMPARE(it.value().value(QStringLiteral("ok")).toBool(), false);
                QCOMPARE(fields.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
            }
        }
        QVERIFY(sawFast && sawRead);
        QVERIFY(!QJsonDocument(events).toJson().contains("secret-value"));
        QVERIFY(!QJsonDocument(events).toJson().contains("INSERT"));
    }

    void migratesAnEmptyDatabaseToTheLatestSchema()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));

        const int latest = CoreDatabase::latestBundledVersion();
        QVERIFY(latest >= 20);
        QCOMPARE(database.runMigrations(), latest);
        QCOMPARE(database.userVersion(), latest);
        QCOMPARE(database.runMigrations(), 0);

        for (const char *table : {"collections", "chats", "messages", "libraries",
                                  "library_chunk_search", "ai_runs", "ai_edit_operations"}) {
            QVERIFY2(database.tableExists(QString::fromLatin1(table)), table);
        }

        QVERIFY(database.hasCompileOption(QStringLiteral("ENABLE_FTS5")));
        QCOMPARE(
            database.prepare(QStringLiteral("PRAGMA journal_mode")).scalar().toString(),
            QStringLiteral("wal")
        );
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA foreign_keys")).scalar().toInt(), 1);
    }

    // M1 6a: a shipped migration never changes. The bytes, versions and
    // foreign-key flags are frozen in tests/fixtures/migrations-baseline.json;
    // newer versions may follow them, none may be edited or dropped.
    void shippedMigrationsMatchTheFrozenBaseline()
    {
        const QJsonObject baseline = readJson(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/migrations-baseline.json"));
        const QJsonArray frozen = baseline.value(QStringLiteral("migrations")).toArray();
        QCOMPARE(frozen.size(), 24);

        const QDir source(migrationResources());
        const QJsonObject manifest = readJson(source.filePath(QStringLiteral("migrations.json")));
        const QJsonArray bundled = manifest.value(QStringLiteral("migrations")).toArray();
        QVERIFY(bundled.size() >= frozen.size());
        QCOMPARE(manifest.value(QStringLiteral("latestVersion")).toInt(), CoreDatabase::latestBundledVersion());

        for (qsizetype index = 0; index < frozen.size(); ++index) {
            const QJsonObject expected = frozen.at(index).toObject();
            const QJsonObject actual = bundled.at(index).toObject();
            const QByteArray label = expected.value(QStringLiteral("file")).toString().toUtf8();
            QVERIFY2(actual.value(QStringLiteral("version")) == expected.value(QStringLiteral("version")), label);
            QVERIFY2(actual.value(QStringLiteral("file")) == expected.value(QStringLiteral("file")), label);
            QVERIFY2(actual.value(QStringLiteral("foreignKeysDisabled")) == expected.value(QStringLiteral("foreignKeysDisabled")), label);
            QVERIFY2(actual.value(QStringLiteral("checkForeignKeys")) == expected.value(QStringLiteral("checkForeignKeys")), label);

            QFile file(source.filePath(expected.value(QStringLiteral("file")).toString()));
            QVERIFY2(file.open(QIODevice::ReadOnly), label);
            const QByteArray bytes = file.readAll();
            QVERIFY2(!bytes.contains('\r'), label + " has CR line endings");
            QCOMPARE(bytes.size(), expected.value(QStringLiteral("bytes")).toInteger());
            QCOMPARE(
                QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()),
                expected.value(QStringLiteral("sha256")).toString()
            );
        }
    }

    // M1 6a: a populated v23 database (tests/fixtures/database-v23.sql)
    // upgrades to the latest schema, ends up with exactly the schema a fresh
    // database gets, passes SQLite's integrity and foreign-key checks, and
    // keeps every record, relationship and search index entry.
    void aPopulatedV23DatabaseUpgradesToTheFreshSchema()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v23 = directory.filePath(QStringLiteral("migrations-v23"));
        QVERIFY(QDir().mkpath(v23));
        QVERIFY(copyMigrationsUpTo(23, v23));

        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        CoreDatabase upgraded;
        upgraded.open(directory.filePath(QStringLiteral("upgraded.db")));
        QCOMPARE(upgraded.runMigrations(v23), 23);
        QCOMPARE(upgraded.userVersion(), 23);

        QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/database-v23.sql"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        upgraded.exec(QString::fromUtf8(fixture.readAll()));

        const QStringList tables = {
            "libraries", "library_worktrees", "library_scans", "library_files", "library_documents",
            "library_chunks", "collections", "collection_items", "collection_agents", "chats",
            "chat_agents", "chat_file_attachments", "messages", "context_runs", "ai_runs",
            "ai_run_events", "ai_tool_executions", "ai_edit_proposals", "ai_edit_operations",
            "workspace_change_events", "knowledge_pages", "knowledge_claims", "knowledge_citations",
            "knowledge_jobs", "knowledge_revisions", "semantic_library_settings", "agents",
        };
        QHash<QString, int> before;
        for (const QString &table : tables) {
            before.insert(table, countOf(upgraded, QStringLiteral("SELECT count(*) FROM ") + table));
            QVERIFY2(before.value(table) > 0, qPrintable(table));
        }

        QCOMPARE(upgraded.runMigrations(), CoreDatabase::latestBundledVersion() - 23);
        QCOMPARE(upgraded.userVersion(), fresh.userVersion());
        QCOMPARE(schemaOf(upgraded), schemaOf(fresh));

        QCOMPARE(upgraded.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(upgraded.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        QCOMPARE(upgraded.prepare(QStringLiteral("PRAGMA foreign_keys")).scalar().toInt(), 1);

        for (const QString &table : tables) {
            QCOMPARE(countOf(upgraded, QStringLiteral("SELECT count(*) FROM ") + table), before.value(table));
        }

        // Relationships still resolve end to end.
        QCOMPARE(countOf(upgraded, QStringLiteral(
            "SELECT count(*) FROM ai_edit_operations o "
            "JOIN ai_edit_proposals p ON p.id = o.proposal_id "
            "JOIN ai_runs r ON r.id = p.run_id "
            "JOIN messages m ON m.id = r.assistant_message_id "
            "JOIN chats c ON c.id = m.chat_id "
            "JOIN libraries l ON l.id = c.library_id "
            "WHERE l.root_path = '/fixture/library'"
        )), 1);
        QCOMPARE(countOf(upgraded, QStringLiteral(
            "SELECT count(*) FROM knowledge_citations k "
            "JOIN knowledge_claims c ON c.id = k.claim_id "
            "JOIN library_chunks ch ON ch.id = k.chunk_id "
            "JOIN library_files f ON f.id = ch.library_file_id"
        )), 1);
        QCOMPARE(upgraded.prepare(QStringLiteral(
            "SELECT relative_path FROM library_files WHERE id = 'file-notes'"
        )).scalar().toString(), QStringLiteral("notes/ünïcode notes.txt"));
        QCOMPARE(upgraded.prepare(QStringLiteral(
            "SELECT selected_chat_id FROM app_settings WHERE id = 1"
        )).scalar().toString(), QStringLiteral("chat-1"));

        // Search indexes kept their entries.
        QCOMPARE(countOf(upgraded, QStringLiteral(
            "SELECT count(*) FROM message_search WHERE message_search MATCH 'harbour'")), 2);
        QCOMPARE(countOf(upgraded, QStringLiteral(
            "SELECT count(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'lighthouse'")), 1);
        QCOMPARE(countOf(upgraded, QStringLiteral(
            "SELECT count(*) FROM knowledge_search WHERE knowledge_search MATCH 'lighthouse'")), 2);

        // v24's new columns take their defaults on existing rows.
        QCOMPARE(upgraded.prepare(QStringLiteral(
            "SELECT priority FROM knowledge_jobs WHERE id = 'job-1'")).scalar().toInt(), 0);
        QVERIFY(upgraded.prepare(QStringLiteral(
            "SELECT checked_at FROM knowledge_claims WHERE id = 'claim-1'")).scalar().isNull());
    }

    void bindsReadsAndRollsBack()
    {
        QTemporaryDir directory;
        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("scratch.db")));
        database.exec(QStringLiteral("CREATE TABLE notes (id INTEGER PRIMARY KEY, body TEXT, score REAL, raw BLOB)"));

        database.prepare(QStringLiteral("INSERT INTO notes (body, score, raw) VALUES (:body, :score, :raw)"))
            .bind(QStringLiteral("body"), QStringLiteral("héllo"))
            .bind(QStringLiteral(":score"), 2.5)
            .bind(QStringLiteral("raw"), QByteArray("\x00\x01", 2))
            .run();

        const auto row = database.prepare(QStringLiteral("SELECT * FROM notes")).one();
        QVERIFY(row.has_value());
        QCOMPARE(row->value(QStringLiteral("body")).toString(), QStringLiteral("héllo"));
        QCOMPARE(row->value(QStringLiteral("score")).toDouble(), 2.5);
        QCOMPARE(row->value(QStringLiteral("raw")).toByteArray(), QByteArray("\x00\x01", 2));

        bool threw = false;

        try {
            database.transaction([&]() {
                database.exec(QStringLiteral("INSERT INTO notes (body) VALUES ('kept?')"));
                throw CoreError(QStringLiteral("abort"));
            });
        } catch (const CoreError &) {
            threw = true;
        }

        QVERIFY(threw);
        QCOMPARE(database.prepare(QStringLiteral("SELECT count(*) FROM notes")).scalar().toInt(), 1);

        bool badSql = false;

        try {
            (void)database.prepare(QStringLiteral("SELECT * FROM missing_table"));
        } catch (const CoreError &error) {
            badSql = error.message().contains(QStringLiteral("missing_table"));
        }

        QVERIFY(badSql);
    }

    void writesOnTheWriterThreadAndReportsBack()
    {
        QTemporaryDir directory;
        CoreRuntime runtime;
        QVERIFY2(
            runtime.start(directory.filePath(QStringLiteral("archivist.db"))),
            qPrintable(runtime.errorMessage())
        );
        QVERIFY(runtime.ready());
        QCOMPARE(runtime.schemaVersion(), CoreDatabase::latestBundledVersion());

        runtime.reader().exec(QStringLiteral(
            "CREATE TABLE core_test_settings (key TEXT PRIMARY KEY, value TEXT)"
        ));

        QThread *uiThread = QThread::currentThread();
        QThread *jobThread = nullptr;
        CoreResult success;
        bool successDelivered = false;

        runtime.write(
            [&](CoreDatabase &database) {
                jobThread = QThread::currentThread();
                database.exec(QStringLiteral(
                    "INSERT INTO core_test_settings (key, value) VALUES ('core.test', 'yes')"
                ));
                return QVariant(42);
            },
            this,
            [&](const CoreResult &result) {
                QCOMPARE(QThread::currentThread(), uiThread);
                success = result;
                successDelivered = true;
            }
        );

        QTRY_VERIFY(successDelivered);
        QVERIFY2(success.ok, qPrintable(success.errorMessage));
        QCOMPARE(success.value.toInt(), 42);
        QVERIFY(jobThread != uiThread);
        QCOMPARE(
            runtime.reader()
                .prepare(QStringLiteral("SELECT value FROM core_test_settings WHERE key = 'core.test'"))
                .scalar()
                .toString(),
            QStringLiteral("yes")
        );

        CoreResult failure;
        bool failureDelivered = false;

        runtime.write(
            [](CoreDatabase &database) -> QVariant {
                database.exec(QStringLiteral(
                    "INSERT INTO core_test_settings (key, value) VALUES ('core.rollback', 'no')"
                ));
                throw CoreError(QStringLiteral("deliberate failure"));
            },
            this,
            [&](const CoreResult &result) {
                failure = result;
                failureDelivered = true;
            }
        );

        QTRY_VERIFY(failureDelivered);
        QVERIFY(!failure.ok);
        QCOMPARE(failure.errorMessage, QStringLiteral("deliberate failure"));
        QVERIFY(!runtime.reader()
                     .prepare(QStringLiteral("SELECT 1 FROM core_test_settings WHERE key = 'core.rollback'"))
                     .one()
                     .has_value());
    }
};

QTEST_GUILESS_MAIN(CoreDatabaseTest)
#include "core_database_test.moc"
