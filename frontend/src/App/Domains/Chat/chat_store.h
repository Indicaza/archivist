#pragma once

#include <QAbstractItemModel>
#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class ChatMessageModel;

class ChatStore final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QVariantList chats READ chats NOTIFY chatsChanged)
    Q_PROPERTY(QVariantList archivedChats READ archivedChats NOTIFY archivedChatsChanged)
    Q_PROPERTY(QString selectedChatId READ selectedChatId NOTIFY selectedChatIdChanged)
    Q_PROPERTY(QVariantMap selectedChat READ selectedChat NOTIFY selectedChatChanged)
    // Chat changes asked for while a reply ran or another change was saving
    // ({chatId: input}). They apply once it ends; the composer shows them.
    Q_PROPERTY(QVariantMap pendingChatUpdates READ pendingChatUpdates NOTIFY pendingChatUpdatesChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(QAbstractItemModel *messageModel READ messageModel CONSTANT)
    Q_PROPERTY(QVariantList attachments READ attachments NOTIFY attachmentsChanged)
    Q_PROPERTY(QVariantList lastSources READ lastSources NOTIFY completionMetadataChanged)
    Q_PROPERTY(QVariantMap inspectedContext READ inspectedContext NOTIFY inspectedContextChanged)
    Q_PROPERTY(QString inspectedMessageId READ inspectedMessageId NOTIFY inspectedContextChanged)
    Q_PROPERTY(bool loadingChats READ loadingChats NOTIFY loadingChatsChanged)
    Q_PROPERTY(bool loadingArchivedChats READ loadingArchivedChats NOTIFY loadingArchivedChatsChanged)
    Q_PROPERTY(bool loadingMessages READ loadingMessages NOTIFY loadingMessagesChanged)
    Q_PROPERTY(bool loadingAttachments READ loadingAttachments NOTIFY loadingAttachmentsChanged)
    Q_PROPERTY(bool loadingOlderMessages READ loadingOlderMessages NOTIFY loadingOlderMessagesChanged)
    Q_PROPERTY(bool hasOlderMessages READ hasOlderMessages NOTIFY hasOlderMessagesChanged)
    Q_PROPERTY(bool responding READ responding NOTIFY respondingChanged)
    Q_PROPERTY(QString activeRunId READ activeRunId NOTIFY activeRunChanged)
    Q_PROPERTY(QString activeRunAssistantMessageId READ activeRunAssistantMessageId NOTIFY activeRunChanged)
    Q_PROPERTY(QString activeRunContent READ activeRunContent NOTIFY activeRunContentChanged)
    Q_PROPERTY(QString runPhase READ runPhase NOTIFY activeRunChanged)
    Q_PROPERTY(QString runPhaseLabel READ runPhaseLabel NOTIFY activeRunChanged)
    Q_PROPERTY(QVariantMap runActivity READ runActivity NOTIFY activeRunChanged)
    Q_PROPERTY(bool cancellingRun READ cancellingRun NOTIFY activeRunChanged)
    Q_PROPERTY(bool assigningAgent READ assigningAgent NOTIFY assigningAgentChanged)
    Q_PROPERTY(bool mutating READ mutating NOTIFY mutatingChanged)
    Q_PROPERTY(bool mutatingAttachment READ mutatingAttachment NOTIFY mutatingAttachmentChanged)
    Q_PROPERTY(bool mutatingEditProposal READ mutatingEditProposal NOTIFY mutatingEditProposalChanged)
    Q_PROPERTY(QString mutatingEditProposalId READ mutatingEditProposalId NOTIFY mutatingEditProposalChanged)
    Q_PROPERTY(bool loadingContext READ loadingContext NOTIFY loadingContextChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString contextErrorMessage READ contextErrorMessage NOTIFY contextErrorMessageChanged)
    Q_PROPERTY(QString lastProvider READ lastProvider NOTIFY completionMetadataChanged)
    Q_PROPERTY(QString lastModel READ lastModel NOTIFY completionMetadataChanged)

public:
    explicit ChatStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList chats() const;
    [[nodiscard]] QVariantList archivedChats() const;
    [[nodiscard]] QString selectedChatId() const;
    [[nodiscard]] QVariantMap selectedChat() const;
    [[nodiscard]] QVariantList messages() const;
    [[nodiscard]] QAbstractItemModel *messageModel() const;
    [[nodiscard]] QVariantList attachments() const;
    [[nodiscard]] QVariantList lastSources() const;
    [[nodiscard]] QVariantMap inspectedContext() const;
    [[nodiscard]] QString inspectedMessageId() const;
    [[nodiscard]] bool loadingChats() const;
    [[nodiscard]] bool loadingArchivedChats() const;
    [[nodiscard]] bool loadingMessages() const;
    [[nodiscard]] bool loadingAttachments() const;
    [[nodiscard]] bool loadingOlderMessages() const;
    [[nodiscard]] bool hasOlderMessages() const;
    [[nodiscard]] bool responding() const;
    [[nodiscard]] QString activeRunId() const;
    [[nodiscard]] QString activeRunAssistantMessageId() const;
    [[nodiscard]] QString activeRunContent() const;
    [[nodiscard]] QString runPhase() const;
    [[nodiscard]] QString runPhaseLabel() const;
    [[nodiscard]] QVariantMap runActivity() const;
    [[nodiscard]] bool cancellingRun() const;
    [[nodiscard]] bool assigningAgent() const;
    [[nodiscard]] bool mutating() const;
    [[nodiscard]] bool mutatingAttachment() const;
    [[nodiscard]] bool mutatingEditProposal() const;
    [[nodiscard]] QString mutatingEditProposalId() const;
    [[nodiscard]] bool loadingContext() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] QString contextErrorMessage() const;
    [[nodiscard]] QString lastProvider() const;
    [[nodiscard]] QString lastModel() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshArchived();
    Q_INVOKABLE void createChat(
        const QString &libraryId,
        const QString &agentId
    );
    // Creates a chat and sends its first message once it exists (Home's
    // composer). The message goes out exactly once, after chatCreated; if
    // the chat can't be created nothing is sent and errorMessage says why.
    Q_INVOKABLE void startChat(
        const QString &libraryId,
        const QString &agentId,
        const QString &firstMessage, const QStringList &files = {}
    );
    Q_INVOKABLE void selectChat(const QString &chatId);
    Q_INVOKABLE void refreshSelectedMessages();
    Q_INVOKABLE void refreshSelectedAttachments();
    Q_INVOKABLE void loadOlderMessages();
    Q_INVOKABLE void sendMessage(const QString &content, const QStringList &files = {});
    Q_INVOKABLE void cancelActiveRun();
    Q_INVOKABLE void finishMessageReveal(const QString &messageId);
    Q_INVOKABLE void assignAgentToSelectedChat(const QString &agentId);
    Q_INVOKABLE void attachAgentToSelectedChat(const QString &agentId);
    Q_INVOKABLE void detachAgentFromSelectedChat(const QString &agentId);
    Q_INVOKABLE void attachFile(const QString &libraryId, const QString &fileId);
    Q_INVOKABLE void removeAttachment(const QString &attachmentId);
    // Organizing changes the assistant proposed in this chat (ChatActions):
    // a person applies or dismisses each one from its card.
    Q_INVOKABLE void applyChatAction(const QString &actionId);
    Q_INVOKABLE void declineChatAction(const QString &actionId);
    Q_INVOKABLE void approveEditProposal(const QString &proposalId);
    Q_INVOKABLE void approveSelectedEditProposal(
        const QString &proposalId,
        const QVariantList &operationIds
    );
    Q_INVOKABLE void rejectEditProposal(const QString &proposalId);
    Q_INVOKABLE void undoEditProposal(const QString &proposalId);
    Q_INVOKABLE void loadMessageContext(const QString &messageId);
    Q_INVOKABLE void clearInspectedContext();
    Q_INVOKABLE void updateChat(const QString &chatId, const QVariantMap &input);
    [[nodiscard]] QVariantMap pendingChatUpdates() const { return m_pendingChatUpdates; }
    Q_INVOKABLE void archiveChat(const QString &chatId);
    Q_INVOKABLE void restoreChat(const QString &chatId);
    Q_INVOKABLE void deleteChat(const QString &chatId);
    Q_INVOKABLE void clearError();
    // Words of every active conversation (ChatRepository::searchMessages),
    // off the UI thread; answers with messageSearchFinished.
    Q_INVOKABLE void searchMessages(const QString &query);

