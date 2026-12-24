#pragma once

#include "Core/Domains/Studio/studio_document.h"
#include "Core/Domains/Studio/studio_lab.h"

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

// Rows of maps keyed by "id", updated in place: a card that only moved keeps
// its delegate (and its hover and animation state) instead of being rebuilt.
class StudioListModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles { ItemIdRole = Qt::UserRole + 1, ItemRole };
    using QAbstractListModel::QAbstractListModel;

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int count() const { return int(m_rows.size()); }
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE QVariantMap byId(const QString &id) const;

    void sync(const QVariantList &rows);

signals:
    void countChanged();

private:
    QList<QVariantMap> m_rows;
};

// The Agent and Swarm Studio's state: the one draft every surface edits.
//
// The canvas, the YAML editor, the inspectors and Archivist's conversational
// tools all change the draft through apply(), which runs a StudioCommands
// command, validates the result, records an undo step and saves it. Nothing
// edits the document any other way, so the surfaces can't disagree.
//
// Selection is shared UI state. It names things (@reviewer,
// @reviewer.personality, @architect->developer:delegates); it grants nothing.
//
// Trying a draft out (a private conversation with one agent, a test run)
// happens in the lab (studio_lab.h) on a copy of the document, and paid
// requests need a spending limit the person set here in this session.
class StudioStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool open READ isOpen NOTIFY draftChanged)
    // "swarm" or "agent": which Studio the open draft belongs to.
    Q_PROPERTY(QString kind READ kind NOTIFY draftChanged)
    Q_PROPERTY(QString draftId READ draftId NOTIFY draftChanged)
    Q_PROPERTY(QString title READ title NOTIFY documentChanged)
    Q_PROPERTY(QString description READ description NOTIFY documentChanged)
    Q_PROPERTY(QVariantMap harness READ harness NOTIFY documentChanged)
    Q_PROPERTY(int revision READ revision NOTIFY documentChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY savedChanged)
    Q_PROPERTY(int savedVersion READ savedVersion NOTIFY savedChanged)
    Q_PROPERTY(QVariantList versions READ versions NOTIFY versionsChanged)
    Q_PROPERTY(QVariantList drafts READ drafts NOTIFY draftsChanged)

    Q_PROPERTY(StudioListModel *nodes READ nodes CONSTANT)
    Q_PROPERTY(StudioListModel *edges READ edges CONSTANT)
    Q_PROPERTY(int agentCount READ agentCount NOTIFY documentChanged)
    Q_PROPERTY(QVariantList issues READ issues NOTIFY documentChanged)
    Q_PROPERTY(bool executable READ executable NOTIFY documentChanged)
    Q_PROPERTY(QVariantMap camera READ camera NOTIFY viewChanged)
    Q_PROPERTY(bool snap READ snap NOTIFY viewChanged)
    Q_PROPERTY(QVariantMap bounds READ bounds NOTIFY documentChanged)

    // The canonical text, and what is wrong with the text last typed (empty
    // when it was applied). Invalid text never replaces the draft.
    Q_PROPERTY(QString yaml READ yaml NOTIFY documentChanged)
    Q_PROPERTY(QVariantMap yamlError READ yamlError NOTIFY yamlErrorChanged)

    Q_PROPERTY(QStringList selection READ selection NOTIFY selectionChanged)
    Q_PROPERTY(QString primary READ primary NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedAgent READ selectedAgent NOTIFY selectedChanged)
    Q_PROPERTY(QVariantMap selectedRelationship READ selectedRelationship NOTIFY selectedChanged)
    // What the next message to Archivist is about: [{reference, label}].
    Q_PROPERTY(QVariantList contextRefs READ contextRefs NOTIFY contextRefsChanged)

    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(QString undoText READ undoText NOTIFY historyChanged)
    Q_PROPERTY(QString redoText READ redoText NOTIFY historyChanged)
    // The last change and who made it: {summary, origin, at}.
    Q_PROPERTY(QVariantMap lastChange READ lastChange NOTIFY lastChangeChanged)

    Q_PROPERTY(QString tool READ tool WRITE setTool NOTIFY toolChanged)
    Q_PROPERTY(QString layoutMode READ layoutMode WRITE setLayoutMode NOTIFY layoutModeChanged)
    // The chat in the Studio's Chat panel ("" outside the Studio): the one
    // conversation whose assistant may edit the draft.
    Q_PROPERTY(QString chatId READ chatId WRITE setChatId NOTIFY chatIdChanged)

    // "" is the Designer (Archivist); otherwise the agent being talked to.
    Q_PROPERTY(QString talkTarget READ talkTarget NOTIFY talkChanged)
    Q_PROPERTY(QVariantMap talkAgent READ talkAgent NOTIFY talkChanged)
    Q_PROPERTY(QVariantList talkMessages READ talkMessages NOTIFY talkMessagesChanged)
    Q_PROPERTY(bool talkBusy READ talkBusy NOTIFY talkMessagesChanged)

    Q_PROPERTY(QVariantList runs READ runs NOTIFY runsChanged)
    Q_PROPERTY(int activeRunCount READ activeRunCount NOTIFY runsChanged)
    // Agents doing something right now, from real task events of running
    // tests: {memberId: status}.
    Q_PROPERTY(QVariantMap activity READ activity NOTIFY activityChanged)
    // Relationships carrying work right now: {connectionId: true}.
    Q_PROPERTY(QVariantMap traffic READ traffic NOTIFY activityChanged)
    // {allowed, limitMicros, spentMicros, remainingMicros}
    Q_PROPERTY(QVariantMap spending READ spending NOTIFY spendingChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit StudioStore(QObject *parent = nullptr);
    ~StudioStore() override;

    // Opens the lab and closes runs a previous session left unfinished.
    void start(const QString &databasePath, const QString &dataLocation);
    void shutdown();
    // Tests replace the provider.
    void setLabModelFactory(StudioLab::ModelFactory factory);

    [[nodiscard]] bool isOpen() const { return !m_draftId.isEmpty(); }
    [[nodiscard]] QString draftId() const { return m_draftId; }
    [[nodiscard]] QString title() const;
    [[nodiscard]] QString description() const;
    [[nodiscard]] QVariantMap harness() const;
    [[nodiscard]] int revision() const { return m_revision; }
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] int savedVersion() const { return m_savedVersion; }
    [[nodiscard]] QVariantList versions() const { return m_versions; }
    [[nodiscard]] QVariantList drafts() const { return m_drafts; }
    [[nodiscard]] StudioListModel *nodes() { return &m_nodes; }
    [[nodiscard]] StudioListModel *edges() { return &m_edges; }
    [[nodiscard]] int agentCount() const { return m_nodes.count(); }
    [[nodiscard]] QVariantList issues() const { return m_validation.issues; }
    [[nodiscard]] bool executable() const { return m_validation.executable; }
    [[nodiscard]] QVariantMap camera() const;
    [[nodiscard]] bool snap() const;
    [[nodiscard]] QVariantMap bounds() const { return m_bounds; }
    [[nodiscard]] QString yaml() const { return m_yaml; }
    [[nodiscard]] QVariantMap yamlError() const { return m_yamlError; }
    [[nodiscard]] QStringList selection() const { return m_selection; }
    [[nodiscard]] QString primary() const { return m_selection.isEmpty() ? QString() : m_selection.last(); }
    [[nodiscard]] QVariantMap selectedAgent() const { return m_selectedAgent; }
    [[nodiscard]] QVariantMap selectedRelationship() const { return m_selectedRelationship; }
    [[nodiscard]] QVariantList contextRefs() const;
    [[nodiscard]] bool canUndo() const { return !m_undo.isEmpty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.isEmpty(); }
    [[nodiscard]] QString undoText() const;
    [[nodiscard]] QString redoText() const;
    [[nodiscard]] QVariantMap lastChange() const { return m_lastChange; }
    [[nodiscard]] QString tool() const { return m_tool; }
    void setTool(const QString &tool);
    [[nodiscard]] QString layoutMode() const { return m_layoutMode; }
    [[nodiscard]] QString chatId() const { return m_chatId; }
    void setChatId(const QString &chatId);
    void setLayoutMode(const QString &mode);
    [[nodiscard]] QString talkTarget() const { return m_talkTarget; }
    [[nodiscard]] QVariantMap talkAgent() const;
    [[nodiscard]] QVariantList talkMessages() const { return m_talkMessages; }
    [[nodiscard]] bool talkBusy() const;
    [[nodiscard]] QVariantList runs() const { return m_runs; }
    [[nodiscard]] int activeRunCount() const;
    [[nodiscard]] QVariantMap activity() const { return m_activity; }
    [[nodiscard]] QVariantMap traffic() const { return m_traffic; }
    [[nodiscard]] QVariantMap spending() const;
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }
    [[nodiscard]] QVariantMap document() const { return m_document; }

    // --- Drafts -----------------------------------------------------------
    Q_INVOKABLE void refreshDrafts();
    // A saved Agent changed: cards of members bound to it show it again.
    void refreshBoundAgents();
    // -> the new draft's id. kind: "swarm" or "agent" (one starter agent).
    Q_INVOKABLE QString createDraft(const QString &title, const QString &kind = QStringLiteral("swarm"));
    // A new Agent Studio draft whose one member is a saved Agent (bound to
    // it, so its edits go to that Agent), opened and shown. "" when the
    // Agent can't be found.
    Q_INVOKABLE QString openSavedAgent(const QString &agentId);
    Q_INVOKABLE bool openDraft(const QString &draftId);
    Q_INVOKABLE void closeDraft();
    Q_INVOKABLE void archiveDraft(const QString &draftId);
    // The draft opened most recently, "" when there is none.
    Q_INVOKABLE QString recentDraftId() const;
    // Opens the Agent Studio ("agent") or the Swarm Studio ("swarm") on the
    // most recent draft of that kind; with none, a new agent, or the start
    // screen for a swarm. Then asks the workspace to show the Studio.
    Q_INVOKABLE void enter(const QString &kind);
    // Asks the workspace to put the previous arrangement back.
    Q_INVOKABLE void leave();
    [[nodiscard]] QString kind() const { return m_kind; }

    // --- The one way to change the draft ----------------------------------
    // -> {ok, code, message, summary, touched[]}
    Q_INVOKABLE QVariantMap apply(const QVariantMap &command);
    // Several commands as one undo step; all or nothing.
    Q_INVOKABLE QVariantMap applyAll(const QVariantList &commands, const QString &origin = QStringLiteral("person"), int expectedRevision = -1);
    // -> {ok, line, column, message}. Invalid text leaves the draft alone.
    // baseRevision: the revision the text was taken at. When the definition
    // has changed since (another view, the conversation, undo; moving cards
    // doesn't count), the text is
    // refused (STALE_YAML) instead of overwriting the newer change; pass
    // the current revision to apply it over them on purpose. -1 skips it.
    Q_INVOKABLE QVariantMap applyYaml(const QString &text, int baseRevision = -1);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // --- Versions, files --------------------------------------------------
    Q_INVOKABLE QVariantMap saveVersion(const QString &label = {});
    Q_INVOKABLE QVariantMap restoreVersion(int version);
    // What changed since a version (0: the last saved one): [{target, label, change, field, before, after}]
    Q_INVOKABLE QVariantList changesSince(int version = 0) const;
    // format: "yaml" (the Studio document) or "harness" (archivist.harness
    // JSON plus personalities/<id>.md beside it). -> {ok, message, path}
    Q_INVOKABLE QVariantMap exportTo(const QString &fileUrl, const QString &format = QStringLiteral("yaml"));
    // A Studio YAML file or a harness JSON file becomes a new draft.
    Q_INVOKABLE QVariantMap importFrom(const QString &fileUrl);
    Q_INVOKABLE QVariantMap suggestedExportFile(const QString &format = QStringLiteral("yaml")) const;

    // --- Selection --------------------------------------------------------
    Q_INVOKABLE void select(const QString &reference, bool additive = false);
    Q_INVOKABLE void selectMany(const QStringList &references, bool additive = false);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool isSelected(const QString &reference) const;
    // Narrow what the next message is about (@reviewer -> @reviewer.personality).
    Q_INVOKABLE void focusField(const QString &reference);
    Q_INVOKABLE void removeContextRef(const QString &reference);
    Q_INVOKABLE QString labelFor(const QString &reference) const;

    // --- Reading the draft ------------------------------------------------
    Q_INVOKABLE QVariantMap agent(const QString &memberId) const;
    Q_INVOKABLE QString fieldText(const QString &memberId, const QString &field) const;
    Q_INVOKABLE QVariantList variants(const QString &memberId, const QString &field) const;
    // Line diff: [{kind: same|added|removed, text}]
    Q_INVOKABLE QVariantList compareTexts(const QString &before, const QString &after) const;
    Q_INVOKABLE QVariantList permissionCatalog() const;
    Q_INVOKABLE QVariantList libraryScopes() const;
    Q_INVOKABLE QVariantList commandCatalog() const;
    Q_INVOKABLE QVariantList issuesFor(const QString &reference) const;

    // --- Talking to one agent ---------------------------------------------
    // "" returns to the Designer. The conversation is that agent's alone.
    Q_INVOKABLE void talkTo(const QString &memberId);
    Q_INVOKABLE QVariantMap sendToAgent(const QString &text);
    Q_INVOKABLE void newAgentConversation();
    // Stops the reply being written in the open agent conversation.
    Q_INVOKABLE void stopAgentReply();

    // --- Tests ------------------------------------------------------------
    // options: {repeats?, compare? {target, names[]}, timeoutSeconds?}
    // -> {ok, code, message, runIds[], groupId}
    Q_INVOKABLE QVariantMap startTest(const QString &objective, const QVariantMap &options = {});
    Q_INVOKABLE void cancelRun(const QString &runId);
    Q_INVOKABLE QVariantMap run(const QString &runId) const;
    // {paid, providers, models, capMicros} for the current draft.
    Q_INVOKABLE QVariantMap costProfile() const;
    // The person allows paid requests up to this much for this session.
    // Only the Studio's own controls call this; no conversational tool can.
    Q_INVOKABLE void authorizeSpending(double dollars);
    Q_INVOKABLE void revokeSpending();
    Q_INVOKABLE void clearError();

    // Conversational tools (studio_gateway.h), on the UI thread.
    QVariantMap handleRequest(const QVariantMap &request);

