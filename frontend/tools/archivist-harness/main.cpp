// archivist-harness: validate or run a harness file (agents/harnesses) from
// the command line, through the same Core code the app uses.
//
//   archivist-harness validate <harness.json> [--personalities <dir>]
//   archivist-harness run <harness.json> --library <folder> [--personalities <dir>]
//                         [--allow-paid --max-spend <US dollars>]
//                         [--profile <empty folder>] [--timeout <seconds>] [--report <file>]
//
// run makes a throwaway profile (or uses --profile: an empty folder, which
// it marks, or one it marked before; a real Archivist profile is refused,
// see harness_profile.h), adds <folder> as the Library every memory scope
// is bound to, and runs the harness with the task runner. Each member uses
// the provider and model its engine names.
//
// Connections are the ones configured in Archivist, borrowed by reference
// (harness_connections.h): a key is held in memory and never written to the
// throwaway profile, the output or the report. A paid provider is used only
// with --allow-paid and --max-spend, and only when the harness's own budget
// fits in it; the runtime then reserves the most each request can cost
// before sending it. Without a paid member no key is read at all.
//
// Isolation: the runner claims, reviews and recovers only this run's tasks,
// and may send requests only to the providers the harness names. It prints
// the run report as JSON and exits 0 when the root task completed.
#include "Core/Database/core_database.h"
#include "Core/Domains/Agents/personality_assets.h"
#include "Core/Domains/Identity/local_profiles.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/harness_connections.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Orchestration/harness_runs.h"
#include "Core/Domains/Orchestration/harness_spec.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_model.h"
#include "Core/Domains/Orchestration/task_runner.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/database_location.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

namespace
{
QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err()
{
    static QTextStream stream(stderr);
    return stream;
}

QString defaultPersonalities(const QString &harnessPath)
{
    // agents/harnesses/x.json -> agents/personalities
    return QFileInfo(harnessPath).absoluteDir().absoluteFilePath(QStringLiteral("../personalities"));
}

std::optional<QVariantMap> loadSpec(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        err() << "Can't read " << path << "\n";
        return std::nullopt;
    }
    QString error;
    auto spec = HarnessSpec::parseJson(file.readAll(), &error);
    if (!spec) {
        err() << path << ": " << error << "\n";
    }
    return spec;
}

