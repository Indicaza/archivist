#include "studio_lab.h"

#include "studio_document.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Orchestration/harness_runs.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Orchestration/task_model.h"
#include "Core/Domains/Orchestration/task_pricing.h"
#include "Core/core_error.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QNetworkAccessManager>
#include <QTimer>

#include <memory>

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const QString kHarness = QStringLiteral("harness");
const QString kMembers = QStringLiteral("members");
const QString kLimits = QStringLiteral("limits");
const QString kBudget = QStringLiteral("budgetMicros");
const int kObjectiveLimit = 18000;

Map harnessOf(const Map &document)
{
    return document.value(kHarness).toMap();
}

Map withHarness(Map document, const Map &harness)
{
    document.insert(kHarness, harness);
    return document;
}

// The snapshot in the lab is the version the member runs, so a pinned
// version id from the main profile means nothing here.
Map labSpec(Map spec)
{
    List members;
    for (const QVariant &item : spec.value(kMembers).toList()) {
        Map member = item.toMap();
        member.remove(QStringLiteral("agentVersion"));
        members.append(member);
    }
    spec.insert(kMembers, members);
    return spec;
}

qint64 durationMs(const QVariant &from, const QVariant &to)
{
    const QDateTime start = QDateTime::fromString(from.toString(), Qt::ISODateWithMs);
    const QDateTime end = QDateTime::fromString(to.toString(), Qt::ISODateWithMs);
    return start.isValid() && end.isValid() ? qMax<qint64>(0, start.msecsTo(end)) : 0;
}
}

