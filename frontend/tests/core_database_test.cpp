#include "Core/core_error.h"
#include "Core/core_runtime.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Observatory/live_session.h"

#include <QCryptographicHash>
#include <functional>
#include <sqlite3.h>
#include <QDir>
#include <QElapsedTimer>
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
        const QString copy = QDir(target).filePath(file);
        // Copies of resources are read-only; on Windows that also stops a
        // test from deleting one.
        if (!QFile::copy(source.filePath(file), copy)
            || !QFile::setPermissions(copy, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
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

// Each table's row count and a digest of its rows, value for value, over
// the columns it had in `columnsOf` (all of them when empty): what an
// upgrade must keep.
// Columns a later migration deliberately rewrites, so a digest of every record
// kept through the upgrade leaves them out. Migration 48 moves Agents still on
// the untouched seed context (recent history) to assembled context, and
// migration48MovesOnlyUntouchedAgentsToAssembledContext checks those rows.
const QHash<QString, QStringList> &deliberatelyMigratedColumns()
{
    static const QHash<QString, QStringList> columns{
        {QStringLiteral("agents"), {QStringLiteral("context_compiler_id"), QStringLiteral("context_compiler_version"), QStringLiteral("updated_at")}},
    };
    return columns;
}

QHash<QString, QString> tableDigests(CoreDatabase &database, const QHash<QString, QString> &columnsOf = {})
{
    QHash<QString, QString> digests;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name")).all()) {
        const QString table = row.value(QStringLiteral("name")).toString();
        QStringList columns;
        if (columnsOf.contains(table)) {
            columns = columnsOf.value(table).section(QLatin1Char(' '), 2).split(QLatin1Char(','));
        } else {
            for (const QVariantMap &column : database.prepare(QStringLiteral("SELECT name FROM pragma_table_info(?)")).bind(1, table).all()) {
                const QString name = column.value(QStringLiteral("name")).toString();
                if (!deliberatelyMigratedColumns().value(table).contains(name)) {
                    columns.append(name);
                }
            }
        }
        if (columns.isEmpty() || columns.first().isEmpty()) {
            continue;
        }
        QStringList quoted;
        for (const QString &column : std::as_const(columns)) {
            quoted.append(QStringLiteral("quote(\"%1\")").arg(column));
        }
        QStringList lines;
        for (const QVariantMap &line : database.prepare(QStringLiteral("SELECT %1 AS line FROM \"%2\"").arg(quoted.join(QStringLiteral(" || '|' || ")), table)).all()) {
            lines.append(line.value(QStringLiteral("line")).toString());
        }
        lines.sort();
        const QByteArray hash = QCryptographicHash::hash(lines.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
        digests.insert(table, QStringLiteral("%1 %2 %3").arg(lines.size()).arg(QString::fromLatin1(hash), columns.join(QLatin1Char(','))));
    }
    return digests;
}

QString errorOf(const std::function<void()> &action)
{
    try {
        action();
    } catch (const std::exception &error) {
        return QString::fromUtf8(error.what()).isEmpty() ? QStringLiteral("error") : QString::fromUtf8(error.what());
    }
    return {};
}

// A copy of the bundled migrations in `target` whose manifest `edit` may
// change; the fixtures for every way a migration set can be broken (M1 6b).
template<typename Edit>
bool brokenMigrations(const QString &target, Edit edit)
{
    if (!QDir().mkpath(target) || !copyMigrationsUpTo(CoreDatabase::latestBundledVersion(), target)) {
        return false;
    }
    QFile file(QDir(target).filePath(QStringLiteral("migrations.json")));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QByteArray manifest = file.readAll();
    file.close();
    edit(manifest);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(manifest) >= 0;
}

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly)
        ? QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256)
        : QByteArray();
}

