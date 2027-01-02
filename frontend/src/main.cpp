#include <QCoreApplication>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QDir>
#include <QDesktopServices>
#include <QProcess>
#include <QUrl>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QStringList>
#include <QStandardPaths>
#include <QVariantMap>
#include <QtEnvironmentVariables>
#include <atomic>
#include <cstdio>
#include <memory>
#include <qqml.h>

#include "App/Domains/Account/account_store.h"
#include "App/Services/guarded_application.h"
#include "App/Domains/Account/hat_store.h"
#include "App/Domains/Account/memory_inspector_store.h"
#include "App/Domains/Account/memory_manager_store.h"
#include "App/Domains/Toolbox/toolbox_store.h"
#include "App/Domains/Lab/lab_store.h"
#include "Core/Domains/Lab/lab_tools.h"
#include "App/Domains/Agent/agent_draft_store.h"
#include "App/Domains/Agent/agent_store.h"
#include "Core/Domains/Agents/agent_draft_gateway.h"
#include "App/Domains/Studio/studio_store.h"
#include "Core/Domains/Studio/studio_gateway.h"
#include "App/Domains/Chat/chat_draft_store.h"
#include "App/Domains/Chat/chat_store.h"
#include "App/Domains/Chat/chat_text_item.h"
#include "App/Domains/Chat/chat_ui.h"
#include "App/Domains/Chat/message_block_parser.h"
#include "App/Domains/Collection/collection_store.h"
#include "App/Domains/Files/markdown_document_bridge.h"
#include "App/Domains/Files/document_preview_service.h"
#include "App/Domains/Library/library_store.h"
#include "App/Domains/Home/home_store.h"
#include "App/Domains/Onboarding/onboarding_store.h"
#include "App/Domains/Capabilities/capability_store.h"
#include "App/Domains/Tutorials/tutorial_store.h"
#include "App/Domains/Shell/shell_store.h"
#include "App/Domains/Worktree/worktree_store.h"
#include "App/Domains/Documents/document_store.h"
#include "App/Domains/Documents/unsaved_recovery.h"
#include "App/Domains/Workspace/workspace_agent_bridge.h"
#include "App/Domains/Workspace/workspace_store.h"
#include "App/Services/qml_services.h"
#include "Core/Support/installation_identity.h"
#include "Core/Database/core_database.h"
#include "Core/core_error.h"
#include "App/Services/runtime_trace_store.h"
#include "App/Services/workspace_state_store.h"
#include "App/Services/interface_scale.h"
#include "App/Services/library_updates.h"
#include "App/Services/live_recorder.h"
#include "App/Services/ui_lab.h"
#include "App/Services/windows_frame.h"
#include "Core/Support/database_location.h"
#include "App/Services/web_engine_bootstrap.h"
#if defined(Q_OS_MACOS)
#include "App/Services/ui_lab_mac.h"
#endif
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Domains/Knowledge/knowledge_service.h"
#include "Core/Domains/Orchestration/agent_draft_tool.h"
#include "Core/Domains/Execution/command_jobs.h"
#include "Core/Domains/Execution/execution_tools.h"
#include "Core/Domains/Skills/skill_tools.h"
#include "Core/Domains/Improvement/improvement_tools.h"
#include "Core/Domains/Mcp/mcp_tools.h"
#include "Core/Domains/Studio/studio_tools.h"
#include "Core/Domains/Orchestration/task_service.h"
#include "Core/Domains/Orchestration/task_tools.h"
#include "Core/Domains/Orchestration/task_worktree_tools.h"
#include "Core/Domains/Preparation/preparation_service.h"
#include "Core/Domains/Retrieval/semantic_index_service.h"
#include "Core/Domains/Ide/ide_server.h"
#include "Core/Domains/Identity/auth_backend.h"
#include "Core/Domains/Identity/local_profiles.h"
#include "Core/Domains/Themes/code_theme_library.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/login_environment.h"
#include "Core/core_runtime.h"

class SourceQmlInterceptor final : public QQmlAbstractUrlInterceptor
{
public:
    explicit SourceQmlInterceptor(const QString &sourceRoot)
        : m_sourceRoot(QDir(sourceRoot).absolutePath())
    {
    }

