#pragma once

#include "Core/Database/core_database.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <functional>

class AgentStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QVariantList agents READ agents NOTIFY agentsChanged)
    Q_PROPERTY(QVariantList archivedAgents READ archivedAgents NOTIFY archivedAgentsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool loadingArchived READ loadingArchived NOTIFY loadingArchivedChanged)
    Q_PROPERTY(bool mutating READ mutating NOTIFY mutatingChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    // The version timeline of the Agent last passed to loadVersions().
    Q_PROPERTY(QVariantList versions READ versions NOTIFY versionsChanged)
    Q_PROPERTY(QString versionsAgentId READ versionsAgentId NOTIFY versionsChanged)
    // The playground trial last started here (AgentPlayground::trial), kept
    // up to date while it runs. Empty when there is none.
    Q_PROPERTY(QVariantMap trial READ trial NOTIFY trialChanged)

public:
    explicit AgentStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList agents() const;
    [[nodiscard]] QVariantList archivedAgents() const;
    [[nodiscard]] bool loading() const;
    [[nodiscard]] bool loadingArchived() const;
    [[nodiscard]] bool mutating() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] QVariantList versions() const;
    [[nodiscard]] QString versionsAgentId() const;
    [[nodiscard]] QVariantMap trial() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshArchived();
    Q_INVOKABLE void createAgent(const QVariantMap &input);
    Q_INVOKABLE void updateAgent(const QString &agentId, const QVariantMap &input);
    Q_INVOKABLE void duplicateAgent(const QString &agentId);
    Q_INVOKABLE void archiveAgent(const QString &agentId);
    Q_INVOKABLE void restoreAgent(const QString &agentId);
    Q_INVOKABLE void deleteAgent(const QString &agentId);
    Q_INVOKABLE void clearError();
    Q_INVOKABLE QVariantMap agentById(const QString &agentId) const;
    // Policy (agent_policy.h): the permissions an Agent can hold, {id, title, summary}.
    Q_INVOKABLE QVariantList permissionCatalog() const;
    Q_INVOKABLE void loadVersions(const QString &agentId);
    // fileUrl: a file: URL from a file dialog, or a local path.
    Q_INVOKABLE void exportAgent(const QString &agentId, const QString &fileUrl);
    Q_INVOKABLE void importAgent(const QString &fileUrl);
    // {folder, file} URLs for the export dialog: Documents/<name>.archivist-agent.json.
    Q_INVOKABLE QVariantMap suggestedExportFile(const QString &agentName) const;
    // An Agent Archivist drafted in chat (the agents_draft execution id from
    // an archivist://agent-draft/ link). Emits draftOpened with the proposal;
    // nothing is saved until the person creates it in the editor.
    Q_INVOKABLE void openDraft(const QString &executionId);
    // Playground: run the Agent on a sample assignment as a capped,
    // read-only, one-attempt task (agent_playground.h).
    Q_INVOKABLE void tryAgent(const QString &agentId, const QString &objective, const QString &doneWhen, double capDollars);
    // Release a trial held for the approval its Agent's policy requires.
    Q_INVOKABLE void approveTrial();
    Q_INVOKABLE void cancelTrial();
    Q_INVOKABLE void clearTrial();

signals:
    void agentsChanged();
    void archivedAgentsChanged();
    void loadingChanged();
    void loadingArchivedChanged();
    void mutatingChanged();
    void errorMessageChanged();
    void agentCreated(const QVariantMap &agent);
    void agentUpdated(const QVariantMap &agent);
    void agentDuplicated(const QVariantMap &agent);
    void agentArchived(const QVariantMap &agent);
    void agentRestored(const QVariantMap &agent);
    void agentDeleted(const QString &agentId, int reassignedChatCount);
    void versionsChanged();
    void agentExported(const QString &agentId, const QString &path);
    void agentImported(const QVariantMap &agent);
    void draftOpened(const QVariantMap &draft);
    void trialChanged();

private:
    using CoreJob = std::function<QVariant(CoreDatabase &)>;
    using CoreDone = std::function<void(const QVariant &)>;
    void mutate(CoreJob job, CoreDone done);
    void upsertActiveAgent(const QVariantMap &agent);
    void upsertArchivedAgent(const QVariantMap &agent);
    void removeActiveAgent(const QString &agentId);
    void removeArchivedAgent(const QString &agentId);
    void setAgents(const QVariantList &agents);
    void setArchivedAgents(const QVariantList &agents);
    void setLoading(bool loading);
    void setLoadingArchived(bool loading);
    void setMutating(bool mutating);
    void setErrorMessage(const QString &message);

    QVariantList m_agents;
    QVariantList m_archivedAgents;
    bool m_loading = false;
    bool m_loadingArchived = false;
    bool m_mutating = false;
    QString m_errorMessage;
    void pollTrial();
    void setTrial(const QVariantMap &trial);

    QVariantMap m_trial;
    QTimer *m_trialTimer = nullptr;
    QVariantList m_versions;
    QString m_versionsAgentId;
};