QJsonObject manifestObject(const QByteArray &bytes)
{
    return QJsonDocument::fromJson(bytes).object();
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
    // a new version is added there in the same change, and none may be
    // edited or dropped.
    void shippedMigrationsMatchTheFrozenBaseline()
    {
        const QJsonObject baseline = readJson(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/migrations-baseline.json"));
        const QJsonArray frozen = baseline.value(QStringLiteral("migrations")).toArray();
        QVERIFY(frozen.size() >= 24);

        const QDir source(migrationResources());
        const QJsonObject manifest = readJson(source.filePath(QStringLiteral("migrations.json")));
        const QJsonArray bundled = manifest.value(QStringLiteral("migrations")).toArray();
        // A new migration joins the baseline in the same change.
        QCOMPARE(bundled.size(), frozen.size());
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
    // Corrective pass: a schema-39 profile's memories (written before their
    // sensitivity was kept, tests/fixtures/memories-v39.sql) upgrade to the
    // latest schema with personal ones marked personal (and their cloud
    // index entries gone), credentials removed, summaries redacted, nothing
    // else lost, and nothing reprocessed on the next start.
    void existingMemoriesAreClassifiedOnUpgrade()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v39 = directory.filePath(QStringLiteral("migrations-v39"));
        QVERIFY(QDir().mkpath(v39));
        QVERIFY(copyMigrationsUpTo(39, v39));
        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        const QString path = directory.filePath(QStringLiteral("profile.db"));
        {
            CoreDatabase old;
            old.open(path);
            QCOMPARE(old.runMigrations(v39), 39);
            for (const char *name : {"/database-v23.sql", "/memories-v39.sql"}) {
                QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES) + QLatin1String(name));
                QVERIFY(fixture.open(QIODevice::ReadOnly));
                old.exec(QString::fromUtf8(fixture.readAll()));
            }
            QCOMPARE(countOf(old, QStringLiteral("SELECT count(*) FROM memories WHERE sensitivity = 'personal'")), 0);
        }
        CoreDatabase database;
        database.open(path);
        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 39);
        QCOMPARE(schemaOf(database), schemaOf(fresh));
        const int before = countOf(database, QStringLiteral("SELECT count(*) FROM memories"));
        QVERIFY(Memory::upgrade(database) > 0);

        const auto sensitivity = [&](const char *id) {
            return database.prepare(QStringLiteral("SELECT sensitivity FROM memories WHERE id = ?")).bind(1, QString::fromLatin1(id)).scalar().toString();
        };
        for (const char *personal : {"m-therapy", "m-therapy-old", "m-medication", "m-bank"}) {
            QVERIFY2(sensitivity(personal) == QStringLiteral("personal"), personal);
        }
        for (const char *normal : {"m-ferry", "m-ferry-old", "m-odo", "m-plan"}) {
            QVERIFY2(sensitivity(normal) == QStringLiteral("normal"), normal);
        }
        // States, timelines and revisions are kept.
        QCOMPARE(database.prepare(QStringLiteral("SELECT status FROM memories WHERE id = 'm-medication'")).scalar().toString(), QStringLiteral("archived"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT superseded_by FROM memories WHERE id = 'm-ferry-old'")).scalar().toString(), QStringLiteral("m-ferry"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT review_status FROM memories WHERE id = 'm-therapy-old'")).scalar().toString(), QStringLiteral("rejected"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT previous_id FROM memories WHERE id = 'm-therapy'")).scalar().toString(), QStringLiteral("m-therapy-old"));
        // The credential is gone, from the records and the search index.
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memories WHERE id = 'm-vault'")), 0);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memories WHERE content LIKE '%hunter22%' OR content LIKE '%diabetes%'")), 0);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memory_search WHERE memory_search MATCH 'hunter22 OR diabetes'")), 0);
        // The summary quoted a private opening in its one sentence: nothing
        // safe is left, so it goes (the next reply rebuilds it from
        // redacted text).
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memories WHERE id = 'm-episode'")), 0);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memories")), before - 2);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memory_search")), before - 2);
        // Indexed for the cloud while it counted as normal: no longer.
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM embedding_sources WHERE source_id IN ('m-therapy', 'm-bank')")), 0);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM embedding_sources WHERE source_id = 'm-ferry'")), 1);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM semantic_source_consents")), 1);
        // Who may read what: a reply generated off this computer reads none
        // of the personal ones; on it, the owner reads them.
        Memory::Reader reader{QStringLiteral("agent-a"), QStringLiteral("hat-1"), QStringLiteral("lib-main"), {}};
        QVERIFY(Memory::readable(Memory::memory(database, QStringLiteral("m-therapy")), reader));
        reader.external = true;
        QVERIFY(!Memory::readable(Memory::memory(database, QStringLiteral("m-therapy")), reader));
        QVERIFY(Memory::readable(Memory::memory(database, QStringLiteral("m-ferry")), reader));

        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM memories WHERE hash_version < 3")), 0);
        // Idempotent, and nothing to do on the next start.
        QCOMPARE(Memory::upgrade(database), 0);
        database.close();
        CoreDatabase restarted;
        restarted.open(path);
        QCOMPARE(restarted.runMigrations(), 0);
        QCOMPARE(Memory::upgrade(restarted), 0);
        QCOMPARE(countOf(restarted, QStringLiteral("SELECT count(*) FROM memories WHERE sensitivity = 'personal'")), 4);
    }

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

    // Audit §17. A populated schema-40 profile (the v23 records, v39
    // memories, and tests/fixtures/dexterity-v40.sql: an Agent with
    // revisions, chat runs, delegated tasks and tool executions at every
    // schema-40 permission level) upgrades through 41 and 42 to the fresh
    // schema. Every row of every table is kept, value for value; the
    // rebuilt ai_tool_executions keeps its keys, permission levels and
    // indexes; SQLite's checks pass; and a restart applies nothing.
    void aPopulatedV40DatabaseKeepsEveryRecordThroughTheAgentTables()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v40 = directory.filePath(QStringLiteral("migrations-v40"));
        QVERIFY(QDir().mkpath(v40));
        QVERIFY(copyMigrationsUpTo(40, v40));
        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        const QString path = directory.filePath(QStringLiteral("profile.db"));
        QHash<QString, QString> before;
        {
            CoreDatabase old;
            old.open(path);
            QCOMPARE(old.runMigrations(v40), 40);
            for (const char *name : {"/database-v23.sql", "/memories-v39.sql", "/dexterity-v40.sql"}) {
                QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES) + QLatin1String(name));
                QVERIFY(fixture.open(QIODevice::ReadOnly));
                old.exec(QString::fromUtf8(fixture.readAll()));
            }
            before = tableDigests(old);
            for (const char *table : {"agents", "agent_versions", "agent_tasks", "agent_task_events", "ai_runs", "ai_tool_executions", "libraries", "memories", "chats", "messages"}) {
                QVERIFY2(before.value(QString::fromLatin1(table)).section(QLatin1Char(' '), 0, 0).toInt() > 0, table);
            }
        }
        CoreDatabase database;
        database.open(path);
        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 40);
        QCOMPARE(database.userVersion(), CoreDatabase::latestBundledVersion());
        QCOMPARE(schemaOf(database), schemaOf(fresh));
        const QHash<QString, QString> after = tableDigests(database, before);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            QVERIFY2(after.value(it.key()) == it.value(), qPrintable(it.key()));
        }
        // Every permission level schema 40 allowed is still there, on the same rows (the digest above).
        QCOMPARE(database.prepare(QStringLiteral("SELECT group_concat(permission_level, ',') FROM (SELECT DISTINCT permission_level FROM ai_tool_executions ORDER BY permission_level)")).scalar().toString(),
                 QStringLiteral("consequential,external-provider-action,read-only,safe-local-mutation"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT skills_config FROM agents WHERE id = 'agent-dex'")).scalar().toString(), QStringLiteral("{}"));
        QVERIFY(database.prepare(QStringLiteral("SELECT worktree_library_id FROM agent_tasks WHERE id = 'task-child'")).scalar().isNull());
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA foreign_keys")).scalar().toInt(), 1);
        // The new level is accepted, and the foreign key to ai_runs holds.
        database.exec(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, input_json) VALUES ('exec-run', 'run-2', 'run_command', 'local-execution', '{}')"));
        QCOMPARE(errorOf([&] { database.exec(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, input_json) VALUES ('exec-orphan', 'no-run', 'run_command', 'local-execution', '{}')")); }).isEmpty(), false);
        database.close();

        CoreDatabase restarted;
        restarted.open(path);
        QCOMPARE(restarted.runMigrations(), 0);
        QCOMPARE(schemaOf(restarted), schemaOf(fresh));
        QCOMPARE(countOf(restarted, QStringLiteral("SELECT count(*) FROM ai_tool_executions")), 7);
        QCOMPARE(restarted.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
    }

    // Migration 44 (automatic preparation) on a populated schema-43
    // profile: every record survives the knowledge_librarian_runs rebuild,
    // every existing Library is recorded as existing (the reusable cloud
    // policy never reaches it unasked), and a completed embedding job marks
    // that Library's initial embedding phase as done.
    void aPopulatedV43DatabaseKeepsItsWorkThroughPreparation()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v43 = directory.filePath(QStringLiteral("migrations-v43"));
        QVERIFY(QDir().mkpath(v43));
        QVERIFY(copyMigrationsUpTo(43, v43));
        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        const QString path = directory.filePath(QStringLiteral("profile.db"));
        QHash<QString, QString> before;
        {
            CoreDatabase old;
            old.open(path);
            QCOMPARE(old.runMigrations(v43), 43);
            for (const char *name : {"/database-v23.sql", "/memories-v39.sql", "/dexterity-v40.sql"}) {
                QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES) + QLatin1String(name));
                QVERIFY(fixture.open(QIODevice::ReadOnly));
                old.exec(QString::fromUtf8(fixture.readAll()));
            }
            old.exec(QStringLiteral(
                "INSERT INTO knowledge_librarian_runs (id, library_id, librarian, trigger, status, request, model_calls, input_tokens, output_tokens, completed_at) "
                "VALUES ('run-old', 'lib-main', 'research', 'manual', 'completed', '{\"topic\":\"Indexing\"}', 2, 900, 300, '2026-02-01T00:00:00.000Z'),"
                "       ('run-live', 'lib-main', 'maintenance', 'change', 'running', '{}', 0, 0, 0, NULL);"
                "INSERT INTO embedding_jobs (id, scope_type, scope_id, status, model, dimensions, completed_at) "
                "VALUES ('job-done', 'library', 'lib-main', 'completed', 'text-embedding-3-small', 1536, '2026-02-02T00:00:00.000Z');"));
            before = tableDigests(old);
            QVERIFY(before.value(QStringLiteral("knowledge_librarian_runs")).section(QLatin1Char(' '), 0, 0).toInt() == 2);
        }
        CoreDatabase database;
        database.open(path);
        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 43);
        QCOMPARE(schemaOf(database), schemaOf(fresh));
        const QHash<QString, QString> after = tableDigests(database, before);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            QVERIFY2(after.value(it.key()) == it.value(), qPrintable(it.key()));
        }
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        // At most one active run per librarian and Library, as before.
        QVERIFY(!errorOf([&] { database.exec(QStringLiteral("INSERT INTO knowledge_librarian_runs (id, library_id, librarian, trigger) VALUES ('run-twin', 'lib-main', 'maintenance', 'manual')")); }).isEmpty());
        // The new trigger is accepted.
        database.exec(QStringLiteral("INSERT INTO knowledge_librarian_runs (id, library_id, librarian, trigger) VALUES ('run-prep', 'lib-tree', 'research', 'preparation')"));

        QCOMPARE(database.prepare(QStringLiteral("SELECT group_concat(library_id || ':' || origin, ',') FROM (SELECT library_id, origin FROM library_preparation ORDER BY library_id)")).scalar().toString(),
                 QStringLiteral("lib-main:existing,lib-tree:existing"));
        QCOMPARE(database.prepare(QStringLiteral("SELECT library_id || ':' || purpose || ':' || initial_completed_at FROM spending_phases")).scalar().toString(),
                 QStringLiteral("lib-main:embeddings:2026-02-02T00:00:00.000Z"));
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM spending_ledger")), 0);
        // Migration 45: every chunk's keyword search row survives and is
        // found by rowid; deleting a chunk removes exactly its row.
        const int chunks = countOf(database, QStringLiteral("SELECT count(*) FROM library_chunks"));
        QVERIFY(chunks > 0);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM library_chunk_search")), chunks);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM library_chunks c JOIN library_chunk_search s ON s.rowid = c.search_rowid AND s.chunk_id = c.id")), chunks);
        database.exec(QStringLiteral("DELETE FROM library_chunks WHERE rowid = (SELECT min(rowid) FROM library_chunks)"));
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM library_chunk_search")), chunks - 1);
        database.close();

        CoreDatabase restarted;
        restarted.open(path);
        QCOMPARE(restarted.runMigrations(), 0);
        QCOMPARE(schemaOf(restarted), schemaOf(fresh));
    }

    // Migration 46 (audit of 83c845b): a profile that already approved
    // cloud processing learns which consent preparation granted under that
    // approval, so withdrawing it takes back exactly that; a keyword failure
    // recorded as the folder walk's error moves to its own column.
    void aPopulatedV45DatabaseRecordsWhatTheApprovalGranted()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v45 = directory.filePath(QStringLiteral("migrations-v45"));
        QVERIFY(QDir().mkpath(v45));
        QVERIFY(copyMigrationsUpTo(45, v45));
        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        const QString path = directory.filePath(QStringLiteral("profile.db"));
        QHash<QString, QString> before;
        {
            CoreDatabase old;
            old.open(path);
            QCOMPARE(old.runMigrations(v45), 45);
            QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/database-v23.sql"));
            QVERIFY(fixture.open(QIODevice::ReadOnly));
            old.exec(QString::fromUtf8(fixture.readAll()));
            old.exec(QStringLiteral(
                // Approved for new Libraries only.
                "INSERT INTO background_settings (id, settings) VALUES (1, '{\"cloudApproved\":true,\"cloudScope\":\"new\",\"cloudApprovedAt\":\"2026-03-01T00:00:00.000Z\"}');"
                "INSERT INTO libraries (id, name, root_path, created_at, updated_at) VALUES "
                "  ('lib-new', 'Added later', '/fixture/new', '2026-03-02T00:00:00.000Z', '2026-03-02T00:00:00.000Z'),"
                "  ('lib-idle', 'Added, not reached yet', '/fixture/idle', '2026-03-03T00:00:00.000Z', '2026-03-03T00:00:00.000Z');"
                "INSERT INTO library_preparation (library_id, origin, policy_applied_at, last_error, created_at) VALUES "
                "  ('lib-main', 'existing', '2026-03-01T00:00:00.000Z', NULL, '2026-02-01T00:00:00.000Z'),"
                "  ('lib-tree', 'existing', NULL, 'Keyword indexing failed.', '2026-02-01T00:00:00.000Z'),"
                "  ('lib-new', 'new', '2026-03-02T00:00:00.000Z', NULL, '2026-03-02T00:00:00.000Z'),"
                "  ('lib-idle', 'new', NULL, 'The folder is missing.', '2026-03-03T00:00:00.000Z');"
                // lib-main: a person's own consent (scope new never covered it).
                "INSERT INTO semantic_source_consents (library_id, source_class, destination, consented_at) VALUES "
                "  ('lib-main', 'files', 'openai', '2026-01-20T00:00:00.000Z'), ('lib-new', 'files', 'openai', '2026-03-02T00:00:01.000Z'),"
                "  ('lib-new', 'wiki', 'openai', '2026-03-02T00:00:01.000Z');"
                "INSERT INTO librarian_initial_passes (library_id, status) VALUES ('lib-new', 'running');"));
            before = tableDigests(old);
        }
        CoreDatabase database;
        database.open(path);
        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 45);
        QCOMPARE(schemaOf(database), schemaOf(fresh));
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        const QHash<QString, QString> after = tableDigests(database, before);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            if (it.key() != QStringLiteral("library_preparation")) {
                QVERIFY2(after.value(it.key()) == it.value(), qPrintable(it.key()));
            }
        }

        QCOMPARE(database.prepare(QStringLiteral(
                     "SELECT group_concat(library_id || ':' || COALESCE(cloud_embeddings_destination, '-') || ':' || cloud_librarian || ':' || COALESCE(keyword_error, '-') || ':' || COALESCE(last_error, '-'), ',') "
                     "FROM (SELECT * FROM library_preparation ORDER BY library_id)")).scalar().toString(),
                 QStringLiteral("lib-idle:-:0:-:The folder is missing.,"
                                "lib-main:-:0:-:-,"
                                "lib-new:openai:1:-:-,"
                                "lib-tree:-:0:Keyword indexing failed.:-"));
        // Consent itself is untouched.
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM semantic_source_consents")), 3);

        CoreDatabase restarted;
        database.close();
        restarted.open(path);
        QCOMPARE(restarted.runMigrations(), 0);
    }

    // Migration 47 (audit of 4f165f2): consent preparation gave before
    // migration 46 recorded it, under an approval later withdrawn or
    // narrowed, looked like a person's and kept sending Library text. Each
    // scenario starts from a populated v45 and a v46 profile.
    void migration47TakesBackConsentTheCurrentApprovalDoesNotCover()
    {
        struct Scenario
        {
            const char *name;
            QString settings;
            QString libraries;   // id:embeddings destination:librarian recorded:policy applied
            QString consents;    // library:class:destination
            QString librarians;  // libraries with librarian consent
            QString enabled;     // libraries with semantic search on
        };
        const QList<Scenario> scenarios{
            {"approved for every Library",
             QStringLiteral(R"({"cloudApproved":true,"cloudScope":"all","cloudApprovedAt":"2026-02-05T00:00:00.000Z"})"),
             QStringLiteral("lib-local:-:0:1,lib-main:-:0:1,lib-new:openai:1:1,lib-own:-:0:1,lib-tree:openai:1:1"),
             QStringLiteral("lib-local:files:local,lib-local:wiki:local,lib-main:files:openai,lib-new:files:openai,lib-new:wiki:openai,lib-own:files:openai,lib-tree:files:openai,lib-tree:wiki:openai"),
             QStringLiteral("lib-new,lib-tree"), QStringLiteral("lib-local,lib-main,lib-new,lib-own,lib-tree")},
            {"withdrawn before the upgrade",
             QStringLiteral(R"({"cloudApproved":false,"cloudScope":"all"})"),
             QStringLiteral("lib-local:-:0:1,lib-main:-:0:1,lib-new:-:0:0,lib-own:-:0:1,lib-tree:-:0:0"),
             QStringLiteral("lib-local:files:local,lib-local:wiki:local,lib-main:files:openai,lib-own:files:openai"),
             QString(), QStringLiteral("lib-local,lib-main,lib-own")},
            {"narrowed to Libraries added later",
             QStringLiteral(R"({"cloudApproved":true,"cloudScope":"new","cloudApprovedAt":"2026-03-01T00:00:00.000Z"})"),
             QStringLiteral("lib-local:-:0:1,lib-main:-:0:1,lib-new:openai:1:1,lib-own:-:0:1,lib-tree:-:0:0"),
             QStringLiteral("lib-local:files:local,lib-local:wiki:local,lib-main:files:openai,lib-new:files:openai,lib-new:wiki:openai,lib-own:files:openai"),
             QStringLiteral("lib-new"), QStringLiteral("lib-local,lib-main,lib-new,lib-own")},
            {"librarians not approved",
             QStringLiteral(R"({"cloudApproved":true,"cloudScope":"all","cloudLibrarian":false,"cloudApprovedAt":"2026-02-05T00:00:00.000Z"})"),
             QStringLiteral("lib-local:-:0:1,lib-main:-:0:1,lib-new:openai:0:1,lib-own:-:0:1,lib-tree:openai:0:1"),
             QStringLiteral("lib-local:files:local,lib-local:wiki:local,lib-main:files:openai,lib-new:files:openai,lib-new:wiki:openai,lib-own:files:openai,lib-tree:files:openai,lib-tree:wiki:openai"),
             QString(), QStringLiteral("lib-local,lib-main,lib-new,lib-own,lib-tree")},
        };

        for (const int from : {45, 46}) {
            for (const Scenario &scenario : scenarios) {
                const QString label = QStringLiteral("v%1, %2").arg(from).arg(QLatin1String(scenario.name));
                QTemporaryDir directory;
                QVERIFY(directory.isValid());
                const QString migrations = directory.filePath(QStringLiteral("migrations"));
                QVERIFY(QDir().mkpath(migrations));
                QVERIFY(copyMigrationsUpTo(from, migrations));
                const QString path = directory.filePath(QStringLiteral("profile.db"));
                QHash<QString, QString> before;
                {
                    CoreDatabase old;
                    old.open(path);
                    QCOMPARE(old.runMigrations(migrations), from);
                    QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/database-v23.sql"));
                    QVERIFY(fixture.open(QIODevice::ReadOnly));
                    old.exec(QString::fromUtf8(fixture.readAll()));
                    old.prepare(QStringLiteral("INSERT INTO background_settings (id, settings) VALUES (1, ?1)")).bind(1, scenario.settings).run();
                    old.exec(QStringLiteral(
                        "INSERT INTO libraries (id, name, root_path, created_at, updated_at) VALUES "
                        "  ('lib-new', 'Added', '/fixture/new', '2026-03-02T00:00:00.000Z', '2026-03-02T00:00:00.000Z'),"
                        "  ('lib-own', 'Chosen', '/fixture/own', '2026-03-03T00:00:00.000Z', '2026-03-03T00:00:00.000Z'),"
                        "  ('lib-local', 'On device', '/fixture/local', '2026-03-04T00:00:00.000Z', '2026-03-04T00:00:00.000Z');"
                        // Rows as preparation left them: migration 44 ran on Feb 1.
                        "INSERT INTO library_preparation (library_id, origin, policy_applied_at, created_at) VALUES "
                        "  ('lib-main', 'existing', '2026-02-10T09:00:00.000Z', '2026-02-01T00:00:00.000Z'),"
                        "  ('lib-tree', 'existing', '2026-02-10T10:00:00.000Z', '2026-02-01T00:00:00.000Z'),"
                        "  ('lib-new', 'new', '2026-03-02T09:00:00.000Z', '2026-03-02T00:00:00.000Z'),"
                        "  ('lib-own', 'new', '2026-03-03T08:00:00.000Z', '2026-03-03T00:00:00.000Z'),"
                        "  ('lib-local', 'new', '2026-03-04T08:00:00.000Z', '2026-03-04T00:00:00.000Z');"
                        "INSERT INTO semantic_source_consents (library_id, source_class, destination, consented_at) VALUES "
                        // A person's, before preparation existed.
                        "  ('lib-main', 'files', 'openai', '2026-01-15T00:00:00.000Z'),"
                        // Preparation's: given as it applied the policy.
                        "  ('lib-tree', 'files', 'openai', '2026-02-10T10:00:02.000Z'), ('lib-tree', 'wiki', 'openai', '2026-02-10T10:00:02.000Z'),"
                        "  ('lib-new', 'files', 'openai', '2026-03-02T09:00:01.000Z'), ('lib-new', 'wiki', 'openai', '2026-03-02T09:00:01.000Z'),"
                        // A person's, two days after the policy was applied.
                        "  ('lib-own', 'files', 'openai', '2026-03-05T12:00:00.000Z'),"
                        // On this computer: nothing leaves it.
                        "  ('lib-local', 'files', 'local', '2026-03-04T08:00:01.000Z'), ('lib-local', 'wiki', 'local', '2026-03-04T08:00:01.000Z');"
                        "INSERT OR REPLACE INTO semantic_library_settings (library_id, enabled, consented_at) VALUES "
                        "  ('lib-main', 1, '2026-01-15T00:00:00.000Z'), ('lib-tree', 1, '2026-02-10T10:00:02.000Z'), ('lib-new', 1, '2026-03-02T09:00:01.000Z'),"
                        "  ('lib-own', 1, '2026-03-05T12:00:00.000Z'), ('lib-local', 1, '2026-03-04T08:00:01.000Z');"
                        "INSERT INTO knowledge_librarian_settings (library_id, enabled, ai_consented_at) VALUES "
                        "  ('lib-tree', 1, '2026-02-10T10:05:00.000Z'), ('lib-new', 1, '2026-03-02T09:10:00.000Z');"
                        "INSERT INTO librarian_initial_passes (library_id, status, created_at) VALUES "
                        "  ('lib-tree', 'completed', '2026-02-10T10:05:00.010Z'), ('lib-new', 'running', '2026-03-02T09:10:00.004Z');"));
                    before = tableDigests(old);
                }

                CoreDatabase database;
                database.open(path);
                QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - from);
                QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
                QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
                // Conversations, Libraries, knowledge and credentials are untouched.
                const QHash<QString, QString> after = tableDigests(database, before);
                static const QStringList touched{QStringLiteral("library_preparation"), QStringLiteral("semantic_source_consents"),
                                                 QStringLiteral("semantic_library_settings"), QStringLiteral("knowledge_librarian_settings")};
                for (auto it = before.cbegin(); it != before.cend(); ++it) {
                    if (!touched.contains(it.key())) {
                        QVERIFY2(after.value(it.key()) == it.value(), qPrintable(label + QStringLiteral(": ") + it.key()));
                    }
                }

                const auto text = [&](const char *sql) { return database.prepare(QString::fromUtf8(sql)).scalar().toString(); };
                QCOMPARE(text("SELECT group_concat(library_id || ':' || COALESCE(cloud_embeddings_destination, '-') || ':' || cloud_librarian || ':' || (policy_applied_at IS NOT NULL), ',') "
                              "FROM (SELECT * FROM library_preparation ORDER BY library_id)"), scenario.libraries);
                QCOMPARE(text("SELECT group_concat(library_id || ':' || source_class || ':' || destination, ',') "
                              "FROM (SELECT * FROM semantic_source_consents ORDER BY library_id, source_class)"), scenario.consents);
                QCOMPARE(text("SELECT group_concat(library_id, ',') FROM (SELECT library_id FROM knowledge_librarian_settings WHERE ai_consented_at IS NOT NULL ORDER BY library_id)"),
                         scenario.librarians);
                QCOMPARE(text("SELECT group_concat(library_id, ',') FROM (SELECT library_id FROM semantic_library_settings WHERE enabled = 1 ORDER BY library_id)"),
                         scenario.enabled);
                database.close();
            }
        }
    }

    // Audit §17. Migration 41 grew while its pull request was open, so a
    // development profile can be at version 41 with only an early draft
    // applied (tests/fixtures/migration-0041-draft.sql: tool_jobs alone).
    // Migration 42 brings it to the fresh schema without losing anything.
    void aDevelopmentDatabaseFromAnEarlyDraftOf41IsRepaired()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString draft = directory.filePath(QStringLiteral("migrations-draft"));
        QVERIFY(QDir().mkpath(draft));
        QVERIFY(copyMigrationsUpTo(40, draft));
        QVERIFY(QFile::copy(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/migration-0041-draft.sql"), QDir(draft).filePath(QStringLiteral("0041.sql"))));
        {
            const QString manifestPath = QDir(draft).filePath(QStringLiteral("migrations.json"));
            QJsonObject manifest = readJson(manifestPath);
            QJsonArray migrations = manifest.value(QStringLiteral("migrations")).toArray();
            migrations.append(QJsonObject{{QStringLiteral("version"), 41}, {QStringLiteral("file"), QStringLiteral("0041.sql")},
                                          {QStringLiteral("foreignKeysDisabled"), false}, {QStringLiteral("checkForeignKeys"), false}});
            manifest.insert(QStringLiteral("migrations"), migrations);
            manifest.insert(QStringLiteral("latestVersion"), 41);
            QFile out(manifestPath);
            QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
            out.write(QJsonDocument(manifest).toJson());
        }
        CoreDatabase fresh;
        fresh.open(directory.filePath(QStringLiteral("fresh.db")));
        fresh.runMigrations();

        const QString path = directory.filePath(QStringLiteral("dev.db"));
        QHash<QString, QString> before;
        {
            CoreDatabase old;
            old.open(path);
            QCOMPARE(old.runMigrations(draft), 41);
            for (const char *name : {"/database-v23.sql", "/memories-v39.sql", "/dexterity-v40.sql"}) {
                QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES) + QLatin1String(name));
                QVERIFY(fixture.open(QIODevice::ReadOnly));
                old.exec(QString::fromUtf8(fixture.readAll()));
            }
            old.exec(QStringLiteral("INSERT INTO tool_jobs (id, tool_id, status, created_at) VALUES ('job-draft', 'run_command', 'completed', '2026-12-26T20:00:00.000Z')"));
            // The draft's table still refuses the level the final 41 added.
            QVERIFY(!errorOf([&] { old.exec(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, input_json) VALUES ('x', 'run-2', 'run_command', 'local-execution', '{}')")); }).isEmpty());
            before = tableDigests(old);
        }
        CoreDatabase database;
        database.open(path);
        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 41);
        QCOMPARE(schemaOf(database), schemaOf(fresh));
        const QHash<QString, QString> after = tableDigests(database, before);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            QVERIFY2(after.value(it.key()) == it.value(), qPrintable(it.key()));
        }
        database.exec(QStringLiteral("INSERT INTO ai_tool_executions (id, run_id, tool_id, permission_level, input_json) VALUES ('exec-run', 'run-2', 'run_command', 'local-execution', '{}')"));
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM capability_requests")), 0);
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        database.close();
        CoreDatabase restarted;
        restarted.open(path);
        QCOMPARE(restarted.runMigrations(), 0);
    }

    // Version 25: OpenAI retired gpt-5-mini, so the built-in agent moves to
    // its replacement. An agent a person made keeps its model.
    void theBuiltInAgentLeavesTheRetiredModel()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v24 = directory.filePath(QStringLiteral("migrations-v24"));
        QVERIFY(QDir().mkpath(v24));
        QVERIFY(copyMigrationsUpTo(24, v24));

        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("upgraded.db")));
        QCOMPARE(database.runMigrations(v24), 24);
        database.exec(QStringLiteral(
            "INSERT INTO agents (id, name, generation_config) VALUES "
            "('agent-mine', 'Mine', '{\"provider\":\"openai\",\"model\":\"gpt-5-mini\"}')"));
        const QString builtIn = QStringLiteral(
            "SELECT generation_config FROM agents WHERE id = '00000000-0000-4000-8000-000000000001'");
        QVERIFY(database.prepare(builtIn).scalar().toString().contains(QStringLiteral("\"model\":\"gpt-5-mini\"")));

        database.runMigrations();

        const QString config = database.prepare(builtIn).scalar().toString();
        QVERIFY2(config.contains(QStringLiteral("\"model\":\"gpt-6.1-terra\"")), qPrintable(config));
        QVERIFY2(config.contains(QStringLiteral("\"maxOutputTokens\":4000")), qPrintable(config));
        QCOMPARE(database.prepare(QStringLiteral(
            "SELECT generation_config FROM agents WHERE id = 'agent-mine'")).scalar().toString(),
                 QStringLiteral("{\"provider\":\"openai\",\"model\":\"gpt-5-mini\"}"));
    }

    // Migration 48: an Agent still on the untouched seed context (recent
    // history, which never reads memories) moves to assembled context. An
    // Agent a person configured keeps what they chose.
    void migration48MovesOnlyUntouchedAgentsToAssembledContext()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v47 = directory.filePath(QStringLiteral("migrations-v47"));
        QVERIFY(QDir().mkpath(v47));
        QVERIFY(copyMigrationsUpTo(47, v47));

        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("upgraded.db")));
        QCOMPARE(database.runMigrations(v47), 47);
        database.exec(QStringLiteral(
            "INSERT INTO agents (id, name, context_compiler_id, context_compiler_version, context_compiler_config) VALUES "
            "('agent-seed', 'Seed', 'recent-history', 1, '{\"totalTokens\":32000,\"responseTokenReserve\":4000}'),"
            "('agent-tuned', 'Tuned', 'recent-history', 1, '{\"totalTokens\":16000,\"responseTokenReserve\":4000}'),"
            "('agent-extra', 'Extra', 'recent-history', 1, '{\"totalTokens\":32000,\"responseTokenReserve\":4000,\"historyMessages\":8}'),"
            "('agent-auto', 'Auto', 'auto-balanced', 2, '{\"totalTokens\":32000,\"responseTokenReserve\":4000}')"));
        const auto compilerOf = [&database](const char *id) {
            const QVariantMap row = database.prepare(QStringLiteral(
                "SELECT context_compiler_id AS id, context_compiler_version AS version FROM agents WHERE id = ?"))
                .bind(1, QString::fromLatin1(id)).one().value_or(QVariantMap{});
            return QStringLiteral("%1 v%2").arg(row.value(QStringLiteral("id")).toString()).arg(row.value(QStringLiteral("version")).toInt());
        };
        QCOMPARE(compilerOf("00000000-0000-4000-8000-000000000001"), QStringLiteral("recent-history v1"));

        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 47);

        QCOMPARE(compilerOf("00000000-0000-4000-8000-000000000001"), QStringLiteral("context-assembly v3"));
        QCOMPARE(compilerOf("agent-seed"), QStringLiteral("context-assembly v3"));
        QCOMPARE(compilerOf("agent-tuned"), QStringLiteral("recent-history v1"));
        QCOMPARE(compilerOf("agent-extra"), QStringLiteral("recent-history v1"));
        QCOMPARE(compilerOf("agent-auto"), QStringLiteral("auto-balanced v2"));
    }

    // M1 6b: every broken migration set is refused before a database is
    // written, with a message that says what is wrong.
    void brokenMigrationSetsAreRefusedBeforeWriting_data()
    {
        QTest::addColumn<QString>("breakage");
        QTest::addColumn<QString>("message");
        QTest::newRow("malformed JSON") << "malformed" << "is not a valid JSON object";
        QTest::newRow("no migrations") << "empty" << "lists no migrations";
        QTest::newRow("bad entry") << "bad-entry" << "needs a whole-number version";
        QTest::newRow("duplicate version") << "duplicate" << "Migration version 3 is listed twice";
        QTest::newRow("missing version") << "gap" << "Migration version 5 is missing";
        QTest::newRow("latestVersion mismatch") << "latest" << "says latestVersion 99";
        QTest::newRow("SQL file missing") << "no-sql" << "Migration 7 (0007.sql) cannot be read";
    }

    void brokenMigrationSetsAreRefusedBeforeWriting()
    {
        QFETCH(QString, breakage);
        QFETCH(QString, message);

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString databasePath = directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(databasePath);
            database.runMigrations();
            database.exec(QStringLiteral("INSERT INTO libraries (id, name, root_path) VALUES ('keep', 'Keep', '/keep')"));
        }
        const QByteArray before = fileHash(databasePath);
        QVERIFY(!before.isEmpty());

        const QString broken = directory.filePath(QStringLiteral("broken"));
        QVERIFY(brokenMigrations(broken, [&](QByteArray &manifest) {
            QJsonObject object = manifestObject(manifest);
            QJsonArray list = object.value(QStringLiteral("migrations")).toArray();
            if (breakage == QLatin1String("malformed")) {
                manifest.chop(manifest.size() / 2);
                return;
            }
            if (breakage == QLatin1String("empty")) {
                list = {};
            } else if (breakage == QLatin1String("bad-entry")) {
                QJsonObject entry = list.at(1).toObject();
                entry.insert(QStringLiteral("version"), QStringLiteral("two"));
                list.replace(1, entry);
            } else if (breakage == QLatin1String("duplicate")) {
                list.append(list.at(2));
            } else if (breakage == QLatin1String("gap")) {
                list.removeAt(4);
            } else if (breakage == QLatin1String("latest")) {
                object.insert(QStringLiteral("latestVersion"), 99);
            } else if (breakage == QLatin1String("no-sql")) {
                QVERIFY(QFile::remove(QDir(broken).filePath(QStringLiteral("0007.sql"))));
            }
            object.insert(QStringLiteral("migrations"), list);
            manifest = QJsonDocument(object).toJson();
        }));

        auto expectRefused = [&](auto &&call) {
            try {
                call();
            } catch (const CoreError &error) {
                QVERIFY2(error.message().contains(message), qPrintable(error.message()));
                return;
            }
            QFAIL("the broken migration set was accepted");
        };

        expectRefused([&]() { CoreDatabase::checkCompatibility(databasePath, broken); });
        QCOMPARE(fileHash(databasePath), before);

        // A brand-new database is refused too, before it is created.
        const QString newPath = directory.filePath(QStringLiteral("new.db"));
        expectRefused([&]() { CoreDatabase::checkCompatibility(newPath, broken); });
        QVERIFY(!QFile::exists(newPath));

        // runMigrations checks the manifest before its first statement.
        {
            CoreDatabase database;
            database.open(databasePath);
            expectRefused([&]() { database.runMigrations(broken); });
            QCOMPARE(database.userVersion(), CoreDatabase::latestBundledVersion());
            QCOMPARE(database.prepare(QStringLiteral("SELECT count(*) FROM libraries")).scalar().toInt(), 1);
        }
        QCOMPARE(fileHash(databasePath), before);
    }

    // M1 6b: a database from a newer Archivist is refused at startup and left
    // byte for byte as it was, journal mode included.
    void aNewerDatabaseIsRefusedAndLeftUntouched()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString databasePath = directory.filePath(QStringLiteral("archivist.db"));
        const int future = CoreDatabase::latestBundledVersion() + 1;
        {
            sqlite3 *raw = nullptr;
            QCOMPARE(sqlite3_open(databasePath.toUtf8().constData(), &raw), SQLITE_OK);
            const QByteArray sql = QStringLiteral(
                "PRAGMA journal_mode = DELETE; CREATE TABLE from_the_future (v TEXT); "
                "INSERT INTO from_the_future VALUES ('keep'); PRAGMA user_version = %1;"
            ).arg(future).toUtf8();
            QCOMPARE(sqlite3_exec(raw, sql.constData(), nullptr, nullptr, nullptr), SQLITE_OK);
            sqlite3_close(raw);
        }
        const QByteArray before = fileHash(databasePath);

        CoreRuntime runtime;
        QVERIFY(!runtime.start(databasePath));
        QVERIFY2(runtime.errorMessage().contains(QStringLiteral("schema version %1").arg(future)), qPrintable(runtime.errorMessage()));
        QVERIFY(runtime.errorMessage().contains(QStringLiteral("Nothing was changed")));
        runtime.stop();

        QCOMPARE(fileHash(databasePath), before);
        QVERIFY(!QFile::exists(databasePath + QStringLiteral("-wal")));

        // runMigrations refuses it too, if something opens it directly.
        CoreDatabase database;
        database.open(databasePath);
        bool refused = false;
        try {
            database.runMigrations();
        } catch (const CoreError &error) {
            refused = error.message().contains(QStringLiteral("only knows versions up to"));
        }
        QVERIFY(refused);
        QCOMPARE(database.userVersion(), future);
    }

    // M1 6b: when a migration fails, its transaction rolls back, the ones
    // before it in the same run stay, and the error names the version the
    // database is left at.
    void aFailingMigrationRollsBackToTheLastGoodVersion()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const int latest = CoreDatabase::latestBundledVersion();
        const QString broken = directory.filePath(QStringLiteral("broken"));
        QVERIFY(brokenMigrations(broken, [&](QByteArray &manifest) {
            QJsonObject object = manifestObject(manifest);
            QJsonArray list = object.value(QStringLiteral("migrations")).toArray();
            for (int extra = latest + 1; extra <= latest + 2; ++extra) {
                list.append(QJsonObject{
                    {QStringLiteral("version"), extra},
                    {QStringLiteral("file"), QStringLiteral("%1.sql").arg(extra)},
                    {QStringLiteral("foreignKeysDisabled"), false},
                    {QStringLiteral("checkForeignKeys"), false},
                });
            }
            object.insert(QStringLiteral("migrations"), list);
            object.insert(QStringLiteral("latestVersion"), latest + 2);
            manifest = QJsonDocument(object).toJson();
        }));
        auto writeSql = [&](int version, const QByteArray &sql) {
            QFile file(QDir(broken).filePath(QStringLiteral("%1.sql").arg(version)));
            return file.open(QIODevice::WriteOnly) && file.write(sql) == sql.size();
        };
        QVERIFY(writeSql(latest + 1, "CREATE TABLE next_good (v TEXT);"));
        // Creates a table, then fails: the table must not survive.
        QVERIFY(writeSql(latest + 2, "CREATE TABLE next_partial (v TEXT); INSERT INTO no_such_table VALUES (1);"));

        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));
        database.runMigrations();
        QCOMPARE(database.userVersion(), latest);

        QString message;
        try {
            database.runMigrations(broken);
        } catch (const CoreError &error) {
            message = error.message();
        }
        QVERIFY2(message.contains(QStringLiteral("Migration %1 failed and was rolled back; the database stays at schema version %2")
                     .arg(latest + 2).arg(latest + 1)), qPrintable(message));
        QVERIFY(message.contains(QStringLiteral("no_such_table")));
        QCOMPARE(database.userVersion(), latest + 1);
        QVERIFY(database.tableExists(QStringLiteral("next_good")));
        QVERIFY(!database.tableExists(QStringLiteral("next_partial")));
        QVERIFY(!database.inTransaction());
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA foreign_keys")).scalar().toInt(), 1);
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
    }

    // M1 6c: the next schema version is just one more SQL file and manifest
    // entry. A temporary v(latest+1) that adds a column applies on top of the
    // shipped ones to the populated v23 fixture, and old rows get its default.
    void aNextVersionMigrationAppliesOnTopOfTheShippedOnes()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const int latest = CoreDatabase::latestBundledVersion();
        const int next = latest + 1;
        const QString nextFile = QStringLiteral("%1.sql").arg(next, 4, 10, QLatin1Char('0'));

        const QString v23 = directory.filePath(QStringLiteral("migrations-v23"));
        QVERIFY(QDir().mkpath(v23));
        QVERIFY(copyMigrationsUpTo(23, v23));
        const QString withNext = directory.filePath(QStringLiteral("migrations-next"));
        QVERIFY(brokenMigrations(withNext, [&](QByteArray &manifest) {
            QJsonObject object = manifestObject(manifest);
            QJsonArray list = object.value(QStringLiteral("migrations")).toArray();
            list.append(QJsonObject{
                {QStringLiteral("version"), next},
                {QStringLiteral("file"), nextFile},
                {QStringLiteral("foreignKeysDisabled"), false},
                {QStringLiteral("checkForeignKeys"), false},
            });
            object.insert(QStringLiteral("migrations"), list);
            object.insert(QStringLiteral("latestVersion"), next);
            manifest = QJsonDocument(object).toJson();
        }));
        {
            QFile sql(QDir(withNext).filePath(nextFile));
            QVERIFY(sql.open(QIODevice::WriteOnly));
            sql.write(QStringLiteral(
                "-- Schema version %1 (test only).\n"
                "ALTER TABLE libraries ADD COLUMN colour TEXT NOT NULL DEFAULT 'harbour';\n"
                "CREATE INDEX libraries_colour_index ON libraries(colour);\n"
            ).arg(next).toUtf8());
        }

        const QString databasePath = directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(databasePath);
            QCOMPARE(database.runMigrations(v23), 23);
            QFile fixture(QStringLiteral(ARCHIVIST_TEST_FIXTURES "/database-v23.sql"));
            QVERIFY(fixture.open(QIODevice::ReadOnly));
            database.exec(QString::fromUtf8(fixture.readAll()));
        }

        CoreDatabase::checkCompatibility(databasePath, withNext);
        CoreDatabase database;
        database.open(databasePath);
        QCOMPARE(database.runMigrations(withNext), next - 23);
        QCOMPARE(database.userVersion(), next);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM libraries WHERE colour = 'harbour'")), 2);
        QCOMPARE(countOf(database, QStringLiteral("SELECT count(*) FROM messages")), 2);
        QCOMPARE(database.prepare(QStringLiteral("PRAGMA integrity_check")).scalar().toString(), QStringLiteral("ok"));
        QVERIFY(database.prepare(QStringLiteral("PRAGMA foreign_key_check")).all().isEmpty());
        QCOMPARE(database.runMigrations(withNext), 0);

        // To the shipped build this database is now from the future.
        database.close();
        bool refused = false;
        try {
            CoreDatabase::checkCompatibility(databasePath);
        } catch (const CoreError &error) {
            refused = error.message().contains(QStringLiteral("schema version %1").arg(next));
        }
        QVERIFY(refused);
    }

    // Version 29: agents saved before "Edit Studio drafts" existed get it when
    // they still have every earlier default; restricted ones don't.
    void savedAgentsGetTheStudioPermissionUnlessRestricted()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v28 = directory.filePath(QStringLiteral("migrations-v28"));
        QVERIFY(QDir().mkpath(v28));
        QVERIFY(copyMigrationsUpTo(28, v28));
        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));
        QCOMPARE(database.runMigrations(v28), 28);

        const auto save = [&](const QString &id, const QString &policy) {
            database.prepare(QStringLiteral("INSERT INTO agents (id, name, policy_config) VALUES (?, ?, ?)"))
                .bind(1, id).bind(2, id).bind(3, policy).run();
        };
        save(QStringLiteral("untouched"), QStringLiteral("{}"));
        save(QStringLiteral("defaults"), QStringLiteral(R"({"maxAttempts":3,"permissions":["library.read","library.propose_edits","workspace.arrange","models.paid"]})"));
        save(QStringLiteral("more"), QStringLiteral(R"({"permissions":["library.read","library.propose_edits","workspace.arrange","tasks.delegate","models.paid"]})"));
        save(QStringLiteral("restricted"), QStringLiteral(R"({"permissions":["library.read","models.paid"]})"));
        save(QStringLiteral("none"), QStringLiteral(R"({"permissions":[]})"));

        QVERIFY(database.runMigrations() >= 1);
        const auto stored = [&](const QString &id) {
            return QJsonDocument::fromJson(database.prepare(QStringLiteral("SELECT policy_config FROM agents WHERE id = ?")).bind(1, id).scalar().toString().toUtf8()).object();
        };
        const auto has = [&](const QString &id) {
            return stored(id).value(QStringLiteral("permissions")).toArray().contains(QStringLiteral("studio.edit"));
        };
        QVERIFY(stored(QStringLiteral("untouched")).isEmpty());
        QVERIFY(has(QStringLiteral("defaults")));
        QCOMPARE(stored(QStringLiteral("defaults")).value(QStringLiteral("maxAttempts")).toInt(), 3);
        QVERIFY(has(QStringLiteral("more")));
        QCOMPARE(stored(QStringLiteral("more")).value(QStringLiteral("permissions")).toArray().size(), 6);
        QVERIFY(!has(QStringLiteral("restricted")));
        QVERIFY(!has(QStringLiteral("none")));
    }

    // Version 32 (final audit, issue 2): an older message is owned only on
    // evidence, the run that answered it. Migration 31's guess (the chat's
    // Agent, else the built-in one) is undone for messages without a run.
    void olderMessagesAreOwnedOnlyOnEvidence()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v30 = directory.filePath(QStringLiteral("migrations-v30"));
        QVERIFY(QDir().mkpath(v30));
        QVERIFY(copyMigrationsUpTo(30, v30));
        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));
        QCOMPARE(database.runMigrations(v30), 30);

        const QString owner = QStringLiteral("00000000-0000-4000-8000-000000000001");
        database.exec(QStringLiteral("INSERT INTO chats (id, title, type) VALUES ('chat', 'Chat', 'standard')"));
        for (const QString &id : {QStringLiteral("asked"), QStringLiteral("answered"), QStringLiteral("orphan")}) {
            database.prepare(QStringLiteral("INSERT INTO messages (id, chat_id, role, content) VALUES (?, 'chat', ?, 'text')"))
                .bind(1, id).bind(2, id == QStringLiteral("answered") ? QStringLiteral("assistant") : QStringLiteral("user")).run();
        }
        database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, context_compiler_version, provider, model) "
                                        "VALUES ('run', 'chat', ?, 'asked', 'answered', 'recent-history', 1, 'openai', 'model')"))
            .bind(1, owner).run();

        QVERIFY(database.runMigrations() >= 1);
        const auto ownerOf = [&](const QString &id) {
            return database.prepare(QStringLiteral("SELECT agent_id FROM messages WHERE id = ?")).bind(1, id).scalar();
        };
        QCOMPARE(ownerOf(QStringLiteral("asked")).toString(), owner);
        QCOMPARE(ownerOf(QStringLiteral("answered")).toString(), owner);
        QVERIFY(ownerOf(QStringLiteral("orphan")).isNull());
    }

    // A real profile made by older development code already had
    // messages.agent_id (and agent_name) before migration 31 adds it. The
    // upgrade keeps the column, still backfills it, and goes on to the latest
    // version instead of leaving the app without its data.
    void aColumnAnOlderBuildAlreadyAddedDoesNotBlockTheUpgrade()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString v30 = directory.filePath(QStringLiteral("migrations-v30"));
        QVERIFY(QDir().mkpath(v30));
        QVERIFY(copyMigrationsUpTo(30, v30));
        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));
        QCOMPARE(database.runMigrations(v30), 30);
        database.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN agent_id TEXT REFERENCES agents(id) ON DELETE SET NULL"));
        database.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN agent_name TEXT"));
        database.exec(QStringLiteral("CREATE INDEX messages_agent_id_index ON messages(agent_id)"));
        database.exec(QStringLiteral("INSERT INTO chats (id, title, type) VALUES ('chat', 'Chat', 'standard')"));
        database.exec(QStringLiteral("INSERT INTO messages (id, chat_id, role, content, agent_name) VALUES ('kept', 'chat', 'user', 'text', 'Legacy')"));
        database.exec(QStringLiteral("INSERT INTO messages (id, chat_id, role, content) VALUES ('answer', 'chat', 'assistant', 'text')"));
        const QString owner = QStringLiteral("00000000-0000-4000-8000-000000000001");
        database.prepare(QStringLiteral("INSERT INTO ai_runs (id, chat_id, agent_id, user_message_id, assistant_message_id, context_compiler_id, context_compiler_version, provider, model) "
                                        "VALUES ('run', 'chat', ?, 'kept', 'answer', 'recent-history', 1, 'openai', 'model')"))
            .bind(1, owner).run();

        QCOMPARE(database.runMigrations(), CoreDatabase::latestBundledVersion() - 30);
        QCOMPARE(database.userVersion(), CoreDatabase::latestBundledVersion());
        // Backfilled like any other message, and the old column's value kept.
        QCOMPARE(database.prepare(QStringLiteral("SELECT agent_id FROM messages WHERE id = 'kept'")).scalar().toString(), owner);
        QCOMPARE(database.prepare(QStringLiteral("SELECT agent_name FROM messages WHERE id = 'kept'")).scalar().toString(), QStringLiteral("Legacy"));
    }

    // A backup or copy of a WAL database has no -shm beside it. Its schema
    // version can still be read without writing anything.
    void aWalCopyWithoutItsSharedMemoryFileCanBeChecked()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("archivist.db"));
        {
            CoreDatabase database;
            database.open(path);
            database.runMigrations();
        }
        QVERIFY(!QFile::exists(path + QStringLiteral("-shm")) || QFile::remove(path + QStringLiteral("-shm")));
        QVERIFY(!QFile::exists(path + QStringLiteral("-wal")) || QFile::remove(path + QStringLiteral("-wal")));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray header = file.read(20);
        file.close();
        QCOMPARE(int(header.at(18)), 2); // still marked as WAL
        const QByteArray before = [&] { QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        // Where no -shm can be made beside it (a read-only folder, as a
        // backup often is), the plain read-only open fails.
        const QFileDevice::Permissions permissions = QFile::permissions(directory.path());
        QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        bool refused = false;
        try {
            CoreDatabase::checkCompatibility(path);
        } catch (const CoreError &) {
            refused = true;
        }
        QFile::setPermissions(directory.path(), permissions);
        QVERIFY(!refused);
        const QByteArray after = [&] { QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll(); }();
        QVERIFY(before == after);
    }

    // Any other failure still fails the migration.
    void anAddColumnOnAMissingTableStillFails()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QDir().mkpath(directory.filePath(QStringLiteral("m")));
        QVERIFY(copyMigrationsUpTo(1, directory.filePath(QStringLiteral("m"))));
        QFile extra(directory.filePath(QStringLiteral("m/0002.sql")));
        QVERIFY(extra.open(QIODevice::WriteOnly));
        extra.write("-- Schema version 2.\nALTER TABLE nowhere ADD COLUMN x TEXT;\n");
        extra.close();
        QJsonObject manifest = readJson(directory.filePath(QStringLiteral("m/migrations.json")));
        QJsonArray entries = manifest.value(QStringLiteral("migrations")).toArray();
        entries.append(QJsonObject{{QStringLiteral("version"), 2}, {QStringLiteral("file"), QStringLiteral("0002.sql")},
                                   {QStringLiteral("foreignKeysDisabled"), false}, {QStringLiteral("checkForeignKeys"), false}});
        manifest.insert(QStringLiteral("migrations"), entries);
        manifest.insert(QStringLiteral("latestVersion"), 2);
        QFile out(directory.filePath(QStringLiteral("m/migrations.json")));
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(QJsonDocument(manifest).toJson());
        out.close();
        CoreDatabase database;
        database.open(directory.filePath(QStringLiteral("archivist.db")));
        bool failed = false;
        try {
            database.runMigrations(directory.filePath(QStringLiteral("m")));
        } catch (const CoreError &) {
            failed = true;
        }
        QVERIFY(failed);
        QCOMPARE(database.userVersion(), 1);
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

    // A store may be destroyed while its jobs finish on another thread (a
    // window closes, a test ends). The worker must not touch it, and its
    // callback must not run. Before the fix this crashed within a few
    // hundred rounds.
    void aContextMayBeDestroyedWhileItsJobsFinish()
    {
        QTemporaryDir directory;
        CoreRuntime runtime;
        QVERIFY(runtime.start(directory.filePath(QStringLiteral("archivist.db"))));

        int late = 0;
        for (int round = 0; round < 4000; ++round) {
            {
                QObject context;
                for (int job = 0; job < 4; ++job) {
                    runtime.run([](CoreDatabase &) { return QVariant(1); }, &context, [&late](const CoreResult &) { ++late; });
                }
                if (round % 10 == 0) {
                    runtime.write([](CoreDatabase &) { return QVariant(1); }, &context, [&late](const CoreResult &) { ++late; });
                }
                // Vary where in the job's life the context goes away.
                QElapsedTimer spin;
                spin.start();
                while (spin.nsecsElapsed() < (round % 100) * 1000) {
                }
            }
            if (round % 100 == 0) {
                QCoreApplication::processEvents();
            }
        }

        // A context that stays alive still gets its results, on its thread.
        int delivered = 0;
        QThread *callbackThread = nullptr;
        const auto done = [&](const CoreResult &result) {
            QVERIFY(result.ok);
            callbackThread = QThread::currentThread();
            ++delivered;
        };
        runtime.run([](CoreDatabase &) { return QVariant(1); }, this, done);
        runtime.write([](CoreDatabase &) { return QVariant(1); }, this, done);
        QTRY_COMPARE_WITH_TIMEOUT(delivered, 2, 20000);
        QCOMPARE(callbackThread, QThread::currentThread());
        QCOMPARE(late, 0);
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