    QUrl intercept(const QUrl &url, DataType type) override
    {
        if (type == QmldirFile || url.scheme() != QStringLiteral("qrc"))
            return url;

        const QString resource = url.path();
        const QStringList prefixes = {
            QStringLiteral("/qt/qml/Archivist/qml/"),
            QStringLiteral("/qt/qml/Archivist/"),
        };

        for (const QString &prefix : prefixes) {
            if (!resource.startsWith(prefix))
                continue;

            const QString relative = resource.mid(prefix.size());
            if (relative.isEmpty() || relative.startsWith(QStringLiteral("../"))
                || relative.contains(QStringLiteral("/../")))
                return url;

            const QString source = QDir(m_sourceRoot).absoluteFilePath(relative);
            if (QFileInfo(source).isFile()) {
                m_redirects.fetch_add(1, std::memory_order_relaxed);
                return QUrl::fromLocalFile(source);
            }
        }

        return url;
    }

    int redirectedCount() const
    {
        return m_redirects.load(std::memory_order_relaxed);
    }

private:
    const QString m_sourceRoot;
    std::atomic<int> m_redirects {0};
};

static void setApplicationIdentity()
{
    QCoreApplication::setApplicationName("Archivist");
    QCoreApplication::setApplicationVersion("0.1.0");
    QCoreApplication::setOrganizationName("Archivist");
    QCoreApplication::setOrganizationDomain("archivist.local");
}

// `archivist-qt --qml-types` prints the tooling metadata for every type in
// Archivist.Services (frontend/qml-tooling/.../plugins.qmltypes) and exits.
static bool argumentPresent(int argc, char *argv[], const char *name)
{
    for (int index = 1; index < argc; ++index) {
        if (qstrcmp(argv[index], name) == 0) {
            return true;
        }
    }
    return false;
}

// `archivist-qt --database-location` prints which database this build would
// open, and why, as JSON, then exits without opening it or showing a window.
static bool databaseLocationRequested(int argc, char *argv[])
{
    for (int index = 1; index < argc; ++index) {
        if (qstrcmp(argv[index], "--database-location") == 0) {
            return true;
        }
    }
    return false;
}

// Prints a refusal from the installation identity and, when there is a
// display, shows it in a small window so a person who double-clicked the
// app sees why it didn't open. Returns the exit code.
static int reportInstallationRefusal(const InstallationIdentity::Decision &decision, bool showWindow)
{
    const QByteArray text = ("[Installation] " + decision.message + "\n").toUtf8();
    fputs(text.constData(), stderr);
    if (!showWindow || qEnvironmentVariable("QT_QPA_PLATFORM") == QLatin1String("offscreen")) {
        return 78;
    }
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("refusalMessage"), decision.message);
    engine.loadData(R"QML(
import QtQuick
import QtQuick.Controls.Basic
Window {
    width: 520; height: 200; visible: true; color: "#1b1c1f"
    title: "Archivist can't open this profile"
    Column {
        anchors.fill: parent; anchors.margins: 24; spacing: 16
        Text { width: parent.width; wrapMode: Text.Wrap; color: "#ecebe8"; font.pixelSize: 15; font.weight: Font.DemiBold
               text: "Archivist didn't start" }
        Text { width: parent.width; wrapMode: Text.Wrap; color: "#b9b7b2"; font.pixelSize: 13; text: refusalMessage }
        Button { text: "Close"; onClicked: Qt.quit() }
    }
}
)QML");
    if (engine.rootObjects().isEmpty()) {
        return 78;
    }
    QGuiApplication::exec();
    return 78;
}

// `archivist-qt --installation-info` prints, as JSON, this build's schema
// version and how its installation identity resolved, then exits without
// opening a database. Forge records it as launch evidence.
static int printInstallationInfo(const InstallationIdentity::Decision &decision)
{
    QJsonObject object;
    object.insert(QStringLiteral("version"), QCoreApplication::applicationVersion());
    object.insert(QStringLiteral("latestSchema"), CoreDatabase::latestBundledVersion());
    object.insert(QStringLiteral("executable"), QCoreApplication::applicationFilePath());
    object.insert(QStringLiteral("identity"), decision.toJson());
    if (decision.outcome != InstallationIdentity::Outcome::Refused) {
        LocalProfiles::selectActiveAtStartup();
        object.insert(QStringLiteral("database"), QJsonObject::fromVariantMap(DatabaseLocations::resolve(DatabaseLocations::current()).toMap()));
        // Where this run keeps its data and settings, for Forge's backups.
        object.insert(QStringLiteral("dataDirectory"), AppProfile::dataLocation());
        object.insert(QStringLiteral("profilesRoot"), AppProfile::profilesRoot());
        if (AppProfile::isolateSettings()) {
            object.insert(QStringLiteral("settingsFile"), QSettings().fileName());
        }
    }
    fputs(QJsonDocument(object).toJson(QJsonDocument::Indented).constData(), stdout);
    return decision.outcome == InstallationIdentity::Outcome::Refused ? 78 : 0;
}

