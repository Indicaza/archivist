#include "agent_store.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Orchestration/agent_draft_tool.h"
#include "Core/Domains/Orchestration/agent_playground.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace
{
const QString coreUnavailableMessage = QStringLiteral(
    "Archivist's data layer is not running. Restart the app."
);

QString localPath(const QString &fileUrl)
{
    const QUrl url(fileUrl);
    return url.isLocalFile() ? url.toLocalFile() : fileUrl;
}

QVariantList withoutAgent(const QVariantList &agents, const QString &agentId)
{
    QVariantList filtered;
    filtered.reserve(agents.size());

    for (const QVariant &value : agents) {
        if (value.toMap().value(QStringLiteral("id")).toString() != agentId) {
            filtered.append(value);
        }
    }

    return filtered;
}
}

AgentStore::AgentStore(QObject *parent)
    : QObject(parent)
    , m_trialTimer(new QTimer(this))
{
    // A trial runs on the task thread; its state is read back while it runs.
    m_trialTimer->setInterval(750);
    connect(m_trialTimer, &QTimer::timeout, this, &AgentStore::pollTrial);
}

QVariantList AgentStore::agents() const
{
    return m_agents;
}

QVariantList AgentStore::archivedAgents() const
{
    return m_archivedAgents;
}

bool AgentStore::loading() const
{
    return m_loading;
}

bool AgentStore::loadingArchived() const
{
    return m_loadingArchived;
}

bool AgentStore::mutating() const
{
    return m_mutating;
}

QString AgentStore::errorMessage() const
{
    return m_errorMessage;
}

QVariantList AgentStore::versions() const
{
    return m_versions;
}

QString AgentStore::versionsAgentId() const
{
    return m_versionsAgentId;
}

QVariantList AgentStore::permissionCatalog() const
{
    return AgentPolicy::permissionCatalog();
}

void AgentStore::loadVersions(const QString &agentId)
{
    CoreRuntime *core = CoreRuntime::active();

    if (!core || agentId.isEmpty()) {
        m_versions.clear();
        m_versionsAgentId = agentId;
        emit versionsChanged();
        return;
    }

    core->read(
        [agentId](CoreDatabase &database) { return QVariant(AgentVersions::timeline(database, agentId)); },
        this,
        [this, agentId](const CoreResult &result) {
            m_versionsAgentId = agentId;
            m_versions = result.ok ? result.value.toList() : QVariantList();
            emit versionsChanged();
        }
    );
}

void AgentStore::exportAgent(const QString &agentId, const QString &fileUrl)
{
    const QString path = localPath(fileUrl);
    if (m_mutating || agentId.isEmpty() || path.isEmpty()) {
        return;
    }

    // A write job only for ordering against edits in flight; it changes no rows.
    mutate(
        [agentId, path](CoreDatabase &database) {
            AgentPortable::writeFile(AgentPortable::exportAgent(database, agentId), path);
            return QVariant(path);
        },
        [this, agentId](const QVariant &value) { emit agentExported(agentId, value.toString()); }
    );
}

QVariantMap AgentStore::suggestedExportFile(const QString &agentName) const
{
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9 _-]"));
    QString name = QString(agentName).remove(unsafe).trimmed();
    if (name.isEmpty()) {
        name = QStringLiteral("Agent");
    }
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    return {
        {QStringLiteral("folder"), QUrl::fromLocalFile(folder).toString()},
        {QStringLiteral("file"), QUrl::fromLocalFile(QDir(folder).filePath(name + QStringLiteral(".archivist-agent.json"))).toString()},
    };
}

void AgentStore::importAgent(const QString &fileUrl)
{
    const QString path = localPath(fileUrl);
    if (m_mutating || path.isEmpty()) {
        return;
    }

    mutate(
        [path](CoreDatabase &database) {
            return QVariant(AgentPortable::importAgent(database, AgentPortable::readFile(path)));
        },
        [this](const QVariant &value) {
            const QVariantMap agent = value.toMap();
            upsertActiveAgent(agent);
            emit agentImported(agent);
        }
    );
}

QVariantMap AgentStore::trial() const
{
    return m_trial;
}

void AgentStore::setTrial(const QVariantMap &trial)
{
    m_trial = trial;
    const QString status = trial.value(QStringLiteral("status")).toString();
    if (trial.isEmpty() || TaskLifecycle::isTerminal(status)) {
        m_trialTimer->stop();
    } else if (!m_trialTimer->isActive()) {
        m_trialTimer->start();
    }
    emit trialChanged();
}

