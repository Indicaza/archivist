#include "toolbox_store.h"

#include "Core/Domains/AI/ai_tools.h"
#include "Core/Domains/AI/ai_tools_definition.h"
#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Improvement/improvement_store.h"
#include "Core/Domains/Improvement/quartermaster.h"
#include "Core/Domains/Improvement/toolsmith.h"
#include "Core/Domains/Lab/lab_records.h"
#include "Core/Domains/Lab/lab_tools.h"
#include "Core/Domains/Mcp/mcp_tools.h"
#include "Core/Domains/Skills/skill_registry.h"
#include "Core/core_error.h"
#include "Core/core_runtime.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QPointer>
#include <QUrl>
#include <thread>
#include <algorithm>

namespace
{
const QString unavailable = QStringLiteral("Archivist's database isn't ready.");

// Open first, then the person's attention order: problems before warnings.
int findingRank(const QVariantMap &finding)
{
    const QString status = finding.value(QStringLiteral("status")).toString();
    const QString severity = finding.value(QStringLiteral("severity")).toString();
    const int open = status == QStringLiteral("open") ? 0 : status == QStringLiteral("requested") ? 1 : 2;
    const int weight = severity == QStringLiteral("problem") ? 0 : severity == QStringLiteral("warning") ? 1 : 2;
    return open * 3 + weight;
}

int requestRank(const QVariantMap &request)
{
    static const QStringList order{QStringLiteral("evaluated"), QStringLiteral("open"), QStringLiteral("candidate"), QStringLiteral("approved"),
                                   QStringLiteral("promoted"), QStringLiteral("declined"), QStringLiteral("withdrawn")};
    const qsizetype index = order.indexOf(request.value(QStringLiteral("status")).toString());
    return index < 0 ? static_cast<int>(order.size()) : static_cast<int>(index);
}

// What a finding asks for, as a request kind.
QString requestKindFor(const QString &findingKind)
{
    if (findingKind == QStringLiteral("skill-activation") || findingKind == QStringLiteral("skill-outcome")) {
        return QStringLiteral("improve-skill");
    }
    if (findingKind == QStringLiteral("repeated-sequence")) {
        return QStringLiteral("new-skill");
    }
    if (findingKind == QStringLiteral("missing-capability")) {
        return QStringLiteral("new-tool");
    }
    return QStringLiteral("improve-tool");
}
}

ToolboxStore::ToolboxStore(QObject *parent)
    : QObject(parent)
{
    // Evaluations finish in the Lab runner's own process; their records are
    // files, read here like the Lab panel reads them.
    m_sync.setInterval(30000);
    connect(&m_sync, &QTimer::timeout, this, &ToolboxStore::sync);
    m_sync.start();
}

void ToolboxStore::sync()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || m_syncing) {
        return;
    }
    m_syncing = true;
    const QString root = LabTools::labRoot();
    core->write([root](CoreDatabase &database) { return QVariant(Toolsmith::reconcile(database, root)); }, this,
                [this](const CoreResult &result) {
                    m_syncing = false;
                    if (result.ok && !result.value.toStringList().isEmpty()) {
                        reload();
                    }
                }, "capability-evaluation-sync");
}

void ToolboxStore::evaluate(const QString &requestId)
{
    const QString root = LabTools::labRoot();
    mutate([requestId, root](CoreDatabase &database) { return QVariant(Toolsmith::startEvaluation(database, root, requestId)); }, "capability-evaluation-start",
           [this, root](const QVariant &runId) {
               const LabTools::Launcher launch = LabTools::launcher();
               QString error;
               if (!launch) {
                   setError(QStringLiteral("This build can't start Lab runs."));
               } else if (!launch(root, runId.toString(), &error)) {
                   setError(error);
               }
               m_sync.setInterval(3000);
               sync();
           });
}

