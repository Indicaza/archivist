#pragma once

#include "Core/Database/core_database.h"

#include <QObject>
#include <QString>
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
    // Bumped whenever a profile image changes, so portraits reload.
    Q_PROPERTY(int avatarRevision READ avatarRevision NOTIFY avatarsChanged)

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
    [[nodiscard]] int avatarRevision() const { return m_avatarRevision; }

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
    // Skills an Agent can be given (built-in, the person's own, imported):
    // {name, description, source, trusted, version, hash, valid, problems}.
    // A Library's own skills are found per conversation, not listed here.
    Q_INVOKABLE QVariantList skillCatalog() const;
    // Copies a skill folder (a file: URL or path to the folder or its
    // SKILL.md) into the person's skills. {ok, name} or {ok: false, error}.
    Q_INVOKABLE QVariantMap importSkill(const QString &folderUrl);
    Q_INVOKABLE void loadVersions(const QString &agentId);
    // fileUrl: a file: URL from a file dialog, or a local path.
    Q_INVOKABLE void exportAgent(const QString &agentId, const QString &fileUrl);
    Q_INVOKABLE void importAgent(const QString &fileUrl);
    // {folder, file} URLs for the export dialog: Documents/<name>.archivist-agent.json.
    Q_INVOKABLE QVariantMap suggestedExportFile(const QString &agentName) const;

    // Profile images. They belong to this profile, not to the definition:
    // kept as <data>/agent-avatars/<agentId>.png, cropped to a circle, and
    // never exported, versioned or sent to a model.
    // avatarUrl: a file URL, or "" when the Agent has none.
    Q_INVOKABLE QString avatarUrl(const QString &agentId) const;
    // fileUrl: an image the person chose. {ok, url} or {ok: false, message}.
    Q_INVOKABLE QVariantMap setAvatar(const QString &agentId, const QString &fileUrl);
    Q_INVOKABLE void clearAvatar(const QString &agentId);
    // The image the person chose, prepared for a portrait before the Agent
    // exists (a new Agent's editor): a temporary file URL, or "".
    Q_INVOKABLE QVariantMap previewAvatar(const QString &fileUrl);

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
    void avatarsChanged();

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
    QVariantList m_versions;
    QString m_versionsAgentId;
    int m_avatarRevision = 0;
};