signals:
    void messageSearchFinished(const QString &query, const QVariantList &results, const QString &error);
    // An organizing action was applied: refresh projects; createdChatId is
    // set when it started a new chat (already selected).
    // A message couldn't start (nothing was stored). Composers restore it.
    void sendFailed(const QString &chatId, const QString &content, const QStringList &files, const QString &error);
    void chatActionApplied(const QVariantMap &result);
    void chatsChanged();
    void archivedChatsChanged();
    void selectedChatIdChanged();
    void selectedChatChanged();
    void messagesChanged();
    void attachmentsChanged();
    void olderMessagesWillPrepend(int count);
    void olderMessagesPrepended(int count);
    void loadingChatsChanged();
    void loadingArchivedChatsChanged();
    void loadingMessagesChanged();
    void loadingAttachmentsChanged();
    void loadingOlderMessagesChanged();
    void hasOlderMessagesChanged();
    void respondingChanged();
    void pendingChatUpdatesChanged();
    void activeRunChanged();
    void activeRunContentChanged();
    void assigningAgentChanged();
    void mutatingChanged();
    void mutatingAttachmentChanged();
    void mutatingEditProposalChanged();
    void errorMessageChanged();
    void completionMetadataChanged();
    void inspectedContextChanged();
    void loadingContextChanged();
    void contextErrorMessageChanged();
    void attachmentAdded(const QVariantMap &attachment);
    void attachmentRemoved(const QString &attachmentId);
    void agentAssigned(const QString &agentId);
    void editTransactionSynchronized(const QString &libraryId);
    void chatCreated(const QVariantMap &chat);
    void chatUpdated(const QVariantMap &chat);
    void chatArchived(const QVariantMap &chat);
    void chatRestored(const QVariantMap &chat);
    void chatDeleted(const QString &chatId);