void ToolboxStore::reload()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    // The first look after a start (or a restart mid-evaluation) catches up
    // with runs that finished meanwhile.
    if (!m_synced) {
        m_synced = true;
        sync();
    }
    try {
        CoreDatabase &database = core->reader();

        // Use over the last 30 days, per tool: chats and delegated tasks.
        const QString since = QDateTime::currentDateTimeUtc().addDays(-30).toString(Qt::ISODateWithMs);
        QHash<QString, QVariantMap> use;
        QHash<QString, QList<qint64>> durations;
        for (const QVariantMap &row : database
                                          .prepare(QStringLiteral("SELECT tool_id, status, duration_ms, requested_at FROM ai_tool_executions WHERE requested_at >= ?1 "
                                                                  "UNION ALL SELECT tool_id, status, duration_ms, started_at FROM agent_task_tool_calls WHERE started_at >= ?1"))
                                          .bind(1, since)
                                          .all()) {
            const QString id = row.value(QStringLiteral("tool_id")).toString();
            QVariantMap &entry = use[id];
            entry.insert(QStringLiteral("calls"), entry.value(QStringLiteral("calls")).toInt() + 1);
            const QString status = row.value(QStringLiteral("status")).toString();
            if (status == QStringLiteral("failed") || status == QStringLiteral("refused")) {
                entry.insert(QStringLiteral("failed"), entry.value(QStringLiteral("failed")).toInt() + 1);
            }
            const QString at = row.value(QStringLiteral("requested_at")).toString();
            if (at > entry.value(QStringLiteral("lastUsedAt")).toString()) {
                entry.insert(QStringLiteral("lastUsedAt"), at);
            }
            if (!row.value(QStringLiteral("duration_ms")).isNull()) {
                durations[id].append(row.value(QStringLiteral("duration_ms")).toLongLong());
            }
        }

        // Permissions by the titles the agent editor shows.
        QHash<QString, QString> permissionTitles;
        for (const QVariant &value : AgentPolicy::permissionCatalog()) {
            permissionTitles.insert(value.toMap().value(QStringLiteral("id")).toString(), value.toMap().value(QStringLiteral("title")).toString());
        }

        QVariantList tools;
        for (const AITools::Definition &tool : AITools::definitions()) {
            const QString permission = AITools::requiredAgentPermission(tool.id).value_or(QString());
            const QVariantMap used = use.value(tool.id);
            QList<qint64> times = durations.value(tool.id);
            QVariant p95;
            if (!times.isEmpty()) {
                std::sort(times.begin(), times.end());
                p95 = times.at(std::min<qsizetype>(times.size() - 1, (times.size() * 95 + 99) / 100 - 1));
            }
            tools.append(QVariantMap{
                {QStringLiteral("id"), tool.id},
                {QStringLiteral("name"), tool.name},
                {QStringLiteral("family"), tool.traits.family},
                {QStringLiteral("description"), tool.description},
                {QStringLiteral("permission"), permission},
                {QStringLiteral("permissionTitle"), permissionTitles.value(permission, permission)},
                {QStringLiteral("risk"), tool.permission},
                {QStringLiteral("latency"), tool.traits.latency},
                {QStringLiteral("sideEffects"), tool.traits.sideEffects},
                {QStringLiteral("core"), tool.traits.core},
                {QStringLiteral("calls"), used.value(QStringLiteral("calls"), 0)},
                {QStringLiteral("failed"), used.value(QStringLiteral("failed"), 0)},
                {QStringLiteral("p95Ms"), p95},
                {QStringLiteral("lastUsedAt"), used.value(QStringLiteral("lastUsedAt"))},
            });
        }
        std::sort(tools.begin(), tools.end(), [](const QVariant &a, const QVariant &b) {
            const QVariantMap left = a.toMap();
            const QVariantMap right = b.toMap();
            const QString leftFamily = left.value(QStringLiteral("family")).toString();
            const QString rightFamily = right.value(QStringLiteral("family")).toString();
            return leftFamily != rightFamily ? leftFamily < rightFamily : left.value(QStringLiteral("id")).toString() < right.value(QStringLiteral("id")).toString();
        });
        m_tools = tools;

        QVariantList skills;
        for (const SkillPackage::Package &package : SkillRegistry::discover({})) {
            skills.append(QVariantMap{
                {QStringLiteral("name"), package.name},
                {QStringLiteral("description"), package.description},
                {QStringLiteral("source"), package.source},
                {QStringLiteral("trusted"), package.trusted()},
                {QStringLiteral("version"), package.version()},
                {QStringLiteral("valid"), package.valid()},
                {QStringLiteral("problems"), package.problems},
            });
        }
        m_skills = skills;

        QVariantList findings = ImprovementStore::findings(database);
        std::stable_sort(findings.begin(), findings.end(), [](const QVariant &a, const QVariant &b) { return findingRank(a.toMap()) < findingRank(b.toMap()); });
        m_findings = findings;
        QVariantList requests = ImprovementStore::requests(database);
        // An improvement of a built-in skill is exported for a pull request,
        // so its promotion asks for a folder.
        QSet<QString> builtIn;
        for (const QVariant &value : std::as_const(m_skills)) {
            if (value.toMap().value(QStringLiteral("source")).toString() == SkillPackage::builtIn) {
                builtIn.insert(value.toMap().value(QStringLiteral("name")).toString());
            }
        }
        const QString labRoot = LabTools::labRoot();
        bool evaluating = false;
        for (QVariant &value : requests) {
            QVariantMap request = value.toMap();
            request.insert(QStringLiteral("needsExport"),
                           builtIn.contains(request.value(QStringLiteral("candidate")).toMap().value(QStringLiteral("replaces")).toString()));
            const QString status = request.value(QStringLiteral("status")).toString();
            if (status == QStringLiteral("candidate") || status == QStringLiteral("evaluated")) {
                request.insert(QStringLiteral("eligibility"), Toolsmith::eligibility(database, labRoot, request.value(QStringLiteral("id")).toString()).toMap());
            }
            evaluating = evaluating || Lab::Records::isActive(request.value(QStringLiteral("evaluation")).toMap().value(QStringLiteral("state")).toString());
            value = request;
        }
        // Check the Lab's records often while an evaluation runs.
        m_sync.setInterval(evaluating ? 3000 : 30000);
        std::stable_sort(requests.begin(), requests.end(), [](const QVariant &a, const QVariant &b) { return requestRank(a.toMap()) < requestRank(b.toMap()); });
        m_requests = requests;

        int openFindings = 0;
        for (const QVariant &value : std::as_const(m_findings)) {
            openFindings += value.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("open") ? 1 : 0;
        }
        int waiting = 0;
        for (const QVariant &value : std::as_const(m_requests)) {
            const QString status = value.toMap().value(QStringLiteral("status")).toString();
            waiting += status == QStringLiteral("open") || status == QStringLiteral("evaluated") ? 1 : 0;
        }
        // Connected MCP servers, from the person's file.
        QStringList problems;
        QVariantList servers;
        for (const McpTools::ServerConfig &config : McpTools::load(McpTools::configPath(), &problems)) {
            QStringList offered;
            QStringList withheld;
            for (const QJsonValue &tool : config.tools) {
                (McpTools::offered(tool.toObject(), config.allowTools) ? offered : withheld).append(tool.toObject().value(QStringLiteral("name")).toString());
            }
            servers.append(QVariantMap{
                {QStringLiteral("id"), config.server.id},
                {QStringLiteral("command"), config.server.command.join(QLatin1Char(' '))},
                {QStringLiteral("enabled"), config.enabled},
                {QStringLiteral("tools"), config.tools.size()},
                {QStringLiteral("offered"), offered},
                {QStringLiteral("withheld"), withheld},
                {QStringLiteral("refreshedAt"), config.refreshedAt},
                {QStringLiteral("protocolVersion"), config.protocolVersion},
                {QStringLiteral("lastError"), config.lastError},
            });
        }
        m_servers = servers;
        m_serverProblems = problems;

        m_counts = {{QStringLiteral("tools"), m_tools.size()},
                    {QStringLiteral("skills"), m_skills.size()},
                    {QStringLiteral("findings"), openFindings},
                    {QStringLiteral("requests"), waiting}};
    } catch (const std::exception &error) {
        setError(QString::fromUtf8(error.what()));
    }
    emit changed();
}