namespace StudioLabPlan
{
QVariantMap soloDocument(const QVariantMap &document, const QString &memberId)
{
    Map harness = harnessOf(document);
    List members;
    for (const QVariant &item : harness.value(kMembers).toList()) {
        Map member = item.toMap();
        if (member.value(QStringLiteral("id")).toString() != memberId) {
            continue;
        }
        // Alone, there is nobody to delegate to.
        List permissions = member.value(QStringLiteral("permissions")).toList();
        permissions.removeAll(QVariant(QStringLiteral("tasks.delegate")));
        member.insert(QStringLiteral("permissions"), permissions);
        members.append(member);
    }
    harness.insert(kMembers, members);
    harness.insert(QStringLiteral("coordinator"), memberId);
    harness.insert(QStringLiteral("connections"), List{});
    Map limits = harness.value(kLimits).toMap();
    limits.insert(QStringLiteral("maxTasks"), 1);
    harness.insert(kLimits, limits);
    Map out = withHarness(document, harness);
    out.remove(QStringLiteral("sketch"));
    return out;
}

QVariantMap talkObjective(const QString &memberName, const QVariantList &history, const QString &message)
{
    const QString head = QStringLiteral(
        "You are in a direct, private conversation with the person who is designing you. Reply to their newest message as %1, "
        "in your own voice. Put your whole reply in the result's summary; it is shown to them as your message.").arg(memberName);
    const QString tail = QStringLiteral("\n\nNewest message from the person:\n%1").arg(message);
    QStringList turns;
    for (const QVariant &item : history) {
        const Map turn = item.toMap();
        const QString role = turn.value(QStringLiteral("role")).toString();
        if (role != QStringLiteral("user") && role != QStringLiteral("agent")) {
            continue;
        }
        if (turn.value(QStringLiteral("status")).toString() != QStringLiteral("completed")) {
            continue;
        }
        turns.append(QStringLiteral("%1: %2").arg(role == QStringLiteral("user") ? QStringLiteral("Person") : memberName, turn.value(QStringLiteral("text")).toString()));
    }
    auto body = [&] {
        return turns.isEmpty() ? QString() : QStringLiteral("\n\nThe conversation so far:\n%1").arg(turns.join(QStringLiteral("\n\n")));
    };
    while (!turns.isEmpty() && head.size() + body().size() + tail.size() > kObjectiveLimit) {
        turns.removeFirst();
    }
    return {
        {QStringLiteral("contract"), QStringLiteral("archivist.task.assignment")},
        {QStringLiteral("version"), 1},
        {QStringLiteral("title"), QStringLiteral("Reply to the person")},
        {QStringLiteral("objective"), (head + body() + tail).left(kObjectiveLimit + 1500)},
        {QStringLiteral("acceptanceCriteria"), List{QStringLiteral("The summary is a direct reply to the person's newest message")}},
    };
}

QVariantMap trialDocument(const QVariantMap &definition, const QString &agentId)
{
    const QString name = definition.value(QStringLiteral("name")).toString().trimmed();
    Map document = StudioDocument::blank(name.isEmpty() ? QStringLiteral("Agent trial") : name);
    const Map policy = definition.value(QStringLiteral("policy")).toMap();
    List permissions = policy.value(QStringLiteral("permissions")).toList();
    permissions.removeAll(QVariant(QStringLiteral("tasks.delegate")));
    Map member{
        {QStringLiteral("id"), QStringLiteral("agent")},
        {QStringLiteral("name"), name.isEmpty() ? QStringLiteral("Agent") : name.left(200)},
        {QStringLiteral("agentId"), agentId},
        {QStringLiteral("permissions"), permissions},
    };
    const qint64 budget = policy.value(QStringLiteral("taskBudgetMicros")).toLongLong();
    if (budget > 0) {
        member.insert(kBudget, budget);
    }
    Map harness = harnessOf(document);
    harness.insert(kMembers, List{member});
    harness.insert(QStringLiteral("coordinator"), QStringLiteral("agent"));
    harness.insert(QStringLiteral("connections"), List{});
    Map limits = harness.value(kLimits).toMap();
    limits.insert(QStringLiteral("maxTasks"), 1);
    harness.insert(kLimits, limits);
    return withHarness(document, harness);
}

QVariantMap testObjective(const QString &objective)
{
    QString title = objective.simplified().left(80);
    return {
        {QStringLiteral("contract"), QStringLiteral("archivist.task.assignment")},
        {QStringLiteral("version"), 1},
        {QStringLiteral("title"), title.isEmpty() ? QStringLiteral("Test run") : title},
        {QStringLiteral("objective"), objective.left(kObjectiveLimit)},
        {QStringLiteral("acceptanceCriteria"), List{QStringLiteral("The result does what the objective asks")}},
    };
}

QVariantMap withObjective(const QVariantMap &document, const QVariantMap &objective)
{
    Map harness = harnessOf(document);
    // The authored file may leave the contract header out; keep its shape.
    Map merged = objective;
    const Map authored = harness.value(QStringLiteral("objective")).toMap();
    if (!authored.contains(QStringLiteral("contract"))) {
        merged.remove(QStringLiteral("contract"));
        merged.remove(QStringLiteral("version"));
    }
    // The first task goes to the lead, and the runtime refuses a task above
    // its Agent's own per-task budget. So the objective asks for the smaller
    // of the two caps; everything handed on is paid out of it.
    const QString lead = harness.value(QStringLiteral("coordinator")).toString();
    qint64 cap = harness.value(kLimits).toMap().value(kBudget).toLongLong();
    for (const QVariant &item : harness.value(kMembers).toList()) {
        const Map member = item.toMap();
        const qint64 own = member.value(kBudget).toLongLong();
        if (member.value(QStringLiteral("id")).toString() == lead && own > 0) {
            cap = cap > 0 ? qMin(cap, own) : own;
        }
    }
    Map budget = merged.value(QStringLiteral("budget")).toMap();
    const qint64 asked = budget.value(QStringLiteral("limitMicros")).toLongLong();
    if (cap > 0 && (asked <= 0 || asked > cap)) {
        budget.insert(QStringLiteral("limitMicros"), cap);
        merged.insert(QStringLiteral("budget"), budget);
    }
    harness.insert(QStringLiteral("objective"), merged);
    return withHarness(document, harness);
}

QStringList boundAgents(const QVariantMap &document)
{
    QStringList ids;
    for (const QVariant &item : harnessOf(document).value(kMembers).toList()) {
        const QString id = item.toMap().value(QStringLiteral("agentId")).toString();
        if (!id.isEmpty() && !ids.contains(id)) {
            ids.append(id);
        }
    }
    return ids;
}

QVariantMap costProfile(const QVariantMap &document, const QVariantMap &snapshots)
{
    const Map harness = harnessOf(document);
    QStringList providers;
    Map models;
    bool paid = false;
    for (const QVariant &item : harness.value(kMembers).toList()) {
        const Map member = item.toMap();
        const QString bound = member.value(QStringLiteral("agentId")).toString();
        Map engine = member.value(QStringLiteral("engine")).toMap();
        if (!bound.isEmpty()) {
            // What the snapshot will run: its generation over the defaults
            // the insert fills in, so a partial one is never taken as free.
            engine = AgentDefaults::generation();
            const Map own = snapshots.value(bound).toMap().value(QStringLiteral("generation")).toMap();
            for (auto it = own.constBegin(); it != own.constEnd(); ++it) {
                engine.insert(it.key(), it.value());
            }
        }
        const QString provider = engine.value(QStringLiteral("provider")).toString();
        if (provider.isEmpty()) {
            continue;
        }
        models.insert(member.value(QStringLiteral("id")).toString(), QStringLiteral("%1/%2").arg(provider, engine.value(QStringLiteral("model")).toString()));
        if (!providers.contains(provider)) {
            providers.append(provider);
        }
        paid = paid || AIProvider::isPaid(provider);
    }
    return {
        {QStringLiteral("paid"), paid},
        {QStringLiteral("providers"), providers},
        {QStringLiteral("models"), models},
        {QStringLiteral("capMicros"), harness.value(kLimits).toMap().value(kBudget).toLongLong()},
    };
}

std::optional<QVariantMap> authorized(const QVariantMap &document, const Authorization &authorization, QVariantMap *refusal, const QVariantMap &snapshots)
{
    const auto refuse = [&](const QString &code, const QString &message) {
        if (refusal) {
            *refusal = Map{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
        }
        return std::nullopt;
    };
    for (const QString &agentId : boundAgents(document)) {
        if (!snapshots.contains(agentId)) {
            return refuse(QStringLiteral("HARNESS_BINDING"), QStringLiteral("A member is bound to a saved Agent that couldn't be found. Nothing was sent."));
        }
    }
    const Map profile = costProfile(document, snapshots);
    Map out = document;
    if (profile.value(QStringLiteral("paid")).toBool()) {
        if (!authorization.paid || authorization.maxSpendMicros <= 0) {
            return refuse(QStringLiteral("PAID_NOT_AUTHORIZED"),
                          QStringLiteral("This would send paid requests (%1). Nothing was sent. Allow it with a spending limit first.")
                              .arg(profile.value(QStringLiteral("models")).toMap().values().value(0).toString()));
        }
        // Lower every cap to the run's effective limit (the smaller of the
        // draft's own and what was allowed); never raise one.
        Map harness = harnessOf(document);
        Map limits = harness.value(kLimits).toMap();
        const qint64 cap = limits.value(kBudget).toLongLong();
        const qint64 allowed = cap > 0 ? qMin(cap, authorization.maxSpendMicros) : authorization.maxSpendMicros;
        limits.insert(kBudget, allowed);
        harness.insert(kLimits, limits);
        List members;
        for (const QVariant &item : harness.value(kMembers).toList()) {
            Map member = item.toMap();
            const qint64 own = member.value(kBudget).toLongLong();
            if (member.contains(kBudget) && own > allowed) {
                member.insert(kBudget, allowed);
            }
            // A saved Agent with no budget of its own (the default) runs
            // within what the person just allowed for this run.
            const QString agentId = member.value(QStringLiteral("agentId")).toString();
            const qint64 agentBudget = snapshots.value(agentId).toMap().value(QStringLiteral("policy")).toMap().value(QStringLiteral("taskBudgetMicros")).toLongLong();
            if (!agentId.isEmpty() && !member.contains(kBudget) && agentBudget <= 0) {
                member.insert(kBudget, allowed);
            }
            members.append(member);
        }
        harness.insert(kMembers, members);
        Map objective = harness.value(QStringLiteral("objective")).toMap();
        Map objectiveBudget = objective.value(QStringLiteral("budget")).toMap();
        if (objectiveBudget.value(QStringLiteral("limitMicros")).toLongLong() > allowed) {
            objectiveBudget.insert(QStringLiteral("limitMicros"), allowed);
            objective.insert(QStringLiteral("budget"), objectiveBudget);
            harness.insert(QStringLiteral("objective"), objective);
        }
        out = withHarness(document, harness);
    }
    const StudioDocument::Validation validation = StudioDocument::validate(out);
    if (!validation.executable) {
        QString why = QStringLiteral("This draft can't run yet.");
        for (const QVariant &item : validation.issues) {
            const Map issue = item.toMap();
            if (issue.value(QStringLiteral("severity")).toString() == QStringLiteral("error")) {
                why = QStringLiteral("This draft can't run yet: %1").arg(issue.value(QStringLiteral("message")).toString());
                break;
            }
        }
        return refuse(QStringLiteral("NOT_EXECUTABLE"), why);
    }
    return out;
}

QVariantMap summarize(const QVariantMap &report, qint64 latencyMs)
{
    List tasks;
    List tools;
    List errors;
    List artifacts;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    qint64 costMicros = 0;
    Map rootResult;
    const QString rootId = report.value(QStringLiteral("run")).toMap().value(QStringLiteral("rootTaskId")).toString();
    for (const QVariant &item : report.value(QStringLiteral("tasks")).toList()) {
        const Map task = item.toMap();
        const QString id = task.value(QStringLiteral("id")).toString();
        const QString member = task.value(QStringLiteral("memberId")).toString();
        const Map usage = task.value(QStringLiteral("usage")).toMap();
        const Map result = task.value(QStringLiteral("result")).toMap();
        const qint64 cost = task.value(QStringLiteral("budget")).toMap().value(QStringLiteral("chargedMicros")).toLongLong();
        inputTokens += usage.value(QStringLiteral("inputTokens")).toLongLong();
        outputTokens += usage.value(QStringLiteral("outputTokens")).toLongLong();
        costMicros += cost;
        if (id == rootId) {
            rootResult = result;
        }
        const QString status = task.value(QStringLiteral("status")).toString();
        tasks.append(Map{
            {QStringLiteral("id"), id},
            {QStringLiteral("memberId"), member},
            {QStringLiteral("title"), task.value(QStringLiteral("title"))},
            {QStringLiteral("status"), status},
            {QStringLiteral("reason"), task.value(QStringLiteral("statusReason")).toString()},
            {QStringLiteral("depth"), task.value(QStringLiteral("depth")).toInt()},
            {QStringLiteral("parentTaskId"), task.value(QStringLiteral("parentTaskId")).toString()},
            {QStringLiteral("inputTokens"), usage.value(QStringLiteral("inputTokens")).toLongLong()},
            {QStringLiteral("outputTokens"), usage.value(QStringLiteral("outputTokens")).toLongLong()},
            {QStringLiteral("costMicros"), cost},
            {QStringLiteral("durationMs"), durationMs(task.value(QStringLiteral("startedAt")), task.value(QStringLiteral("finishedAt")))},
            {QStringLiteral("summary"), result.value(QStringLiteral("summary")).toString()},
        });
        if (status != QStringLiteral("completed") && !task.value(QStringLiteral("statusReason")).toString().isEmpty()) {
            errors.append(Map{{QStringLiteral("memberId"), member}, {QStringLiteral("message"), task.value(QStringLiteral("statusReason"))}});
        }
        for (const QVariant &entry : task.value(QStringLiteral("executorRecords")).toList()) {
            const Map record = entry.toMap();
            tools.append(Map{
                {QStringLiteral("memberId"), member},
                {QStringLiteral("taskId"), id},
                {QStringLiteral("toolId"), record.value(QStringLiteral("toolId"))},
                {QStringLiteral("status"), record.value(QStringLiteral("status"))},
                {QStringLiteral("durationMs"), record.value(QStringLiteral("durationMs")).toDouble()},
                {QStringLiteral("errorCode"), record.value(QStringLiteral("errorCode")).toString()},
            });
        }
        for (const QVariant &entry : result.value(QStringLiteral("artifacts")).toList()) {
            Map artifact = entry.toMap();
            artifact.insert(QStringLiteral("memberId"), member);
            artifacts.append(artifact);
        }
    }
    return {
        {QStringLiteral("status"), report.value(QStringLiteral("status"))},
        {QStringLiteral("outcome"), Map{{QStringLiteral("summary"), rootResult.value(QStringLiteral("summary")).toString()}, {QStringLiteral("result"), rootResult}}},
        {QStringLiteral("usage"), Map{{QStringLiteral("inputTokens"), inputTokens}, {QStringLiteral("outputTokens"), outputTokens}, {QStringLiteral("costMicros"), costMicros}}},
        {QStringLiteral("latencyMs"), latencyMs},
        {QStringLiteral("tasks"), tasks},
        {QStringLiteral("tools"), tools},
        {QStringLiteral("errors"), errors},
        {QStringLiteral("artifacts"), artifacts},
    };
}
}

// One run: its own profile folder, database, network and task runner. Lives
// on the lab thread.
class StudioLabSession final : public QObject
{
    Q_OBJECT

public:
    StudioLabSession(StudioLab::Request request, QString labRoot, QString mainDatabasePath, StudioLab::ModelFactory models, QObject *parent)
        : QObject(parent)
        , m_request(std::move(request))
        , m_labRoot(std::move(labRoot))
        , m_mainDatabasePath(std::move(mainDatabasePath))
        , m_models(std::move(models))
    {
    }

