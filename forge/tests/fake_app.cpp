// A stand-in for archivist-qt in Forge's tests (forge/tests/forge_core_test.cpp).
// It answers the two questions Forge asks an installation the way the real
// app does, from files beside it, so tests can build "installations" in
// milliseconds:
//
//   --installation-info   the identity beside it and the profile it resolves
//   --upgrade-database    sets the profile database's user_version to the
//                         build's schema (fake-schema.txt), or fails when
//                         fake-fail-migration exists
//   (no arguments)        runs until stopped, or exits at once when
//                         fake-crash exists
//
// The "system" profile is FAKEAPP_SYSTEM_DIR, since a test must never reach
// the real one.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <sqlite3.h>

namespace
{
QString identityFile()
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int up = 0; up < 6; ++up) {
        if (QFileInfo::exists(dir.filePath(QStringLiteral("archivist-installation.json")))) {
            return dir.filePath(QStringLiteral("archivist-installation.json"));
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return {};
}

QString beside(const QString &name)
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

int schema()
{
    QFile f(beside(QStringLiteral("fake-schema.txt")));
    return f.open(QIODevice::ReadOnly) ? f.readAll().trimmed().toInt() : 42;
}

struct Resolved
{
    QString outcome = QStringLiteral("unmanaged");
    QString profile;
    QString mode;
    QJsonObject identity;
};

Resolved resolve()
{
    Resolved r;
    const QString file = identityFile();
    if (!file.isEmpty()) {
        QFile f(file);
        f.open(QIODevice::ReadOnly);
        r.identity = QJsonDocument::fromJson(f.readAll()).object();
        r.outcome = QStringLiteral("applied");
        const QJsonObject profile = r.identity.value(QStringLiteral("profile")).toObject();
        r.mode = profile.value(QStringLiteral("mode")).toString();
        r.profile = r.mode == QLatin1String("directory") ? profile.value(QStringLiteral("path")).toString() : qEnvironmentVariable("FAKEAPP_SYSTEM_DIR");
    }
    // A test profile always wins, as in the real app.
    if (!qEnvironmentVariableIsEmpty("ARCHIVIST_PROFILE_DIR")) {
        r.profile = qEnvironmentVariable("ARCHIVIST_PROFILE_DIR");
        r.mode = QStringLiteral("test");
        r.outcome = QStringLiteral("applied");
    }
    if (r.profile.isEmpty() && r.outcome == QLatin1String("applied")) {
        r.outcome = QStringLiteral("refused");
    }
    // Like the real app: a live Forge maintenance marker refuses every run
    // but Forge's own (installation_identity.cpp).
    if (r.mode != QLatin1String("test") && r.outcome == QLatin1String("applied")) {
        QFile marker(QDir(r.profile).filePath(QStringLiteral("forge-maintenance.json")));
        if (marker.open(QIODevice::ReadOnly)) {
            const QJsonObject m = QJsonDocument::fromJson(marker.readAll()).object();
            const QString ours = qEnvironmentVariable("ARCHIVIST_FORGE_MAINTENANCE");
            if (ours.isEmpty() || ours != m.value(QStringLiteral("forgeOperation")).toString()) {
                r.outcome = QStringLiteral("refused");
            }
        }
    }
    return r;
}

int userVersion(sqlite3 *db)
{
    sqlite3_stmt *statement = nullptr;
    int version = 0;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &statement, nullptr) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW) {
        version = sqlite3_column_int(statement, 0);
    }
    sqlite3_finalize(statement);
    return version;
}