bool checkPersonalities(const QVariantMap &spec, const QString &directory)
{
    bool ok = true;
    for (const QVariant &item : spec.value(QStringLiteral("members")).toList()) {
        const QVariantMap member = item.toMap();
        const QVariantMap locked = member.value(QStringLiteral("personality")).toMap();
        if (locked.isEmpty()) {
            out() << "  " << member.value(QStringLiteral("id")).toString() << ": existing Agent " << member.value(QStringLiteral("agentId")).toString() << "\n";
            continue;
        }
        QString error;
        const auto personality = PersonalityAssets::load(directory, locked.value(QStringLiteral("id")).toString(), &error);
        if (!personality) {
            err() << "  " << member.value(QStringLiteral("id")).toString() << ": " << error << "\n";
            ok = false;
            continue;
        }
        const bool versionOk = personality->value(QStringLiteral("version")).toInt() == locked.value(QStringLiteral("version")).toInt();
        const bool hashOk = !locked.contains(QStringLiteral("sha256")) || locked.value(QStringLiteral("sha256")) == personality->value(QStringLiteral("sha256"));
        out() << "  " << member.value(QStringLiteral("id")).toString() << ": personality " << locked.value(QStringLiteral("id")).toString() << " v"
              << personality->value(QStringLiteral("version")).toInt() << " sha256 " << personality->value(QStringLiteral("sha256")).toString().left(12)
              << (versionOk && hashOk ? "" : "  MISMATCH with the harness's lock") << "\n";
        ok = ok && versionOk && hashOk;
    }
    return ok;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    // The app's identity, so its settings and saved keys are found where
    // the app keeps them. They are only read.
    QCoreApplication::setApplicationName(QStringLiteral("Archivist"));
    QCoreApplication::setOrganizationName(QStringLiteral("Archivist"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("archivist.local"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Validate or run an Archivist harness file."));
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("validate or run"));
    parser.addPositionalArgument(QStringLiteral("harness"), QStringLiteral("The harness JSON file"));
    parser.addOption({QStringLiteral("personalities"), QStringLiteral("Personality folder (default: ../personalities beside the harness)"), QStringLiteral("dir")});
    parser.addOption({QStringLiteral("library"), QStringLiteral("Folder bound to every memory scope (run)"), QStringLiteral("folder")});
    parser.addOption({QStringLiteral("profile"), QStringLiteral("A disposable profile folder (run; default: a temporary one)"), QStringLiteral("dir")});
    parser.addOption({QStringLiteral("timeout"), QStringLiteral("Seconds before giving up (run; default 600)"), QStringLiteral("seconds"), QStringLiteral("600")});
    parser.addOption({QStringLiteral("report"), QStringLiteral("Also write the run report JSON to this file (run)"), QStringLiteral("file")});
    parser.addOption({QStringLiteral("allow-paid"), QStringLiteral("Allow requests to paid providers (run; needs --max-spend)")});
    parser.addOption({QStringLiteral("max-spend"), QStringLiteral("The most the run may cost, in US dollars (run)"), QStringLiteral("dollars")});
    parser.process(app);

    const QStringList positional = parser.positionalArguments();
    if (positional.size() != 2 || (positional.at(0) != QStringLiteral("validate") && positional.at(0) != QStringLiteral("run"))) {
        parser.showHelp(2);
    }
    const QString harnessPath = positional.at(1);
    const QString personalities = parser.isSet(QStringLiteral("personalities")) ? parser.value(QStringLiteral("personalities")) : defaultPersonalities(harnessPath);

    const auto spec = loadSpec(harnessPath);
    if (!spec) {
        return 1;
    }
    out() << spec->value(QStringLiteral("id")).toString() << " revision " << spec->value(QStringLiteral("revision")).toInt() << ", spec sha256 "
          << spec->value(QStringLiteral("specHash")).toString().left(12) << "\n";
    out() << spec->value(QStringLiteral("members")).toList().size() << " members, " << spec->value(QStringLiteral("connections")).toList().size()
          << " connections, coordinator " << spec->value(QStringLiteral("coordinator")).toString() << "\n";
    for (const QVariant &item : spec->value(QStringLiteral("connections")).toList()) {
        const QVariantMap connection = item.toMap();
        out() << "  " << connection.value(QStringLiteral("from")).toString() << " " << connection.value(QStringLiteral("kind")).toString() << " "
              << connection.value(QStringLiteral("to")).toString() << "\n";
    }
    const bool assetsOk = checkPersonalities(*spec, personalities);
    out().flush();
    if (!assetsOk) {
        return 1;
    }
    if (positional.at(0) == QStringLiteral("validate")) {
        out() << "valid\n";
        return 0;
    }

    const QString library = parser.value(QStringLiteral("library"));
    if (library.isEmpty() || !QFileInfo(library).isDir()) {
        err() << "run needs --library <folder>\n";
        return 2;
    }
    QTemporaryDir temporary;
    QString profileError;
    const auto prepared = HarnessProfile::prepare(parser.isSet(QStringLiteral("profile")) ? parser.value(QStringLiteral("profile")) : temporary.path(), &profileError);
    if (!prepared) {
        err() << profileError << "\n";
        return 2;
    }
    const QString profile = *prepared;
    const QString databasePath = QDir(profile).filePath(QStringLiteral("archivist.db"));
    const QString cachePath = ModelCatalogCache::cachePathForDatabase(databasePath);
    const QStringList providers = HarnessConnections::providersOf(*spec);

    // Register the models the harness names, as discovery would.
    for (const QString &provider : providers) {
        QVariantList models;
        for (const QVariant &item : spec->value(QStringLiteral("members")).toList()) {
            const QVariantMap engine = item.toMap().value(QStringLiteral("engine")).toMap();
            if (engine.value(QStringLiteral("provider")).toString() == provider) {
                models.append(QVariantMap{{QStringLiteral("modelId"), engine.value(QStringLiteral("model"))}, {QStringLiteral("createdAt"), 0}, {QStringLiteral("ownedBy"), provider}});
            }
        }
        ModelCatalogCache::applyDiscovery(cachePath, provider, models);
    }

    HarnessConnections::Authorization authorization;
    authorization.paid = parser.isSet(QStringLiteral("allow-paid"));
    if (parser.isSet(QStringLiteral("max-spend"))) {
        bool number = false;
        const double dollars = parser.value(QStringLiteral("max-spend")).toDouble(&number);
        if (!number || !(dollars > 0) || dollars > 1000) {
            err() << "--max-spend needs an amount in US dollars, such as 0.50.\n";
            return 2;
        }
        authorization.maxSpendMicros = qint64(dollars * 1'000'000.0 + 0.5);
    }
    if (const auto refused = HarnessConnections::refusal(*spec, authorization, cachePath)) {
        err() << *refused << "\n";
        return 2;
    }

    // The person's own profile, resolved as the app does, only to find its
    // connections. Its database is never opened.
    LocalProfiles::selectActiveAtStartup();
    AppProfile::isolateSettings();
    QString connectionError;
    const auto connections = HarnessConnections::Connections::borrow(
        providers, DatabaseLocations::resolve(DatabaseLocations::current()).path, &connectionError
    );
    HarnessProfile::scrubAmbientCredentials();
    if (!connections) {
        err() << connectionError << " Nothing was sent.\n";
        return 2;
    }
    for (const QString &line : connections->describe()) {
        out() << "  connection " << line << "\n";
    }

    CoreDatabase database;
    QString runId;
    QString rootId;
    try {
        database.open(databasePath);
        database.runMigrations();
        const QString libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), QFileInfo(library).absoluteFilePath()}})
                                      .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
        LibraryFiles::scan(database, libraryId);
        HarnessRuns::LaunchOptions options;
        options.personalityDirectory = personalities;
        options.modelCachePath = cachePath;
        const QVariantMap scopes = spec->value(QStringLiteral("libraries")).toMap();
        for (auto scope = scopes.constBegin(); scope != scopes.constEnd(); ++scope) {
            options.bindings.insert(scope.key(), libraryId);
        }
        const QVariantMap launched = HarnessRuns::launch(database, *spec, options);
        runId = launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString();
        rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();
    } catch (const CoreError &error) {
        err() << "Can't launch: " << error.message() << "\n";
        return 1;
    }
    out() << "run " << runId << " started in " << QDir::toNativeSeparators(profile) << "\n";
    out().flush();

    QNetworkAccessManager network;
    TaskRunner::Policy policy;
    policy.pollMs = 200;
    policy.harnessRunId = runId;
    policy.allowedProviders = providers;
    TaskRunner runner(
        database,
        [&network, connections = *connections]() {
            return std::make_unique<ProviderTaskModel>(&network, [connections](const QString &provider) { return connections.configFor(provider); });
        },
        cachePath,
        policy
    );
    QObject::connect(&runner, &TaskRunner::taskChanged, &app, [&](const QString &taskId) {
        const auto task = AgentTasks::taskById(database, taskId);
        if (task) {
            err() << "  " << task->value(QStringLiteral("memberId")).toString() << " " << task->value(QStringLiteral("title")).toString() << ": "
                  << task->value(QStringLiteral("status")).toString() << "\n";
            err().flush();
        }
        const auto root = AgentTasks::taskById(database, rootId);
        if (root && (TaskLifecycle::isTerminal(root->value(QStringLiteral("status")).toString())
                     || root->value(QStringLiteral("status")).toString() == TaskLifecycle::waitingInput)) {
            app.quit();
        }
    });
    // A task held for a person (its budget ran out, a question) can't be
    // answered here: stop once nothing else can move.
    int stuck = 0;
    QTimer held;
    QObject::connect(&held, &QTimer::timeout, &app, [&] {
        const auto count = [&](const QString &statuses) {
            return database.prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE harness_run_id = ? AND status IN (%1)").arg(statuses))
                .bind(1, runId).scalar().toInt();
        };
        stuck = count(QStringLiteral("'waiting_input'")) > 0 && count(QStringLiteral("'queued', 'running'")) == 0 ? stuck + 1 : 0;
        if (stuck < 3) {
            return;
        }
        for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT member_id, status_reason FROM agent_tasks WHERE harness_run_id = ? AND status = 'waiting_input'")).bind(1, runId).all()) {
            err() << "Stopped: " << row.value(QStringLiteral("member_id")).toString() << " is waiting for a person ("
                  << row.value(QStringLiteral("status_reason")).toString() << ").\n";
        }
        app.quit();
    });
    held.start(1000);
    QTimer::singleShot(parser.value(QStringLiteral("timeout")).toInt() * 1000, &app, [&] {
        err() << "Timed out; checkpointing.\n";
        app.quit();
    });
    runner.recover();
    runner.start();
    app.exec();
    runner.shutdown(TaskRunner::Shutdown::Checkpoint);

    const QByteArray report = QJsonDocument(QJsonObject::fromVariantMap(HarnessRuns::report(database, runId))).toJson(QJsonDocument::Indented);
    out() << QString::fromUtf8(report);
    if (parser.isSet(QStringLiteral("report"))) {
        QFile file(parser.value(QStringLiteral("report")));
        if (file.open(QIODevice::WriteOnly)) {
            file.write(report);
        } else {
            err() << "Can't write the report to " << parser.value(QStringLiteral("report")) << "\n";
        }
    }
    qint64 charged = 0;
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT spent_charged_micros FROM agent_tasks WHERE harness_run_id = ?")).bind(1, runId).all()) {
        charged += row.value(QStringLiteral("spent_charged_micros")).toLongLong();
    }
    err() << "Spent at most $" << QString::number(double(charged) / 1'000'000.0, 'f', 4) << " (list prices).\n";
    const bool completed = AgentTasks::requireTask(database, rootId).value(QStringLiteral("status")).toString() == TaskLifecycle::completed;
    database.close();
    return completed ? 0 : 1;
}
