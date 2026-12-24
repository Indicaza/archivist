#pragma once

#include "Core/Domains/Studio/studio_lab.h"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// The one place an Agent is edited before it is saved: the Workbench editor,
// the Studio inspector for a member bound to a saved Agent, and the
// conversation's agents_edit tool all change this draft, through the same
// AgentCommands (Core/Domains/Agents/agent_commands.h).
//
// One draft is open at a time. Opening the Agent that is already open keeps
// its unsaved edits, so a change made in the Workbench is there in the
// Studio and the other way round. Opening another one while this one has
// unsaved changes is refused (UNSAVED) until it is saved or discarded.
//
// Every change is a command with a summary and a source ("you" or "the
// conversation"); undo and redo step through them. Saving writes a new
// version, and refuses (conflict) when the Agent changed somewhere else
// since the draft was opened: the person reloads theirs or keeps theirs.
//
// Try runs the draft as it is now, saved or not, in a disposable lab
// profile (StudioLab), never the saved Agent. Paid models need a spending
// limit the person sets here first.
class AgentDraftStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool isOpen READ isOpen NOTIFY openChanged)
    Q_PROPERTY(QString draftId READ draftId NOTIFY openChanged)
    Q_PROPERTY(QString agentId READ agentId NOTIFY openChanged)
    Q_PROPERTY(bool isNew READ isNew NOTIFY openChanged)
    // The starter a new Agent began from ("" otherwise).
    Q_PROPERTY(QString starterId READ starterId NOTIFY openChanged)
    Q_PROPERTY(bool builtIn READ builtIn NOTIFY openChanged)
    // An archived Agent opens read-only, to restore or delete.
    Q_PROPERTY(bool archived READ archived NOTIFY openChanged)
    Q_PROPERTY(QString chatId READ chatId NOTIFY openChanged)
    Q_PROPERTY(QVariantMap definition READ definition NOTIFY definitionChanged)
    Q_PROPERTY(int revision READ revision NOTIFY definitionChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY definitionChanged)
    Q_PROPERTY(QStringList changedPaths READ changedPaths NOTIFY definitionChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY definitionChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY definitionChanged)
    Q_PROPERTY(QString undoText READ undoText NOTIFY definitionChanged)
    Q_PROPERTY(QString redoText READ redoText NOTIFY definitionChanged)
    // {summary, source, at}: the newest change, for the activity line.
    Q_PROPERTY(QVariantMap lastChange READ lastChange NOTIFY definitionChanged)
    // AgentBehavior::preview of the draft: {sections, text, estimatedTokens, inertExtensions}.
    Q_PROPERTY(QVariantMap compiled READ compiled NOTIFY definitionChanged)
    // Why the draft can't be saved as it is: "" when it can.
    Q_PROPERTY(QString problem READ problem NOTIFY definitionChanged)
    // {fields, inheritedDefaults, carried}: how an Agent saved in the old
    // format was consolidated, for review. Empty otherwise.
    Q_PROPERTY(QVariantMap legacy READ legacy NOTIFY openChanged)
    Q_PROPERTY(bool saving READ saving NOTIFY savingChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    // {message, theirs {definition, updatedAt}} after a save found a newer
    // change; empty otherwise.
    Q_PROPERTY(QVariantMap conflict READ conflict NOTIFY conflictChanged)
    // PersonalityExtensions::catalog(): what the tuning section shows.
    Q_PROPERTY(QVariantList extensions READ extensions CONSTANT)
    // Starters for a new Agent: [{id, title, summary}].
    Q_PROPERTY(QVariantList starters READ starters CONSTANT)
    // The Try panel: [{id, role (user, agent), text, status, details}].
    Q_PROPERTY(QVariantList trialMessages READ trialMessages NOTIFY trialChanged)
    Q_PROPERTY(bool trialBusy READ trialBusy NOTIFY trialChanged)
    // {paid, providers, models, capMicros}: what a try of the draft sends.
    Q_PROPERTY(QVariantMap trialCost READ trialCost NOTIFY definitionChanged)
    // {allowed, limitMicros, spentMicros, remainingMicros}.
    Q_PROPERTY(QVariantMap trialSpending READ trialSpending NOTIFY trialChanged)

public:
    explicit AgentDraftStore(QObject *parent = nullptr);
    ~AgentDraftStore() override;

    // dataLocation holds the lab's disposable profiles.
    void start(const QString &databasePath, const QString &dataLocation);
    void shutdown();
    void setLabModelFactory(StudioLab::ModelFactory factory);

    [[nodiscard]] bool isOpen() const { return !m_draftId.isEmpty(); }
    [[nodiscard]] QString draftId() const { return m_draftId; }
    [[nodiscard]] QString agentId() const { return m_agentId; }
    [[nodiscard]] bool isNew() const { return isOpen() && m_agentId.isEmpty(); }
    [[nodiscard]] QString starterId() const { return m_starterId; }
    [[nodiscard]] bool builtIn() const { return m_builtIn; }
    [[nodiscard]] bool archived() const { return m_archived; }
    [[nodiscard]] QString chatId() const { return m_chatId; }
    [[nodiscard]] QVariantMap definition() const { return m_definition; }
    [[nodiscard]] int revision() const { return m_revision; }
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] QStringList changedPaths() const;
    [[nodiscard]] bool canUndo() const { return !m_undo.isEmpty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.isEmpty(); }
    [[nodiscard]] QString undoText() const;
    [[nodiscard]] QString redoText() const;
    [[nodiscard]] QVariantMap lastChange() const { return m_lastChange; }
    [[nodiscard]] QVariantMap compiled() const;
    [[nodiscard]] QString problem() const { return m_problem; }
    [[nodiscard]] QVariantMap legacy() const { return m_legacy; }
    [[nodiscard]] bool saving() const { return m_saving; }
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }
    [[nodiscard]] QVariantMap conflict() const { return m_conflict; }
    [[nodiscard]] QVariantList extensions() const;
    [[nodiscard]] QVariantList starters() const;
    [[nodiscard]] QVariantList trialMessages() const { return m_trialMessages; }
    [[nodiscard]] bool trialBusy() const { return !m_trialRunId.isEmpty(); }
    [[nodiscard]] QVariantMap trialCost() const;
    [[nodiscard]] QVariantMap trialSpending() const;

    // Each returns {ok, code?, message?}. chatId: the conversation the
    // editor opened beside, the only one whose agents_edit reaches the draft.
    Q_INVOKABLE QVariantMap openAgent(const QString &agentId, const QString &chatId = {});
    Q_INVOKABLE QVariantMap openNew(const QString &starterId = {}, const QString &chatId = {});
    // A definition proposed elsewhere: agents_draft's (executionId) or a
    // given one (an import preview).
    Q_INVOKABLE QVariantMap openProposal(const QString &executionId, const QString &chatId = {});
    Q_INVOKABLE QVariantMap openDefinition(const QVariantMap &definition, const QString &chatId = {});
    // Closes without saving; refused while dirty unless `discard`.
    Q_INVOKABLE QVariantMap close(bool discard = false);
    Q_INVOKABLE void setChat(const QString &chatId);
    // Asks the Workbench to show its editor for the open draft (the Studio
    // shows the same draft in its inspector instead).
    Q_INVOKABLE void requestEditor() { if (isOpen()) emit editorRequested(); }

    // One command or a batch, all or nothing.
    Q_INVOKABLE QVariantMap apply(const QVariantMap &command);
    Q_INVOKABLE QVariantMap applyAll(const QVariantList &commands);
    // agent.set {field, value}: the form's fields.
    Q_INVOKABLE QVariantMap set(const QString &field, const QVariant &value);
    Q_INVOKABLE QVariantMap setTrait(const QString &extension, const QString &trait, const QVariant &value);
    Q_INVOKABLE QVariantMap resetTraits(const QString &extension);
    Q_INVOKABLE QVariantMap enableExtension(const QString &extension, bool enabled);
    Q_INVOKABLE QVariantMap applyPreset(const QString &extension, const QString &preset);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    // Back to what was saved (or the starter, for a new Agent).
    Q_INVOKABLE void revert();

    // AgentBehavior::preview of any definition (a Studio member's).
    Q_INVOKABLE QVariantMap previewOf(const QVariantMap &definition) const;
    // The draft as YAML (the canonical definition), and back.
    Q_INVOKABLE QString yaml() const;
    // {ok, message?, line?}
    // baseRevision: the revision the text was taken at. When the draft
    // has changed since (another view, the conversation, undo), the text is
    // refused (STALE_YAML) instead of overwriting the newer change; pass
    // the current revision to apply it over them on purpose. -1 skips it.
    Q_INVOKABLE QVariantMap applyYaml(const QString &text, int baseRevision = -1);
    // A version's definition (from the versions timeline) as the draft.
    Q_INVOKABLE QVariantMap restoreVersion(const QVariantMap &versionDefinition, int version);

    Q_INVOKABLE void save();
    // After a conflict: take the newer saved Agent (dropping these edits),
    // or save these edits over it (the newer one stays in its history).
    Q_INVOKABLE void reloadTheirs();
    Q_INVOKABLE void keepMine();
    Q_INVOKABLE void clearError();

    Q_INVOKABLE void authorizeTrialSpending(double dollars);
    Q_INVOKABLE QVariantMap sendTrial(const QString &message);
    Q_INVOKABLE void stopTrial();
    Q_INVOKABLE void clearTrial();

    // The agents_edit gateway (AgentDrafts::Gateway), on the UI thread.
    QVariantMap handleRequest(const QVariantMap &request);