void ToolboxStore::review()
{
    mutate([](CoreDatabase &database) { return QVariant(Quartermaster::review(database)); }, "quartermaster-review", [this](const QVariant &value) {
        QStringList insufficient;
        for (const QVariant &item : value.toMap().value(QStringLiteral("insufficient")).toList()) {
            const QVariantMap entry = item.toMap();
            QString rule = entry.value(QStringLiteral("rule")).toString();
            if (!rule.isEmpty()) {
                rule[0] = rule.at(0).toUpper();
            }
            insufficient.append(QStringLiteral("%1: %2").arg(rule, entry.value(QStringLiteral("reason")).toString()));
        }
        m_insufficient = insufficient;
        m_reviewedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    });
}

void ToolboxStore::dismissFinding(const QString &findingId)
{
    mutate([findingId](CoreDatabase &database) { return QVariant(ImprovementStore::setFindingStatus(database, findingId, QStringLiteral("dismissed"))); },
           "capability-finding-dismiss");
}

void ToolboxStore::requestFromFinding(const QString &findingId)
{
    mutate([findingId](CoreDatabase &database) {
        const auto finding = ImprovementStore::finding(database, findingId);
        if (!finding) {
            throw CoreError(QStringLiteral("That finding no longer exists."));
        }
        const QString kind = finding->value(QStringLiteral("kind")).toString();
        return QVariant(ImprovementStore::fileRequest(database, {
            {QStringLiteral("kind"), requestKindFor(kind)},
            {QStringLiteral("subject"), finding->value(QStringLiteral("subject"))},
            {QStringLiteral("title"), finding->value(QStringLiteral("title"))},
            {QStringLiteral("outcome"), QStringLiteral("The Quartermaster no longer reports: %1").arg(finding->value(QStringLiteral("title")).toString())},
            {QStringLiteral("limitation"), finding->value(QStringLiteral("detail"))},
            {QStringLiteral("requestedBy"), QStringLiteral("person")},
            {QStringLiteral("findingId"), findingId},
            {QStringLiteral("evidence"), QVariantList{finding->value(QStringLiteral("evidence"))}},
        }));
    }, "capability-request-file");
}