void AgentStore::tryAgent(const QString &agentId, const QString &objective, const QString &doneWhen, double capDollars)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    const qint64 limit = qint64(qRound64(capDollars * 100.0)) * 10000;
    mutate(
        [agentId, objective, doneWhen, limit](CoreDatabase &database) {
            const QVariantMap task = AgentPlayground::start(database, agentId, objective, doneWhen, limit);
            return QVariant(AgentPlayground::trial(database, task.value(QStringLiteral("id")).toString()));
        },
        [this](const QVariant &value) { setTrial(value.toMap()); }
    );
}

void AgentStore::approveTrial()
{
    const QString taskId = m_trial.value(QStringLiteral("id")).toString();
    if (m_mutating || taskId.isEmpty()) {
        return;
    }

    mutate(
        [taskId](CoreDatabase &database) {
            AgentTasks::approve(database, taskId);
            return QVariant(AgentPlayground::trial(database, taskId));
        },
        [this](const QVariant &value) { setTrial(value.toMap()); }
    );
}

void AgentStore::cancelTrial()
{
    const QString taskId = m_trial.value(QStringLiteral("id")).toString();
    if (m_mutating || taskId.isEmpty() || TaskLifecycle::isTerminal(m_trial.value(QStringLiteral("status")).toString())) {
        return;
    }

    mutate(
        [taskId](CoreDatabase &database) {
            AgentTasks::cancel(database, taskId, QStringLiteral("Stopped in the playground."));
            return QVariant(AgentPlayground::trial(database, taskId));
        },
        [this](const QVariant &value) { setTrial(value.toMap()); }
    );
}

void AgentStore::clearTrial()
{
    if (TaskLifecycle::isTerminal(m_trial.value(QStringLiteral("status")).toString()) || m_trial.isEmpty()) {
        setTrial({});
    }
}

void AgentStore::pollTrial()
{
    CoreRuntime *core = CoreRuntime::active();
    const QString taskId = m_trial.value(QStringLiteral("id")).toString();
    if (!core || taskId.isEmpty()) {
        m_trialTimer->stop();
        return;
    }

    core->read(
        [taskId](CoreDatabase &database) { return QVariant(AgentPlayground::trial(database, taskId)); },
        this,
        [this, taskId](const CoreResult &result) {
            // A newer trial may have replaced this one meanwhile.
            if (result.ok && m_trial.value(QStringLiteral("id")).toString() == taskId) {
                setTrial(result.value.toMap());
            }
        }
    );
}

void AgentStore::openDraft(const QString &executionId)
{
    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage);
        return;
    }
    if (executionId.isEmpty()) {
        return;
    }

    core->read(
        [executionId](CoreDatabase &database) {
            const auto draft = AgentDraftTool::draftFromExecution(database, executionId);
            return draft ? QVariant(*draft) : QVariant();
        },
        this,
        [this](const CoreResult &result) {
            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }
            // A link to anything but a completed draft does nothing.
            if (result.value.typeId() == QMetaType::QVariantMap) {
                emit draftOpened(result.value.toMap());
            }
        }
    );
}

void AgentStore::refresh()
{
    if (m_loading) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage);
        return;
    }

    clearError();
    setLoading(true);

    core->read(
        [](CoreDatabase &database) { return QVariant(AgentRepository::activeAgents(database)); },
        this,
        [this](const CoreResult &result) {
            setLoading(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            setAgents(result.value.toList());
        }
    );
}

void AgentStore::refreshArchived()
{
    if (m_loadingArchived) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage);
        return;
    }

    clearError();
    setLoadingArchived(true);

    core->read(
        [](CoreDatabase &database) { return QVariant(AgentRepository::archivedAgents(database)); },
        this,
        [this](const CoreResult &result) {
            setLoadingArchived(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            setArchivedAgents(result.value.toList());
        }
    );
}

void AgentStore::mutate(CoreJob job, CoreDone done)
{
    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage);
        return;
    }

    clearError();
    setMutating(true);

    core->write(std::move(job), this, [this, done = std::move(done)](const CoreResult &result) {
        setMutating(false);

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            return;
        }

        done(result.value);
    });
}

void AgentStore::createAgent(const QVariantMap &input)
{
    if (m_mutating) {
        return;
    }

    mutate(
        [input](CoreDatabase &database) { return QVariant(AgentRepository::createAgent(database, input)); },
        [this](const QVariant &value) {
            const QVariantMap agent = value.toMap();
            upsertActiveAgent(agent);
            emit agentCreated(agent);
        }
    );
}

void AgentStore::updateAgent(const QString &agentId, const QVariantMap &input)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    mutate(
        [agentId, input](CoreDatabase &database) {
            return QVariant(AgentRepository::updateAgent(database, agentId, input));
        },
        [this](const QVariant &value) {
            const QVariantMap agent = value.toMap();

            if (agent.value(QStringLiteral("archivedAt")).toString().isEmpty()) {
                upsertActiveAgent(agent);
            } else {
                upsertArchivedAgent(agent);
            }

            emit agentUpdated(agent);
        }
    );
}