    ~StudioLabSession() override
    {
        tearDown();
    }

    void begin()
    {
        m_clock.start();
        Map refusal;
        const auto document = StudioLabPlan::authorized(m_request.document, m_request.authorization, &refusal, m_request.snapshots);
        if (!document) {
            end(QStringLiteral("refused"), {}, refusal.value(QStringLiteral("code")).toString(), refusal.value(QStringLiteral("message")).toString());
            return;
        }
        const Map spec = StudioDocument::validate(*document).spec;
        QString profileError;
        const auto profile = HarnessProfile::prepare(QDir(m_labRoot).filePath(m_request.runId), &profileError);
        if (!profile) {
            end(QStringLiteral("failed"), {}, QStringLiteral("LAB_UNAVAILABLE"), profileError);
            return;
        }
        m_profile = *profile;
        try {
            const QDir folder(m_profile);
            folder.mkpath(QStringLiteral("personalities"));
            const QHash<QString, QString> files = StudioDocument::personalityFiles(*document);
            for (auto file = files.constBegin(); file != files.constEnd(); ++file) {
                QFile out(folder.filePath(QStringLiteral("personalities/%1.md").arg(file.key())));
                if (!out.open(QIODevice::WriteOnly) || out.write(file.value().toUtf8()) < 0) {
                    throw CoreError(QStringLiteral("Couldn't write the lab's personality files."), {{QStringLiteral("code"), QStringLiteral("LAB_UNAVAILABLE")}});
                }
            }
            const QString databasePath = folder.filePath(QStringLiteral("archivist.db"));
            const QString cachePath = ModelCatalogCache::cachePathForDatabase(databasePath);
            QStringList providers;
            List engines;
            for (const QVariant &item : spec.value(kMembers).toList()) {
                engines.append(item.toMap().value(QStringLiteral("engine")));
            }
            for (const QVariant &snapshot : m_request.snapshots) {
                engines.append(snapshot.toMap().value(QStringLiteral("generation")));
            }
            for (const QVariant &item : engines) {
                const Map engine = item.toMap();
                const QString provider = engine.value(QStringLiteral("provider")).toString();
                if (provider.isEmpty()) {
                    continue;
                }
                if (!providers.contains(provider)) {
                    providers.append(provider);
                }
                m_discovered[provider].append(Map{{QStringLiteral("modelId"), engine.value(QStringLiteral("model"))}, {QStringLiteral("createdAt"), 0}, {QStringLiteral("ownedBy"), provider}});
            }
            for (auto found = m_discovered.constBegin(); found != m_discovered.constEnd(); ++found) {
                ModelCatalogCache::applyDiscovery(cachePath, found.key(), found.value());
            }
            m_database = std::make_unique<CoreDatabase>();
            m_database->open(databasePath);
            m_database->runMigrations();
            m_database->transaction([&] {
                for (auto snapshot = m_request.snapshots.constBegin(); snapshot != m_request.snapshots.constEnd(); ++snapshot) {
                    AgentRepository::insertSnapshot(*m_database, snapshot.key(), snapshot.value().toMap(), cachePath);
                }
                return 0;
            });
            HarnessRuns::LaunchOptions options;
            options.personalityDirectory = folder.filePath(QStringLiteral("personalities"));
            options.modelCachePath = cachePath;
            // One Library per scope, so a scope's members find only that
            // scope's fixtures, never another's.
            const Map scopes = spec.value(QStringLiteral("libraries")).toMap();
            int index = 0;
            for (auto scope = scopes.constBegin(); scope != scopes.constEnd(); ++scope, ++index) {
                const QString root = folder.filePath(QStringLiteral("libraries/%1").arg(index));
                folder.mkpath(QStringLiteral("libraries/%1").arg(index));
                for (const QVariant &item : m_request.fixtures.value(scope.key()).toList()) {
                    const Map fixture = item.toMap();
                    const QString name = QFileInfo(fixture.value(QStringLiteral("name")).toString()).fileName();
                    if (name.isEmpty() || name.startsWith(QLatin1Char('.'))) {
                        continue;
                    }
                    QFile out(QDir(root).filePath(name));
                    if (!out.open(QIODevice::WriteOnly) || out.write(fixture.value(QStringLiteral("text")).toString().toUtf8()) < 0) {
                        throw CoreError(QStringLiteral("Couldn't write the lab's Library files."), {{QStringLiteral("code"), QStringLiteral("LAB_UNAVAILABLE")}});
                    }
                }
                const QString libraryId = LibraryRepository::createLibrary(*m_database, {{QStringLiteral("rootPath"), root}})
                                              .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
                LibraryFiles::scan(*m_database, libraryId);
                options.bindings.insert(scope.key(), libraryId);
            }
            const Map launched = HarnessRuns::launch(*m_database, labSpec(spec), options);
            m_harnessRunId = launched.value(QStringLiteral("run")).toMap().value(QStringLiteral("id")).toString();
            m_rootId = launched.value(QStringLiteral("rootTask")).toMap().value(QStringLiteral("id")).toString();

            m_network = std::make_unique<QNetworkAccessManager>();
            TaskRunner::Policy policy;
            policy.pollMs = 150;
            policy.harnessRunId = m_harnessRunId;
            policy.allowedProviders = providers;
            QNetworkAccessManager *network = m_network.get();
            const QString mainPath = m_mainDatabasePath;
            const StudioLab::ModelFactory custom = m_models;
            m_runner = std::make_unique<TaskRunner>(
                *m_database,
                [network, mainPath, custom]() -> std::unique_ptr<TaskModel> {
                    if (custom) {
                        return custom(network);
                    }
                    return std::make_unique<ProviderTaskModel>(network, mainPath);
                },
                cachePath,
                policy
            );
        } catch (const CoreError &error) {
            end(QStringLiteral("failed"), {}, error.details().value(QStringLiteral("code")).toString(), error.message());
            return;
        } catch (const std::exception &error) {
            end(QStringLiteral("failed"), {}, QStringLiteral("LAB_UNAVAILABLE"), QString::fromUtf8(error.what()));
            return;
        }

        // Queued: ending the run destroys the runner, which must not happen
        // inside the runner's own signal.
        connect(m_runner.get(), &TaskRunner::taskChanged, this, &StudioLabSession::onTaskChanged, Qt::QueuedConnection);
        connect(&m_held, &QTimer::timeout, this, &StudioLabSession::checkHeld);
        m_held.start(700);
        m_timeout.setSingleShot(true);
        connect(&m_timeout, &QTimer::timeout, this, [this] {
            settle(QStringLiteral("failed"), QStringLiteral("TIMED_OUT"), QStringLiteral("The run took longer than %1 seconds and was stopped.").arg(m_request.timeoutSeconds));
        });
        m_timeout.start(qMax(5, m_request.timeoutSeconds) * 1000);
        m_runner->recover();
        m_runner->start();
    }