private:
    void createChatWithMessage(
        const QString &libraryId,
        const QString &agentId,
        const QString &firstMessage, const QStringList &files = {}
    );
    void fetchAppState();
    void resumeActiveRunForSelectedChat();
    void refreshEditProposalsForSelectedChat();
    void refreshChatActionsForSelectedChat();
    void decideChatAction(const QString &actionId, bool apply);
    void requestEditProposal(const QString &proposalId, const QString &runId);
    void submitEditProposalAction(
        const QString &proposalId,
        const QString &action,
        const QVariantList &operationIds = {},
        bool includeOperationIds = false
    );
    void storeEditProposal(const QJsonObject &proposal);
    [[nodiscard]] QVariantList messagesWithEditProposals(
        const QVariantList &messages
    ) const;
    void subscribeToRunEvents(const QString &runId, int afterSequence = 0);
    void receiveRunEvent(const QVariantMap &event);
    void handleRunEvent(const QJsonObject &event);
    void requestRunSnapshot(const QString &runId, bool reconnectIfRunning);
    void applyRunSnapshot(const QJsonObject &run);
    void setActiveRun(const QJsonObject &run);
    void setRunPhase(const QString &phase);
    void updateRunActivity(const QString &eventType, const QJsonObject &payload);
    void refreshMessageWork(const QString &messageId);
    void setCancellingRun(bool cancelling);
    void clearActiveRun();
    void leaveActiveRun();
    void flushPendingRunDelta();
    void updateMessageContent(const QString &messageId, const QString &content);
    void updateMessageStatus(const QString &messageId, const QString &status);
    void setChats(const QVariantList &chats);
    void setArchivedChats(const QVariantList &chats);
    void setSelectedChatId(const QString &chatId);
    void setMessages(const QVariantList &messages);
    void commitMessages(const QVariantList &enrichedMessages);
    void setAttachments(const QVariantList &attachments);
    void setLoadingChats(bool loading);
    void setLoadingArchivedChats(bool loading);
    void setLoadingMessages(bool loading);
    void setLoadingAttachments(bool loading);
    void setLoadingOlderMessages(bool loading);
    void setHasOlderMessages(bool hasOlderMessages);
    void setResponding(bool responding);
    void setAssigningAgent(bool assigning);
    void setMutating(bool mutating);
    void setMutatingAttachment(bool mutating);
    void setMutatingEditProposal(
        bool mutating,
        const QString &proposalId = {}
    );
    void setLoadingContext(bool loading);
    void setErrorMessage(const QString &message);
    void setContextErrorMessage(const QString &message);
    void setInspectedContext(const QString &messageId, const QVariantMap &context);
    void setCompletionMetadata(
        const QString &provider,
        const QString &model,
        const QVariantList &sources = {}
    );
    void setMessagePageState(bool hasMore, const QString &beforeMessageId);
    void resetMessagePageState();
    void promoteSelectedChat();
    void upsertActiveChat(const QVariantMap &chat);
    void upsertArchivedChat(const QVariantMap &chat);
    void removeActiveChat(const QString &chatId);
    void removeArchivedChat(const QString &chatId);
    void replaceChat(const QVariantMap &chat);
    void upsertAttachment(const QVariantMap &attachment);
    void removeAttachmentFromList(const QString &attachmentId);
    [[nodiscard]] bool containsChat(const QString &chatId) const;

    QElapsedTimer m_activeRunClock;
    QMetaObject::Connection m_runEventConnection;
    QTimer m_runDeltaFlushTimer;
    QVariantList m_chats;
    QVariantList m_archivedChats;
    QString m_selectedChatId;
    // Observatory: from selecting a conversation to its first page of
    // messages published to QML (0 when nothing is being timed).
    quint64 m_liveOpen = 0;
    QVariantList m_messages;
    ChatMessageModel *m_messageModel = nullptr;
    QVariantList m_attachments;
    QHash<QString, QString> m_runAssistantMessageIds;
    QHash<QString, QVariantMap> m_editProposalsByRunId;
    // Assistant message id -> its chat actions, oldest first.
    QHash<QString, QVariantList> m_chatActionsByMessageId;
    QVariantList m_lastSources;
    QVariantMap m_inspectedContext;
    QString m_inspectedMessageId;
    QString m_beforeMessageId;
    bool m_loadingChats = false;
    bool m_loadingArchivedChats = false;
    bool m_loadingMessages = false;
    bool m_loadingAttachments = false;
    bool m_loadingOlderMessages = false;
    bool m_hasOlderMessages = false;
    bool m_responding = false;
    QVariantMap m_pendingChatUpdates;
    void applyPendingChatUpdates();
    bool m_cancellingRun = false;
    bool m_runSnapshotPending = false;
    QString m_activeRunId;
    QString m_activeRunAssistantMessageId;
    QString m_activeRunContent;
    QString m_runPhase;
    QVariantMap m_runActivity;
    QString m_pendingRunDelta;
    // Live events that arrive while the run's stored events are replayed.
    bool m_runReplayPending = false;
    QList<QJsonObject> m_heldRunEvents;
    int m_lastRunEventSequence = 0;
    int m_runReconnectAttempts = 0;
    int m_runDiagnosticEventCount = 0;
    int m_runDiagnosticDeltaCount = 0;
    // Observatory: how the active run's text reached the view (-1: none yet).
    struct RunPresentationTrace
    {
        qint64 firstDeltaNs = -1;
        qint64 flushNs = 0;
        qint64 flushMaxNs = 0;
        int flushes = 0;
        int deltas = 0;
        bool shown = false;
    } m_runPresentation;
    void endRunPresentationTrace(const QString &runId, const QString &outcome);
    int m_runDiagnosticDeltaCharacters = 0;
    int m_runDiagnosticSubscriptions = 0;
    bool m_assigningAgent = false;
    bool m_mutating = false;
    bool m_mutatingAttachment = false;
    bool m_mutatingEditProposal = false;
    QString m_mutatingEditProposalId;
    bool m_loadingContext = false;
    QString m_errorMessage;
    QString m_contextErrorMessage;
    QString m_lastProvider;
    QString m_lastModel;
};