void print(const QJsonObject &o)
{
    fputs(QJsonDocument(o).toJson(QJsonDocument::Indented).constData(), stdout);
    fflush(stdout);
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    const Resolved r = resolve();

    if (args.contains(QStringLiteral("--installation-info"))) {
        print({{QStringLiteral("version"), QStringLiteral("fake")},
               {QStringLiteral("latestSchema"), schema()},
               {QStringLiteral("executable"), QCoreApplication::applicationFilePath()},
               {QStringLiteral("identity"), QJsonObject{{QStringLiteral("outcome"), r.outcome}, {QStringLiteral("profileDirectory"), r.profile},
                                                        {QStringLiteral("profileMode"), r.mode},
                                                        {QStringLiteral("installationId"), r.identity.value(QStringLiteral("installationId"))},
                                                        {QStringLiteral("channel"), r.identity.value(QStringLiteral("channel"))}}},
               {QStringLiteral("dataDirectory"), r.profile},
               {QStringLiteral("profilesRoot"), r.profile},
               {QStringLiteral("database"), QJsonObject{{QStringLiteral("path"), QDir(r.profile).filePath(QStringLiteral("archivist.db"))}}}});
        return 0;
    }

    if (args.contains(QStringLiteral("--upgrade-database"))) {
        if (r.outcome != QLatin1String("applied")) {
            fputs("installation refused\n", stderr);
            return 78;
        }
        const QString path = QDir(r.profile).filePath(QStringLiteral("archivist.db"));
        if (QFileInfo::exists(beside(QStringLiteral("fake-slow-migration")))) {
            QThread::sleep(30); // long enough for a test to interrupt it
        }
        const bool existed = QFileInfo::exists(path);
        QDir().mkpath(r.profile);
        sqlite3 *db = nullptr;
        sqlite3_open(path.toUtf8().constData(), &db);
        const int from = userVersion(db);
        QJsonObject entry{{QStringLiteral("path"), path}, {QStringLiteral("existed"), existed}, {QStringLiteral("from"), from}};
        if (QFileInfo::exists(beside(QStringLiteral("fake-fail-migration")))) {
            sqlite3_close(db);
            entry.insert(QStringLiteral("ok"), false);
            entry.insert(QStringLiteral("to"), from);
            entry.insert(QStringLiteral("error"), QStringLiteral("migration %1 failed: no such column: fake").arg(schema()));
            print({{QStringLiteral("ok"), false}, {QStringLiteral("latestSchema"), schema()}, {QStringLiteral("databases"), QJsonArray{entry}}});
            return 1;
        }
        const QByteArray sql = QStringLiteral("CREATE TABLE IF NOT EXISTS fake_migrations(version INTEGER, at TEXT DEFAULT CURRENT_TIMESTAMP);"
                                              "INSERT INTO fake_migrations(version) VALUES (%1); PRAGMA user_version = %1;").arg(schema()).toUtf8();
        char *error = nullptr;
        const bool ok = sqlite3_exec(db, sql.constData(), nullptr, nullptr, &error) == SQLITE_OK;
        entry.insert(QStringLiteral("ok"), ok);
        entry.insert(QStringLiteral("to"), userVersion(db));
        entry.insert(QStringLiteral("applied"), schema() - from);
        if (error) {
            entry.insert(QStringLiteral("error"), QString::fromUtf8(error));
            sqlite3_free(error);
        }
        sqlite3_close(db);
        print({{QStringLiteral("ok"), ok}, {QStringLiteral("latestSchema"), schema()}, {QStringLiteral("databases"), QJsonArray{entry}}});
        return ok ? 0 : 1;
    }

    // A launch.
    if (r.outcome != QLatin1String("applied")) {
        return 78;
    }
    if (QFileInfo::exists(beside(QStringLiteral("fake-crash")))) {
        if (QFileInfo::exists(beside(QStringLiteral("fake-block-restore")))) {
            const QString key = QDir(r.profile).filePath(QStringLiteral("credential-vault.key"));
            QFile::remove(key);
            QDir().mkdir(key);
        }
        return 3;
    }
    QFile log(QDir(r.profile).filePath(QStringLiteral("launches.log")));
    QDir().mkpath(r.profile);
    if (log.open(QIODevice::Append)) {
        log.write(QByteArray::number(QCoreApplication::applicationPid()) + '\n');
        log.close();
    }
    for (int i = 0; i < 600; ++i) {
        QThread::msleep(100);
    }
    return 0;
}