void ToolboxStore::decide(const QString &requestId, const QString &decision)
{
    mutate([requestId, decision](CoreDatabase &database) { return QVariant(ImprovementStore::decide(database, requestId, decision)); }, "capability-request-decide");
}

void ToolboxStore::promote(const QString &requestId, const QString &exportFolder, bool acceptLimits, const QString &note)
{
    const QUrl url(exportFolder);
    const QString folder = url.isLocalFile() ? url.toLocalFile() : exportFolder;
    const QString root = LabTools::labRoot();
    const QVariantMap decision{{QStringLiteral("accept"), acceptLimits}, {QStringLiteral("note"), note}};
    mutate([requestId, folder, root, decision](CoreDatabase &database) { return QVariant(Toolsmith::promote(database, root, requestId, folder, decision)); },
           "capability-request-promote");
}

QString ToolboxStore::serversFileUrl() const
{
    return QUrl::fromLocalFile(McpTools::configPath()).toString();
}

void ToolboxStore::refreshServer(const QString &serverId)
{
    if (m_busy) {
        return;
    }
    clearError();
    m_busy = true;
    emit busyChanged();
    // A server can take its whole timeout to answer: never on the UI thread.
    QPointer<ToolboxStore> self(this);
    const QString path = McpTools::configPath();
    std::thread([self, path, serverId] {
        QString error;
        try {
            (void)McpTools::refresh(path, serverId);
        } catch (const std::exception &failure) {
            error = QString::fromUtf8(failure.what());
        }
        QMetaObject::invokeMethod(qApp, [self, error] {
            if (!self) {
                return;
            }
            self->m_busy = false;
            emit self->busyChanged();
            self->setError(error);
            self->reload();
        }, Qt::QueuedConnection);
    }).detach();
}

void ToolboxStore::mutate(Job job, const char *operation, std::function<void(const QVariant &)> done)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        setError(unavailable);
        return;
    }
    clearError();
    m_busy = true;
    emit busyChanged();
    core->write(std::move(job), this, [this, done](const CoreResult &result) {
        m_busy = false;
        emit busyChanged();
        if (!result.ok) {
            setError(result.errorMessage);
        } else if (done) {
            done(result.value);
        }
        reload();
    }, operation);
}

void ToolboxStore::setError(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}

void ToolboxStore::clearError()
{
    setError({});
}