    void cancel()
    {
        if (!m_ended) {
            settle(QStringLiteral("cancelled"), QStringLiteral("CANCELLED"), QStringLiteral("Stopped before it finished."));
        }
    }

    [[nodiscard]] bool ended() const { return m_ended; }

signals:
    void progress(const QString &runId, const QVariantMap &event);
    void finished(const QString &runId, const QString &status, const QVariantMap &result, const QString &errorCode, const QString &errorMessage);

private:
    void onTaskChanged(const QString &taskId)
    {
        if (m_ended || !m_database) {
            return;
        }
        const auto task = AgentTasks::taskById(*m_database, taskId);
        if (task) {
            emit progress(m_request.runId, Map{
                {QStringLiteral("taskId"), taskId},
                {QStringLiteral("memberId"), task->value(QStringLiteral("memberId"))},
                {QStringLiteral("title"), task->value(QStringLiteral("title"))},
                {QStringLiteral("status"), task->value(QStringLiteral("status"))},
                {QStringLiteral("parentTaskId"), task->value(QStringLiteral("parentTaskId"))},
            });
        }
        const auto root = AgentTasks::taskById(*m_database, m_rootId);
        if (!root) {
            return;
        }
        const QString status = root->value(QStringLiteral("status")).toString();
        if (TaskLifecycle::isTerminal(status)) {
            const bool ok = status == QStringLiteral("completed");
            settle(ok ? QStringLiteral("completed") : QStringLiteral("failed"), ok ? QString() : QStringLiteral("RUN_FAILED"),
                   ok ? QString() : root->value(QStringLiteral("statusReason")).toString());
        }
    }