signals:
    void draftChanged();
    void documentChanged();
    void savedChanged();
    void versionsChanged();
    void draftsChanged();
    void viewChanged();
    void yamlErrorChanged();
    void selectionChanged();
    void selectedChanged();
    void contextRefsChanged();
    void historyChanged();
    void lastChangeChanged();
    void toolChanged();
    void layoutModeChanged();
    void chatIdChanged();
    void talkChanged();
    void talkMessagesChanged();
    void runsChanged();
    void activityChanged();
    void spendingChanged();
    void errorMessageChanged();
    // The workspace should show the Studio (mode: workbench or immersive).
    // `fresh`: the person came in from outside, so the Studio starts a new
    // conversation; false when a conversation asked for it and carries on.
    void studioRequested(const QString &mode, bool fresh);
    void leaveRequested();
    void runFinished(const QString &runId, const QString &status);
    // A reference changed (for a brief highlight on its card).
    void touched(const QStringList &references, const QString &origin);

private:
    QString createDraftFrom(const QVariantMap &document, const QString &kind);
    // persistNow: write it (and move the revision) before anyone hears of it.
    void setDocument(const QVariantMap &document, bool definitionChanged, bool persistNow = false);
    QVariantMap commit(const QVariantMap &document, const QString &summary, const QStringList &touchedRefs, bool undoable, const QString &origin);
    void persist();
    void persistSoon();
    void loadDraft(const QVariantMap &draft);
    void refreshSelected();
    void pruneSelection();
    void refreshVersions();
    void refreshRuns();
    void loadConversation();
    void setError(const QString &message);
    void write(std::function<QVariant(CoreDatabase &)> job, std::function<void(const QVariant &)> done = {});
    QVariantMap historyForStorage() const;
    QVariantMap startRun(const QString &kind, const QString &memberId, const QString &label, const QString &groupId, const QString &objective,
                         const QVariantMap &document, int timeoutSeconds, qint64 capMicros);
    void onLabProgress(const QString &runId, const QVariantMap &event);
    void onLabFinished(const QString &runId, const QString &status, const QVariantMap &result, const QString &code, const QString &message);
    void recomputeActivity();
    [[nodiscard]] QString renamedReference(const QString &reference, const QString &from, const QString &to) const;

    StudioLab m_lab;
    bool m_started = false;

    QString m_draftId;
    QString m_kind;
    QVariantMap m_document;
    StudioDocument::Validation m_validation;
    int m_revision = 0;
    // The revision at which the definition (what the YAML holds) last
    // changed. Writes of the layout alone move m_revision but not this, so
    // YAML taken before them is not stale.
    int m_definitionRevision = 0;
    int m_savedVersion = 0;
    QString m_savedHash;
    QString m_definitionHash;
    QVariantList m_versions;
    QVariantList m_drafts;
    StudioListModel m_nodes;
    StudioListModel m_edges;
    QVariantMap m_bounds;
    QString m_yaml;
    QVariantMap m_yamlError;
    QStringList m_selection;
    QStringList m_contextOverride;
    bool m_contextOverridden = false;
    QVariantMap m_selectedAgent;
    QVariantMap m_selectedRelationship;
    QVariantList m_undo;
    QVariantList m_redo;
    QVariantMap m_lastChange;
    QString m_tool = QStringLiteral("select");
    QString m_layoutMode = QStringLiteral("workbench");
    QString m_chatId;
    QTimer m_persistTimer;
    bool m_persistQueued = false;

    QString m_talkTarget;
    // The identity (member_uid) being talked to. The handle above follows it;
    // never the other way round.
    QString m_talkUid;
    QString m_conversationId;
    QVariantList m_talkMessages;
    // memberId -> {conversationId, messages}: this session's view of each
    // private conversation of the open draft.
    // By member identity (StudioCommands::identityOf), never by handle.
    QHash<QString, QVariantMap> m_conversationCache;

    QVariantList m_runs;
    // runId -> {kind, memberId, messageId, conversationId, tasks {taskId: {memberId, status, parentMember}}}
    QHash<QString, QVariantMap> m_liveRuns;
    QVariantMap m_activity;
    QVariantMap m_traffic;
    bool m_spendingAllowed = false;
    qint64 m_spendLimitMicros = 0;
    qint64 m_spentMicros = 0;
    qint64 m_reservedMicros = 0;
    QString m_errorMessage;
};