signals:
    void openChanged();
    void definitionChanged();
    void savingChanged();
    void errorMessageChanged();
    void conflictChanged();
    void trialChanged();
    void editorRequested();
    // A save went through: the Agent as stored.
    void agentSaved(const QVariantMap &agent, bool created);

private:
    struct Step
    {
        QVariantMap definition;
        QString summary;
        QString source;
        QStringList touched;
        qint64 at = 0;
    };

    QVariantMap begin(const QVariantMap &definition, const QVariantMap &saved, const QString &agentId, const QString &updatedAt,
                      const QString &chatId, bool builtIn, const QVariantMap &legacy);
    QVariantMap applyFrom(const QVariantList &commands, const QString &source);
    void setDefinition(const QVariantMap &definition);
    void setError(const QString &message);
    void setConflict(const QVariantMap &conflict);
    void saveWith(const QString &expectedUpdatedAt);
    QString snapshotText() const;
    void onTrialFinished(const QString &runId, const QString &status, const QVariantMap &result, const QString &code, const QString &message);

    QString m_draftId;
    QString m_agentId;
    QString m_chatId;
    QString m_updatedAt;
    QString m_starterId;
    bool m_builtIn = false;
    bool m_archived = false;
    QVariantMap m_definition;
    QVariantMap m_saved;
    QVariantMap m_legacy;
    int m_revision = 0;
    QList<Step> m_undo;
    QList<Step> m_redo;
    QVariantMap m_lastChange;
    QString m_problem;
    bool m_saving = false;
    QString m_errorMessage;
    QVariantMap m_conflict;

    StudioLab m_lab;
    bool m_labStarted = false;
    QVariantList m_trialMessages;
    QString m_trialRunId;
    QString m_trialMessageId;
    bool m_spendingAllowed = false;
    qint64 m_spendLimitMicros = 0;
    qint64 m_spentMicros = 0;
    qint64 m_reservedMicros = 0;
};