    // A task held for a person (its budget ran out, a question) can't be
    // answered in a lab: stop once nothing else can move.
    void checkHeld()
    {
        if (m_ended || !m_database) {
            return;
        }
        const auto count = [&](const QString &statuses) {
            return m_database->prepare(QStringLiteral("SELECT COUNT(*) FROM agent_tasks WHERE harness_run_id = ? AND status IN (%1)").arg(statuses))
                .bind(1, m_harnessRunId).scalar().toInt();
        };
        m_stuck = count(QStringLiteral("'waiting_input'")) > 0 && count(QStringLiteral("'queued', 'running'")) == 0 ? m_stuck + 1 : 0;
        if (m_stuck < 3) {
            return;
        }
        QStringList reasons;
        for (const QVariantMap &row : m_database->prepare(QStringLiteral("SELECT member_id, status_reason FROM agent_tasks WHERE harness_run_id = ? AND status = 'waiting_input'")).bind(1, m_harnessRunId).all()) {
            reasons.append(QStringLiteral("%1 stopped to wait for a person (%2)").arg(row.value(QStringLiteral("member_id")).toString(), row.value(QStringLiteral("status_reason")).toString()));
        }
        settle(QStringLiteral("failed"), QStringLiteral("HELD"), reasons.join(QStringLiteral("; ")));
    }