void AgentStore::duplicateAgent(const QString &agentId)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    mutate(
        [agentId](CoreDatabase &database) { return QVariant(AgentRepository::duplicateAgent(database, agentId)); },
        [this](const QVariant &value) {
            const QVariantMap agent = value.toMap();
            upsertActiveAgent(agent);
            emit agentDuplicated(agent);
        }
    );
}

void AgentStore::archiveAgent(const QString &agentId)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    mutate(
        [agentId](CoreDatabase &database) { return QVariant(AgentRepository::archiveAgent(database, agentId)); },
        [this, agentId](const QVariant &value) {
            const QVariantMap agent = value.toMap();
            removeActiveAgent(agentId);
            upsertArchivedAgent(agent);
            emit agentArchived(agent);
        }
    );
}

void AgentStore::restoreAgent(const QString &agentId)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    mutate(
        [agentId](CoreDatabase &database) { return QVariant(AgentRepository::restoreAgent(database, agentId)); },
        [this, agentId](const QVariant &value) {
            const QVariantMap agent = value.toMap();
            removeArchivedAgent(agentId);
            upsertActiveAgent(agent);
            emit agentRestored(agent);
        }
    );
}

void AgentStore::deleteAgent(const QString &agentId)
{
    if (m_mutating || agentId.isEmpty()) {
        return;
    }

    mutate(
        [agentId](CoreDatabase &database) { return QVariant(AgentRepository::deleteAgent(database, agentId)); },
        [this, agentId](const QVariant &value) {
            removeActiveAgent(agentId);
            removeArchivedAgent(agentId);
            emit agentDeleted(agentId, value.toInt());
        }
    );
}

void AgentStore::clearError()
{
    setErrorMessage({});
}

QVariantMap AgentStore::agentById(const QString &agentId) const
{
    if (agentId.isEmpty()) {
        return {};
    }

    for (const QVariant &value : m_agents) {
        const QVariantMap agent = value.toMap();
        if (agent.value(QStringLiteral("id")).toString() == agentId) {
            return agent;
        }
    }

    for (const QVariant &value : m_archivedAgents) {
        const QVariantMap agent = value.toMap();
        if (agent.value(QStringLiteral("id")).toString() == agentId) {
            return agent;
        }
    }

    return {};
}

void AgentStore::upsertActiveAgent(const QVariantMap &agent)
{
    const QString agentId = agent.value(QStringLiteral("id")).toString();

    if (agentId.isEmpty()) {
        return;
    }

    QVariantList nextAgents = withoutAgent(m_agents, agentId);
    qsizetype insertIndex = 0;

    while (
        insertIndex < nextAgents.size()
        && nextAgents.at(insertIndex).toMap().value(QStringLiteral("isBuiltIn")).toBool()
    ) {
        ++insertIndex;
    }

    if (agent.value(QStringLiteral("isBuiltIn")).toBool()) {
        nextAgents.prepend(agent);
    } else {
        nextAgents.insert(insertIndex, agent);
    }

    setAgents(nextAgents);
}

void AgentStore::upsertArchivedAgent(const QVariantMap &agent)
{
    const QString agentId = agent.value(QStringLiteral("id")).toString();

    if (agentId.isEmpty()) {
        return;
    }

    QVariantList nextAgents = withoutAgent(m_archivedAgents, agentId);
    nextAgents.prepend(agent);
    setArchivedAgents(nextAgents);
}

void AgentStore::removeActiveAgent(const QString &agentId)
{
    setAgents(withoutAgent(m_agents, agentId));
}

void AgentStore::removeArchivedAgent(const QString &agentId)
{
    setArchivedAgents(withoutAgent(m_archivedAgents, agentId));
}

void AgentStore::setAgents(const QVariantList &agents)
{
    if (m_agents == agents) {
        return;
    }

    m_agents = agents;
    emit agentsChanged();
}

void AgentStore::setArchivedAgents(const QVariantList &agents)
{
    if (m_archivedAgents == agents) {
        return;
    }

    m_archivedAgents = agents;
    emit archivedAgentsChanged();
}

void AgentStore::setLoading(bool loading)
{
    if (m_loading == loading) {
        return;
    }

    m_loading = loading;
    emit loadingChanged();
}

void AgentStore::setLoadingArchived(bool loading)
{
    if (m_loadingArchived == loading) {
        return;
    }

    m_loadingArchived = loading;
    emit loadingArchivedChanged();
}

void AgentStore::setMutating(bool mutating)
{
    if (m_mutating == mutating) {
        return;
    }

    m_mutating = mutating;
    emit mutatingChanged();
}

void AgentStore::setErrorMessage(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }

    m_errorMessage = message;
    emit errorMessageChanged();
}