// `archivist-qt --upgrade-database` migrates every database of the profile
// this run would open (the default one and each local profile's) to this
// build's schema, prints the result as JSON and exits. Forge runs it on an
// isolated copy before a promotion, then on the profile itself while Stable
// is stopped. Each migration is its own transaction (CoreDatabase).
static int upgradeDatabases()
{
    QJsonArray results;
    bool ok = true;
    QStringList paths;
    {
        AppProfile::selectLocalProfile(QString(), QString());
        paths.append(DatabaseLocations::resolve(DatabaseLocations::current()).path);
        LocalProfiles registry(AppProfile::profilesRoot());
        registry.load();
        for (const LocalProfile &profile : registry.profiles()) {
            const QString directory = registry.directoryFor(profile.id);
            const QString path = directory.isEmpty() ? QString() : QDir(directory).filePath(QStringLiteral("archivist.db"));
            if (!path.isEmpty() && QFileInfo::exists(path) && !paths.contains(path)) {
                paths.append(path);
            }
        }
    }
    for (const QString &path : paths) {
        QJsonObject entry;
        entry.insert(QStringLiteral("path"), path);
        entry.insert(QStringLiteral("existed"), QFileInfo::exists(path));
        try {
            CoreDatabase database;
            database.open(path);
            entry.insert(QStringLiteral("from"), database.userVersion());
            const int applied = database.runMigrations();
            entry.insert(QStringLiteral("applied"), applied);
            entry.insert(QStringLiteral("to"), database.userVersion());
            entry.insert(QStringLiteral("ok"), true);
        } catch (const CoreError &error) {
            entry.insert(QStringLiteral("ok"), false);
            entry.insert(QStringLiteral("error"), error.message());
            ok = false;
        }
        results.append(entry);
    }
    QJsonObject object;
    object.insert(QStringLiteral("ok"), ok);
    object.insert(QStringLiteral("latestSchema"), CoreDatabase::latestBundledVersion());
    object.insert(QStringLiteral("databases"), results);
    fputs(QJsonDocument(object).toJson(QJsonDocument::Indented).constData(), stdout);
    return ok ? 0 : 1;
}