    // Stops the runner, reads the report, and ends.
    void settle(const QString &status, const QString &code, const QString &message)
    {
        if (m_ended) {
            return;
        }
        Map result;
        try {
            if (m_runner) {
                m_runner->shutdown(status == QStringLiteral("completed") ? TaskRunner::Shutdown::Checkpoint : TaskRunner::Shutdown::Immediate);
            }
            if (m_database && !m_harnessRunId.isEmpty()) {
                result = StudioLabPlan::summarize(HarnessRuns::report(*m_database, m_harnessRunId), m_clock.elapsed());
            }
        } catch (const std::exception &) {
            // The summary is best effort; the status still stands.
        }
        QString text = message;
        if (status == QStringLiteral("failed") && text.isEmpty()) {
            const List errors = result.value(QStringLiteral("errors")).toList();
            text = errors.isEmpty() ? QStringLiteral("The run failed.") : errors.first().toMap().value(QStringLiteral("message")).toString();
        }
        end(status, result, code, text);
    }

    void end(const QString &status, const QVariantMap &result, const QString &code, const QString &message)
    {
        if (m_ended) {
            return;
        }
        m_ended = true;
        tearDown();
        emit finished(m_request.runId, status, result, code, message);
    }

    void tearDown()
    {
        m_held.stop();
        m_timeout.stop();
        m_runner.reset();
        m_network.reset();
        if (m_database) {
            m_database->close();
            m_database.reset();
        }
        // Only a folder this lab marked as disposable is ever removed.
        if (!m_profile.isEmpty() && HarnessProfile::isDisposable(m_profile)) {
            QDir(m_profile).removeRecursively();
        }
        m_profile.clear();
    }

    StudioLab::Request m_request;
    QString m_labRoot;
    QString m_mainDatabasePath;
    StudioLab::ModelFactory m_models;
    QString m_profile;
    QString m_harnessRunId;
    QString m_rootId;
    QHash<QString, QVariantList> m_discovered;
    std::unique_ptr<CoreDatabase> m_database;
    std::unique_ptr<QNetworkAccessManager> m_network;
    std::unique_ptr<TaskRunner> m_runner;
    QTimer m_held;
    QTimer m_timeout;
    QElapsedTimer m_clock;
    int m_stuck = 0;
    bool m_ended = false;
};

class StudioLabWorker final : public QObject
{
    Q_OBJECT

public:
    QString labRoot;
    QString mainDatabasePath;
    StudioLab::ModelFactory models;

    void start(const StudioLab::Request &request)
    {
        auto *session = new StudioLabSession(request, labRoot, mainDatabasePath, models, this);
        m_sessions.insert(request.runId, session);
        connect(session, &StudioLabSession::progress, this, &StudioLabWorker::progress);
        connect(session, &StudioLabSession::finished, this, [this, session](const QString &runId, const QString &status, const QVariantMap &result, const QString &code, const QString &message) {
            m_sessions.remove(runId);
            session->deleteLater();
            emit finished(runId, status, result, code, message);
        });
        session->begin();
    }