int main(int argc, char *argv[])
{
    if (argumentPresent(argc, argv, "--qml-types")) {
        const QByteArray text = QmlServices::qmlTypesDocument().toUtf8();
        fwrite(text.constData(), 1, static_cast<size_t>(text.size()), stdout);
        return 0;
    }

    if (argumentPresent(argc, argv, "--installation-info") || argumentPresent(argc, argv, "--upgrade-database")) {
        QCoreApplication app(argc, argv);
        setApplicationIdentity();
        const InstallationIdentity::Decision decision = InstallationIdentity::applyAtStartup();
        if (argumentPresent(argc, argv, "--installation-info")) {
            return printInstallationInfo(decision);
        }
        if (decision.outcome == InstallationIdentity::Outcome::Refused) {
            return reportInstallationRefusal(decision, false);
        }
        return upgradeDatabases();
    }

    if (databaseLocationRequested(argc, argv)) {
        QCoreApplication app(argc, argv);
        setApplicationIdentity();
        {
            const InstallationIdentity::Decision decision = InstallationIdentity::applyAtStartup();
            if (decision.outcome == InstallationIdentity::Outcome::Refused) {
                return reportInstallationRefusal(decision, false);
            }
        }
        LocalProfiles::selectActiveAtStartup();
        const DatabaseLocation location = DatabaseLocations::resolve(DatabaseLocations::current());
        const QByteArray json = QJsonDocument(QJsonObject::fromVariantMap(location.toMap())).toJson(QJsonDocument::Indented);
        fputs(json.constData(), stdout);
        return 0;
    }

    // Startup stages are timed on the Observatory clock. They are reported
    // only when something collects events from the start (the UI Lab);
    // time before main() is not measured.
    const qint64 mainNs = LiveEvents::nowNs();
    initializeWebEngine();

    GuardedApplication app(argc, argv);
    const bool uiLabBackground = UiLab::requested() && qEnvironmentVariableIsSet("ARCHIVIST_UI_LAB_BACKGROUND");
#if defined(Q_OS_MACOS)
    if (uiLabBackground) configureUiLabMacApplication();
#endif
    const qint64 appNs = LiveEvents::nowNs();

    setApplicationIdentity();

    // Which profile a Forge-managed installation may open, before anything
    // reads a profile, database or runtime folder (installation_identity.h).
    {
        const InstallationIdentity::Decision decision = InstallationIdentity::applyAtStartup();
        if (decision.outcome == InstallationIdentity::Outcome::Refused) {
            return reportInstallationRefusal(decision, true);
        }
        if (decision.outcome == InstallationIdentity::Outcome::Applied) {
            qInfo().noquote() << "[Installation]" << decision.channel << decision.installationId << "· profile" << decision.profileMode
                              << decision.profileDirectory;
        }
    }

    QQuickStyle::setStyle("Basic");
    // Dark native title bars and borders on Windows, in the app's colours.
    WindowsFrame::install();

    // The local profile this run opens: its database, settings, caches and
    // secrets (see Core/Domains/Identity/IDENTITY.md). Chosen once, here;
    // switching profiles restarts the app.
    {
        QString profileError;
        if (!LocalProfiles::selectActiveAtStartup(&profileError)) {
            qWarning().noquote() << "[Profile]" << profileError << "Opening the default profile.";
        }
        qInfo().noquote() << "[Profile] Local profile:" << AppProfile::localProfileId();
    }

    // A disposable test profile (ARCHIVIST_PROFILE_DIR) keeps settings,
    // the database and recovery files out of the person's own profile.
    if (!AppProfile::isolateSettings()) {
        qCritical().noquote() << "[Profile] Cannot create the test profile at" << AppProfile::directory();
        return 3;
    }

    // The Observatory UI Lab runs a scenario in this instance. It checks
    // the profile before the database is opened, and refuses otherwise.
    std::unique_ptr<UiLab> uiLab;
    if (UiLab::requested()) {
        uiLab = std::make_unique<UiLab>();
        QString error;
        if (!uiLab->load(CoreRuntime::defaultDatabasePath(), &error)) {
            qCritical().noquote() << "[UiLab] Refusing to run:" << error;
            return 3;
        }
        qInfo().noquote() << "[UiLab] Test profile:" << AppProfile::directory();
    }
    LiveEvents::span(QStringLiteral("startup"), QStringLiteral("qt-init"), mainNs, appNs);
    LiveEvents::span(QStringLiteral("startup"), QStringLiteral("profile"), appNs, LiveEvents::nowNs());

    // Finder launches get a bare PATH; the terminal and language servers
    // need the same tools the user has in their shell.
    LoginEnvironment::adoptLoginShellPath();

    CoreRuntime coreRuntime;

    const qint64 coreNs = LiveEvents::nowNs();
    const DatabaseLocation databaseLocation = DatabaseLocations::resolve(DatabaseLocations::current());
    if (!databaseLocation.notice.isEmpty()) {
        qWarning().noquote() << "[Core]" << databaseLocation.notice;
    }
    const bool coreStarted = coreRuntime.start(databaseLocation.path);
    // Opening the database and running its migrations.
    LiveEvents::span(QStringLiteral("startup"), QStringLiteral("core-runtime"), coreNs, LiveEvents::nowNs(), coreStarted ? 1 : 0,
                     {{QStringLiteral("schema"), coreRuntime.schemaVersion()}});
    if (coreStarted) {
        qInfo().noquote() << "[Core]" << coreRuntime.databasePath() << "(" + databaseLocation.source + ")"
                          << "· schema v" + QString::number(coreRuntime.schemaVersion());
    } else {
        qWarning().noquote() << "[Core] Native data layer unavailable:"
                             << coreRuntime.errorMessage();
    }

    // Chat runs, the model tool loop and AI edit review run in process on
    // their own thread, against the same database.
    // Tool families from domains AI doesn't include, before it starts.
    TaskTools::registerTaskTools();
    TaskWorktreeTools::registerTaskWorktreeTools();
    AgentDraftTool::registerAgentDraftTool();
    StudioTools::registerStudioTools();
    ExecutionTools::registerExecutionTools();
    SkillTools::registerSkillTools();
    ImprovementTools::registerImprovementTools();
    // Tools of MCP servers the person connected (mcp-servers.json), from the
    // tool lists cached at their last refresh: no server starts here.
    McpTools::registerMcpTools();
    LabTools::registerLabTools([](const QString &labRoot, const QString &runId, QString *error) {
        return LabStore::launchRunner(labRoot, runId, {}, error);
    });
    AIRuntime aiRuntime;

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("ai-runtime"));
        if (coreRuntime.ready() && !aiRuntime.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[AI] Native AI runtime unavailable.";
        }
    }

    // Delegated Agent tasks run on their own thread, independent of any Chat
    // or window. Starting settles tasks a previous process left running.
    TaskService taskService;

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("task-runner"));
        if (coreRuntime.ready() && !taskService.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[Tasks] Agent task runner unavailable.";
        }
    }
    // Quitting is a deliberate stop: running tasks get a short grace period,
    // then are checkpointed to continue the same attempt on the next start.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, [&taskService]() { taskService.stop(); });
    // Agent commands stop with the app (recorded as cancelled), never left running.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app, []() { CommandJobs::shutdown(3000); });

    // Semantic indexing of the Libraries that opted in, on its own thread.
    Retrieval::SemanticIndexService semanticIndex;

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("semantic-index"));
        if (coreRuntime.ready() && !semanticIndex.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[Embeddings] Semantic indexing unavailable; keyword search still works.";
        }
    }

    // The Living Wiki: reviewable, source-linked pages a person asks the
    // model to write, kept up by librarians in Libraries that opted in. Jobs
    // run on their own thread; no change reaches a page unapproved.
    Knowledge::KnowledgeService wiki;

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("wiki"));
        if (coreRuntime.ready() && !wiki.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[Wiki] Living Wiki unavailable.";
        }
    }

    // Automatic Library preparation: catalog, keyword index, then semantic
    // indexing and the initial librarian pass as the background policy
    // allows (PREPARATION.md). Its own thread; drives the two services above.
    Preparation::Hooks preparationHooks;
    preparationHooks.embeddingDestination = semanticIndex.destination();
    preparationHooks.embeddingModel = semanticIndex.model();
    preparationHooks.enableSemantic = [&semanticIndex](const QString &id, Preparation::Hooks::Authorizer authorized) {
        semanticIndex.enableAuthorized(id, std::move(authorized));
    };
    preparationHooks.syncSemantic = [&semanticIndex](const QString &id) { semanticIndex.sync(id); };
    preparationHooks.pauseSemantic = [&semanticIndex](const QString &id) { semanticIndex.pause(id); };
    preparationHooks.resumeSemantic = [&semanticIndex](const QString &id) { semanticIndex.resume(id); };
    preparationHooks.cancelSemantic = [&semanticIndex](const QString &id) { semanticIndex.cancel(id); };
    preparationHooks.disableSemantic = [&semanticIndex](const QString &id) { semanticIndex.disable(id); };
    preparationHooks.retrySemantic = [&semanticIndex](const QString &id) {
        semanticIndex.retrySkipped(id);
        semanticIndex.resume(id);
    };
    preparationHooks.semanticStatus = [&semanticIndex](const QString &id) { return semanticIndex.status(id); };
    preparationHooks.applySemanticSettings = [&semanticIndex]() { semanticIndex.applyBackgroundSettings(); };
    preparationHooks.wikiSourcesChanged = [&wiki](const QString &id) { wiki.noteLibraryChanged(id); };
    preparationHooks.wakeLibrarians = [&wiki]() { wiki.wake(); };
    preparationHooks.pauseLibrarians = [&wiki](const QString &id) { wiki.pauseLibrarians(id); };
    preparationHooks.resumeLibrarians = [&wiki](const QString &id) { wiki.resumeLibrarians(id); };
    preparationHooks.cancelLibrarianRun = [&wiki](const QString &runId) { wiki.cancelLibrarianRun(runId); };
    Preparation::PreparationService preparation(std::move(preparationHooks));
    QObject::connect(&semanticIndex, &Retrieval::SemanticIndexService::statusChanged, &preparation, [&semanticIndex, &preparation](const QString &id) {
        preparation.noteSemanticStatus(id, semanticIndex.status(id));
    });

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("preparation"));
        if (coreRuntime.ready() && !preparation.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[Preparation] Automatic preparation unavailable; scans still index when asked.";
        }
    }

    // OpenAI key (see SecretStore), local model server address and model lists for
    // the Agent editor.
    AISettings aiSettings;

    if (coreRuntime.ready()) {
        aiSettings.setDatabasePath(coreRuntime.databasePath());
        // Providers add and retire models, so the lists are fetched at
        // startup and kept current while Archivist runs.
        aiSettings.startAutomaticRefresh(30 * 60 * 1000);
    }

    // The Observatory's live flight recorder. It belongs to the app (not to
    // the Observatory panel) and is created before the IDE host that serves
    // its controls, so it outlives every request.
    LiveRecorder liveRecorder(Observatory::defaultRoot());

    // The IDE panel's web bundle, terminals and language servers.
    IdeServer ideServer;
    ideServer.setLiveHandler([&liveRecorder](const QString &operation, const QByteArray &body, const QString &caller) {
        return liveRecorder.handle(operation, body, caller);
    });

    {
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("ide-host"));
        if (coreRuntime.ready() && !ideServer.start(coreRuntime.databasePath())) {
            live.setOk(false);
            qWarning().noquote() << "[IDE] Native IDE host unavailable.";
        }
    }

    AgentStore agentStore;
    HatStore hatStore;
    hatStore.refresh();
    // What Archivist remembers from conversations, read when the Hat editor asks.
    MemoryInspectorStore memoryStore;
    MemoryManagerStore memoryManagerStore;
    ToolboxStore toolboxStore;
    // The Intelligence Lab reads its records (files) only when its view asks.
    LabStore labStore;
    QObject::connect(&aiRuntime, &AIRuntime::learningEvent, &hatStore, &HatStore::handleLearningEvent);
    // The Agent being edited, wherever it is edited: the Workbench editor,
    // the Studio inspector or the conversation beside it.
    AgentDraftStore agentDraftStore;
    if (coreRuntime.ready()) {
        agentDraftStore.start(coreRuntime.databasePath(), AppProfile::dataLocation());
    }
    AgentDrafts::Gateway::install([&agentDraftStore](const QVariantMap &request) {
        if (QThread::currentThread() == agentDraftStore.thread()) {
            return agentDraftStore.handleRequest(request);
        }
        QVariantMap reply;
        QMetaObject::invokeMethod(&agentDraftStore, [&] { reply = agentDraftStore.handleRequest(request); }, Qt::BlockingQueuedConnection);
        return reply;
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &agentDraftStore, [&agentDraftStore] {
        AgentDrafts::Gateway::install({});
        agentDraftStore.shutdown();
    });
    // The Agent and Swarm Studio: one draft that the canvas, the YAML, the
    // inspectors and Archivist's tools all edit, and the lab that tries it.
    StudioStore studioStore;
    QObject::connect(&agentDraftStore, &AgentDraftStore::agentSaved, &agentStore, [&agentStore, &studioStore] {
        agentStore.refresh();
        studioStore.refreshBoundAgents();
    });
    if (coreRuntime.ready()) {
        studioStore.start(coreRuntime.databasePath(), AppProfile::dataLocation());
    }
    // Conversational tools run on the AI thread; the draft lives here.
    Studio::Gateway::install([&studioStore](const QVariantMap &request) {
        if (QThread::currentThread() == studioStore.thread()) {
            return studioStore.handleRequest(request);
        }
        QVariantMap reply;
        QMetaObject::invokeMethod(&studioStore, [&] { reply = studioStore.handleRequest(request); }, Qt::BlockingQueuedConnection);
        return reply;
    });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &studioStore, [&studioStore] {
        Studio::Gateway::install({});
        studioStore.shutdown();
    });
    CollectionStore collectionStore;
    LibraryStore libraryStore;
    // Scans index files themselves only while Preparation isn't running.
    libraryStore.setBackgroundIndexing(preparation.ready());
    QObject::connect(&preparation, &Preparation::PreparationService::readyChanged, &libraryStore,
                     [&libraryStore, &preparation]() { libraryStore.setBackgroundIndexing(preparation.ready()); });
    MarkdownDocumentBridge markdownDocumentBridge;
    ChatStore chatStore;
    // Unsent composer text, one draft per conversation.
    ChatDraftStore chatDrafts;
    MessageBlockParser messageBlocks;
    ChatUi chatUi;
    RuntimeTraceStore runtimeTraceStore;
    WorkspaceStateStore workspaceState;
    // Code colors imported from VS Code, TextMate and Sublime themes.
    CodeThemeLibrary codeThemes;
    // Git worktrees of the selected Library's repository, for the selector at
    // the bottom of the side panel.
    WorktreeStore worktreeStore;
    // Shared document buffers and the docking workspace (Anchors and views).
    DocumentStore documentStore;
    WorkspaceStore dockingStore;
    // Home or the workspace, the rail, recent items and the Home draft.
    ShellStore shellStore;
    HomeStore homeStore;
    OnboardingStore onboardingStore;
    // Lessons, their progress and the controls they point at.
    TutorialStore tutorialStore;
    // What Archivist can do and the live state it reports, for lessons and AI.
    CapabilityStore capabilityStore;
    documentStore.setSaver([&libraryStore](const QString &libraryId, const QString &fileId, const QString &text, const QString &expectedModifiedAt) {
        libraryStore.saveDocumentContent(libraryId, fileId, text, expectedModifiedAt);
    });
    QObject::connect(&libraryStore, &LibraryStore::fileSaved, &documentStore, &DocumentStore::noteFileSaved);
    QObject::connect(&libraryStore, &LibraryStore::fileSaveFailed, &documentStore, &DocumentStore::noteFileSaveFailed);
    dockingStore.setDocumentStore(&documentStore);
    // Agent tools reach the workspace from the AI thread through this. An
    // agent's conversation is "in front" when it is the selected chat.
    WorkspaceAgentBridge workspaceAgents(&dockingStore);
    workspaceAgents.setForegroundCheck([&chatStore](const QString &chatId) {
        return !chatId.isEmpty() && chatStore.selectedChatId() == chatId;
    });
    // Unsaved editor text survives crashes: it is kept beside the database
    // and comes back, marked unsaved, on the next start.
    UnsavedRecovery unsavedRecovery(
        &documentStore,
        AppProfile::dataLocation() + QStringLiteral("/recovery/unsaved.json")
    );
    const int recoveredDocuments = unsavedRecovery.restore();
    if (recoveredDocuments > 0) {
        qInfo().noquote() << "[Documents] Recovered unsaved edits in" << recoveredDocuments << "file(s)";
    }
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &unsavedRecovery, &UnsavedRecovery::flush);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &chatDrafts, &ChatDraftStore::flush);
    // A deleted conversation takes its unsent draft with it.
    QObject::connect(&chatStore, &ChatStore::chatDeleted, &chatDrafts, &ChatDraftStore::clearDraft);
    QObject::connect(&chatStore, &ChatStore::chatDeleted, &dockingStore, &WorkspaceStore::forgetComposerConversation);
    InterfaceScale interfaceScale;

    // Sign-in and local profiles. Archivist works without an account; an
    // account is associated with a local profile only when the person says so.
    AccountStore accountStore(AuthBackend::create(), AppProfile::profilesRoot(), AppProfile::localProfileId());
    accountStore.setUrlOpener([](const QUrl &url) {
        QDesktopServices::openUrl(url);
    });
    // Another profile opens in a fresh process, so this one's data is never
    // loaded beside it. Quitting flushes unsaved edits and drafts as usual.
    accountStore.setRestartHandler([&app]() {
        if (QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1))) {
            app.quit();
        } else {
            qWarning().noquote() << "[Profile] Could not restart Archivist; the other profile opens on the next start.";
        }
    });
    accountStore.start();

    // The worktree selector follows the selected Library.
    QObject::connect(
        &libraryStore,
        &LibraryStore::selectedLibraryIdChanged,
        &worktreeStore,
        [&libraryStore, &worktreeStore]() {
            worktreeStore.setLibraryId(libraryStore.selectedLibraryId());
        }
    );
    QObject::connect(
        &libraryStore,
        &LibraryStore::gitStatusChanged,
        &worktreeStore,
        &WorktreeStore::noteSelectedWorkspaceChanged
    );
    QObject::connect(
        &aiRuntime,
        &AIRuntime::runEvent,
        &worktreeStore,
        &WorktreeStore::handleRunEvent
    );
    // Scans, saves, moves, renames and AI edits keep the file list, the
    // semantic index and the Living Wiki in step (see library_updates.h).
    LibraryUpdates libraryUpdates(libraryStore, chatStore, LibraryUpdates::targetsFor(wiki, semanticIndex, &preparation));
    libraryUpdates.watchKnowledge(wiki);
    // Idle mode needs to know when someone last used Archivist.
    app.installEventFilter(&wiki);
    QObject::connect(
        &worktreeStore,
        &WorktreeStore::worktreeOpened,
        &libraryStore,
        [&libraryStore, &collectionStore](const QVariantMap &library, bool) {
            libraryStore.includeLibrary(library);
            collectionStore.refreshScope();
        }
    );
    QObject::connect(
        &worktreeStore,
        &WorktreeStore::librariesChanged,
        &libraryStore,
        [&libraryStore, &collectionStore]() {
            libraryStore.refresh();
            collectionStore.refreshScope();
        }
    );
    worktreeStore.setLibraryId(libraryStore.selectedLibraryId());
    // QML names come from App/Services/qml_services.cpp (M1 9b).
    registerQmlType<DocumentPreviewService>();
    registerQmlService(&coreRuntime);
    registerQmlService(&ideServer);
    registerQmlService(&liveRecorder);
    registerQmlService(&aiSettings);
    registerQmlService(&semanticIndex);
    registerQmlService(&preparation);
    registerQmlService(&wiki);
    registerQmlService(&accountStore);
    registerQmlService(&agentStore);
    registerQmlService(&hatStore);
    registerQmlService(&memoryStore);
    registerQmlService(&memoryManagerStore);
    registerQmlService(&toolboxStore);
    registerQmlService(&labStore);
    registerQmlService(&agentDraftStore);
    registerQmlService(&studioStore);
    registerQmlService(&collectionStore);
    registerQmlService(&libraryStore);
    registerQmlService(&markdownDocumentBridge);
    registerQmlService(&chatStore);
    registerQmlService(&chatDrafts);
    registerQmlService(&messageBlocks);
    registerQmlType<ChatTextItem>();
    registerQmlService(&chatUi);
    registerQmlService(&runtimeTraceStore);
    registerQmlService(&workspaceState);
    registerQmlService(&codeThemes);
    registerQmlService(&worktreeStore);
    registerQmlService(&documentStore);
    registerQmlService(&interfaceScale);
    registerQmlService(&dockingStore);
    registerQmlService(&shellStore);
    registerQmlService(&homeStore);
    registerQmlService(&onboardingStore);
    registerQmlService(&tutorialStore);
    registerQmlService(&capabilityStore);

    const QString qmlSourceDir = qEnvironmentVariable("ARCHIVIST_QML_SOURCE_DIR");
    std::unique_ptr<SourceQmlInterceptor> sourceInterceptor;
    if (!qmlSourceDir.isEmpty()) {
        const QString rootFile = QDir(qmlSourceDir).absoluteFilePath(QStringLiteral("App.qml"));
        if (!QFileInfo(rootFile).isFile()) {
            qCritical().noquote() << "[Dev QML] App.qml does not exist at" << rootFile;
            return 2;
        }
        sourceInterceptor = std::make_unique<SourceQmlInterceptor>(qmlSourceDir);
    }

    QQmlApplicationEngine engine;
    if (sourceInterceptor)
        engine.addUrlInterceptor(sourceInterceptor.get());

    QVariantMap diagnostics;
    diagnostics.insert(
        "chatViewportTrace",
        qEnvironmentVariableIsSet("ARCHIVIST_CHAT_TRACE")
    );
    diagnostics.insert(
        "chatDisableHistoryPrefetch",
        qEnvironmentVariableIsSet("ARCHIVIST_CHAT_NO_HISTORY")
    );
    diagnostics.insert(
        "chatDisableViewportSave",
        qEnvironmentVariableIsSet("ARCHIVIST_CHAT_NO_VIEWPORT_SAVE")
    );
    diagnostics.insert(
        "chatPlainMessages",
        qEnvironmentVariableIsSet("ARCHIVIST_CHAT_PLAIN_MESSAGES")
    );
    diagnostics.insert("uiLab", uiLab != nullptr);
    diagnostics.insert("uiLabBackground", uiLabBackground);
    engine.rootContext()->setContextProperty("UiLab", uiLab.get());
    engine.rootContext()->setContextProperty(
        "ArchivistDiagnostics",
        diagnostics
    );

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection
    );

    // Marks when the root object exists inside qml-load, splitting compile
    // and create from what runs after it before loadFromModule returns.
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &app, [uiLabBackground, sourceInterceptorPtr = sourceInterceptor.get()](QObject *object, const QUrl &) {
        if (sourceInterceptorPtr)
            qInfo().noquote() << "[Dev QML] Redirected source URLs:" << sourceInterceptorPtr->redirectedCount();
        LiveEvents::marker(QStringLiteral("startup"), QStringLiteral("qml-root-created"), {}, object ? 1 : 0);
#if defined(Q_OS_MACOS)
        if (uiLabBackground) configureUiLabMacWindow(qobject_cast<QQuickWindow *>(object));
#else
        Q_UNUSED(uiLabBackground);
#endif
    });

    {
        // Compiling and creating the QML scene (the window and everything it
        // creates synchronously).
        LiveEvents::Scope live(QStringLiteral("startup"), QStringLiteral("qml-load"));
        if (sourceInterceptor)
            qInfo().noquote() << "[Dev QML] Intercepting module resource loads from" << qmlSourceDir;
        engine.loadFromModule("Archivist", "App");
    }
    LiveEvents::marker(QStringLiteral("startup"), QStringLiteral("enter-event-loop"));

    return app.exec();
}