    void cancel(const QString &runId)
    {
        if (StudioLabSession *session = m_sessions.value(runId)) {
            session->cancel();
        }
    }

    void cancelAll()
    {
        const QList<StudioLabSession *> sessions = m_sessions.values();
        for (StudioLabSession *session : sessions) {
            session->cancel();
        }
    }

signals:
    void progress(const QString &runId, const QVariantMap &event);
    void finished(const QString &runId, const QString &status, const QVariantMap &result, const QString &errorCode, const QString &errorMessage);

private:
    QHash<QString, StudioLabSession *> m_sessions;
};

StudioLab::StudioLab(QObject *parent)
    : QObject(parent)
{
    auto *worker = new StudioLabWorker;
    worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &StudioLabWorker::progress, this, &StudioLab::progress);
    connect(worker, &StudioLabWorker::finished, this, &StudioLab::finished);
    m_worker = worker;
    m_thread.setObjectName(QStringLiteral("ArchivistStudioLab"));
    m_thread.start(QThread::LowPriority);
}

StudioLab::~StudioLab()
{
    shutdown();
}

void StudioLab::configure(const QString &labRoot, const QString &mainDatabasePath)
{
    StudioLabWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker, labRoot, mainDatabasePath] {
        worker->labRoot = labRoot;
        worker->mainDatabasePath = mainDatabasePath;
    }, Qt::BlockingQueuedConnection);
}

void StudioLab::setModelFactory(ModelFactory factory)
{
    StudioLabWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker, factory] { worker->models = factory; }, Qt::BlockingQueuedConnection);
}

void StudioLab::start(const Request &request)
{
    StudioLabWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker, request] { worker->start(request); }, Qt::QueuedConnection);
}

void StudioLab::cancel(const QString &runId)
{
    StudioLabWorker *worker = m_worker;
    QMetaObject::invokeMethod(worker, [worker, runId] { worker->cancel(runId); }, Qt::QueuedConnection);
}

void StudioLab::shutdown()
{
    if (!m_thread.isRunning()) {
        return;
    }
    StudioLabWorker *worker = m_worker;
    if (worker) {
        QMetaObject::invokeMethod(worker, [worker] { worker->cancelAll(); }, Qt::BlockingQueuedConnection);
    }
    m_thread.quit();
    m_thread.wait();
}

#include "studio_lab.moc"
