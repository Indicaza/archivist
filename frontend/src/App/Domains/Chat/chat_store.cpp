#include "chat_store.h"
#include "chat_message_model.h"

#include "Core/Domains/AI/ai_run_work.h"
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/AppState/app_state_repository.h"
#include "Core/Domains/Chats/chat_actions.h"
#include "Core/Domains/Chats/chat_repository.h"
#include "Core/core_runtime.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <QDateTime>
#include <QFileInfo>
#include <QUrl>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>
#include <QTimer>
#include <QUuid>

namespace
{
constexpr int initialMessagePageSize = 160;
constexpr int olderMessagePageSize = 120;

struct MessagePage
{
    QVariantList messages;
    bool hasMore = false;
    QString nextBeforeMessageId;
};

QString aiUnavailableMessage()
{
    return QStringLiteral("Archivist's AI runtime is not running. Restart the app.");
}

QJsonObject jsonObject(const QVariant &value)
{
    return QJsonObject::fromVariantMap(value.toMap());
}

QString displayTimestamp(const QString &isoTimestamp)
{
    QDateTime timestamp = QDateTime::fromString(isoTimestamp, Qt::ISODateWithMs);

    if (!timestamp.isValid()) {
        timestamp = QDateTime::fromString(isoTimestamp, Qt::ISODate);
    }

    if (!timestamp.isValid()) {
        return {};
    }

    return timestamp.toLocalTime().toString(QStringLiteral("h:mm AP"));
}

QString coreUnavailableMessage()
{
    return QStringLiteral("Archivist's data layer is not running. Restart the app.");
}

QVariantMap mapMessage(QVariantMap message)
{
    message.insert(
        QStringLiteral("displayTimestamp"),
        displayTimestamp(message.value(QStringLiteral("createdAt")).toString())
    );
    return message;
}

QVariantList mapMessages(const QVariantList &values)
{
    QVariantList messages;
    messages.reserve(values.size());

    for (const QVariant &value : values) {
        messages.append(mapMessage(value.toMap()));
    }

    return messages;
}

MessagePage mapMessagePage(const QVariantMap &page)
{
    const QVariantMap pagination = page.value(QStringLiteral("pagination")).toMap();

    return {
        mapMessages(page.value(QStringLiteral("messages")).toList()),
        pagination.value(QStringLiteral("hasMore")).toBool(),
        pagination.value(QStringLiteral("nextBeforeMessageId")).toString(),
    };
}

QVariantMap optimisticMessage(
    const QString &id,
    const QString &chatId,
    const QString &role,
    const QString &content
)
{
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("chatId"), chatId},
        {QStringLiteral("role"), role},
        {QStringLiteral("content"), content},
        {QStringLiteral("status"), QStringLiteral("streaming")},
        {QStringLiteral("createdAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("displayTimestamp"), QStringLiteral("Now")},
    };
}

QVariantList withoutChat(const QVariantList &chats, const QString &chatId)
{
    QVariantList result;
    result.reserve(chats.size());

    for (const QVariant &value : chats) {
        if (value.toMap().value(QStringLiteral("id")).toString() != chatId) {
            result.append(value);
        }
    }

    return result;
}


int editProposalStatusRank(const QString &status)
{
    if (status == QStringLiteral("undone")) {
        return 3;
    }

    if (
        status == QStringLiteral("completed")
        || status == QStringLiteral("rejected")
        || status == QStringLiteral("stale")
        || status == QStringLiteral("failed")
    ) {
        return 2;
    }

    if (
        status == QStringLiteral("approved")
        || status == QStringLiteral("partially_approved")
        || status == QStringLiteral("executing")
    ) {
        return 1;
    }

    return 0;
}

QVariantList withoutAttachment(
    const QVariantList &attachments,
    const QString &attachmentId
)
{
    QVariantList result;
    result.reserve(attachments.size());

    for (const QVariant &value : attachments) {
        if (value.toMap().value(QStringLiteral("id")).toString() != attachmentId) {
            result.append(value);
        }
    }

    return result;
}
}

ChatStore::ChatStore(QObject *parent)
    : QObject(parent)
    , m_messageModel(new ChatMessageModel(this))
{
    m_runDeltaFlushTimer.setInterval(120);
    m_runDeltaFlushTimer.setSingleShot(true);

    connect(
        &m_runDeltaFlushTimer,
        &QTimer::timeout,
        this,
        &ChatStore::flushPendingRunDelta
    );
}

QVariantList ChatStore::chats() const
{
    return m_chats;
}

QVariantList ChatStore::archivedChats() const
{
    return m_archivedChats;
}

QString ChatStore::selectedChatId() const
{
    return m_selectedChatId;
}

QVariantMap ChatStore::selectedChat() const
{
    for (const QVariant &value : m_chats) {
        const QVariantMap chat = value.toMap();
        if (chat.value(QStringLiteral("id")).toString() == m_selectedChatId) {
            return chat;
        }
    }

    return {};
}

QVariantList ChatStore::messages() const
{
    return m_messages;
}

QAbstractItemModel *ChatStore::messageModel() const
{
    return m_messageModel;
}


QVariantList ChatStore::attachments() const
{
    return m_attachments;
}

QVariantList ChatStore::lastSources() const
{
    return m_lastSources;
}

QVariantMap ChatStore::inspectedContext() const
{
    return m_inspectedContext;
}

QString ChatStore::inspectedMessageId() const
{
    return m_inspectedMessageId;
}

bool ChatStore::loadingChats() const
{
    return m_loadingChats;
}

bool ChatStore::loadingArchivedChats() const
{
    return m_loadingArchivedChats;
}

bool ChatStore::loadingMessages() const
{
    return m_loadingMessages;
}


bool ChatStore::loadingAttachments() const
{
    return m_loadingAttachments;
}

bool ChatStore::loadingOlderMessages() const
{
    return m_loadingOlderMessages;
}

bool ChatStore::hasOlderMessages() const
{
    return m_hasOlderMessages;
}

bool ChatStore::responding() const
{
    return m_responding;
}

QString ChatStore::activeRunId() const
{
    return m_activeRunId;
}

QString ChatStore::activeRunAssistantMessageId() const
{
    return m_activeRunAssistantMessageId;
}

QString ChatStore::activeRunContent() const
{
    return m_activeRunContent;
}

QString ChatStore::runPhase() const
{
    return m_runPhase;
}

QString ChatStore::runPhaseLabel() const
{
    if (m_cancellingRun) {
        return QStringLiteral("Stopping Run…");
    }

    if (m_runPhase == QStringLiteral("run.started")) {
        return QStringLiteral("Starting Run…");
    }

    if (m_runPhase == QStringLiteral("retrieval.started")) {
        return QStringLiteral("Searching Library…");
    }

    if (m_runPhase == QStringLiteral("retrieval.completed")) {
        return QStringLiteral("Reviewing evidence…");
    }

    if (m_runPhase == QStringLiteral("context.started")) {
        return QStringLiteral("Compiling context…");
    }

    if (m_runPhase == QStringLiteral("context.completed")) {
        return QStringLiteral("Context ready…");
    }

    if (
        m_runPhase == QStringLiteral("tool.requested")
        || m_runPhase == QStringLiteral("tool.started")
    ) {
        const QString toolName = m_runActivity
            .value(QStringLiteral("activeToolName"))
            .toString();

        return toolName.isEmpty()
            ? QStringLiteral("Using Library tools…")
            : QStringLiteral("Using %1…").arg(toolName);
    }

    if (m_runPhase == QStringLiteral("tool.completed")) {
        return QStringLiteral("Reviewing tool result…");
    }

    if (
        m_runPhase == QStringLiteral("tool.failed")
        || m_runPhase == QStringLiteral("tool.cancelled")
    ) {
        return QStringLiteral("Continuing after tool issue…");
    }

    if (m_runPhase == QStringLiteral("edit.proposed")) {
        return QStringLiteral("Preparing edit review…");
    }

    if (m_runPhase == QStringLiteral("model.started")) {
        return QStringLiteral("Planning response…");
    }

    if (m_runPhase == QStringLiteral("model.delta")) {
        return QStringLiteral("Writing response…");
    }

    if (m_runPhase == QStringLiteral("model.completed")) {
        return QStringLiteral("Finalizing response…");
    }

    return m_responding
        ? QStringLiteral("Archivist is working…")
        : QString{};
}

QVariantMap ChatStore::runActivity() const
{
    return m_runActivity;
}

bool ChatStore::cancellingRun() const
{
    return m_cancellingRun;
}

bool ChatStore::assigningAgent() const
{
    return m_assigningAgent;
}

bool ChatStore::mutating() const
{
    return m_mutating;
}


bool ChatStore::mutatingAttachment() const
{
    return m_mutatingAttachment;
}

bool ChatStore::mutatingEditProposal() const
{
    return m_mutatingEditProposal;
}

QString ChatStore::mutatingEditProposalId() const
{
    return m_mutatingEditProposalId;
}

bool ChatStore::loadingContext() const
{
    return m_loadingContext;
}

QString ChatStore::errorMessage() const
{
    return m_errorMessage;
}

QString ChatStore::contextErrorMessage() const
{
    return m_contextErrorMessage;
}

QString ChatStore::lastProvider() const
{
    return m_lastProvider;
}

QString ChatStore::lastModel() const
{
    return m_lastModel;
}

void ChatStore::resumeActiveRunForSelectedChat()
{
    if (m_selectedChatId.isEmpty() || m_responding) {
        return;
    }

    refreshEditProposalsForSelectedChat();
    refreshChatActionsForSelectedChat();

    AIRuntime *runtime = AIRuntime::active();

    if (!runtime) {
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    runtime->runsForChat(requestedChatId, this, [this, requestedChatId](const CoreResult &result) {
        if (
            !result.ok
            || requestedChatId != m_selectedChatId
            || m_responding
        ) {
            return;
        }

        const QVariantList runs = result.value.toList();
        m_runAssistantMessageIds.clear();

        for (const QVariant &value : runs) {
            const QVariantMap run = value.toMap();
            const QString runId = run.value(QStringLiteral("id")).toString();
            const QString assistantMessageId = run
                .value(QStringLiteral("assistantMessageId"))
                .toString();

            if (!runId.isEmpty() && !assistantMessageId.isEmpty()) {
                m_runAssistantMessageIds.insert(runId, assistantMessageId);
            }
        }

        setMessages(m_messages);

        for (const QVariant &value : runs) {
            const QJsonObject run = jsonObject(value);

            if (run.value(QStringLiteral("status")).toString() != QStringLiteral("running")) {
                continue;
            }

            setActiveRun(run);
            setCompletionMetadata(
                run.value(QStringLiteral("provider")).toString(),
                run.value(QStringLiteral("model")).toString()
            );
            subscribeToRunEvents(m_activeRunId);
            return;
        }
    });
}

void ChatStore::refreshChatActionsForSelectedChat()
{
    CoreRuntime *core = CoreRuntime::active();

    if (m_selectedChatId.isEmpty() || !core) {
        m_chatActionsByMessageId.clear();
        setMessages(m_messages);
        return;
    }

    const QString requestedChatId = m_selectedChatId;
    core->read(
        [requestedChatId](CoreDatabase &database) { return QVariant(ChatActions::forChat(database, requestedChatId)); },
        this,
        [this, requestedChatId](const CoreResult &result) {
            if (requestedChatId != m_selectedChatId || !result.ok) {
                return;
            }
            m_chatActionsByMessageId.clear();
            for (const QVariant &value : result.value.toList()) {
                const QString messageId = value.toMap().value(QStringLiteral("messageId")).toString();
                if (!messageId.isEmpty()) {
                    m_chatActionsByMessageId[messageId].append(value);
                }
            }
            setMessages(m_messages);
        }
    );
}

void ChatStore::applyChatAction(const QString &actionId)
{
    decideChatAction(actionId, true);
}

void ChatStore::declineChatAction(const QString &actionId)
{
    decideChatAction(actionId, false);
}

void ChatStore::decideChatAction(const QString &actionId, bool apply)
{
    CoreRuntime *core = CoreRuntime::active();

    if (actionId.isEmpty() || m_mutating) {
        return;
    }
    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);
    core->write(
        [actionId, apply](CoreDatabase &database) {
            return QVariant(apply ? ChatActions::apply(database, actionId) : ChatActions::decline(database, actionId));
        },
        this,
        [this, apply](const CoreResult &result) {
            setMutating(false);
            refreshChatActionsForSelectedChat();

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }
            const QVariantMap outcome = result.value.toMap();
            if (!apply) {
                return;
            }
            if (outcome.value(QStringLiteral("stale")).toBool()) {
                setErrorMessage(QStringLiteral("Nothing changed: %1").arg(outcome.value(QStringLiteral("error")).toString()));
                return;
            }
            refresh();
            emit chatActionApplied(outcome);
            const QString created = outcome.value(QStringLiteral("createdChatId")).toString();
            if (!created.isEmpty()) {
                selectChat(created);
            }
        }
    );
}

void ChatStore::refreshEditProposalsForSelectedChat()
{
    if (m_selectedChatId.isEmpty()) {
        m_editProposalsByRunId.clear();
        setMessages(m_messages);
        return;
    }

    AIRuntime *runtime = AIRuntime::active();

    if (!runtime) {
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    runtime->editProposalsForChat(requestedChatId, this, [this, requestedChatId](const CoreResult &result) {
        if (requestedChatId != m_selectedChatId) {
            return;
        }

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            return;
        }

        m_editProposalsByRunId.clear();

        for (const QVariant &value : result.value.toList()) {
            const QJsonObject proposal = jsonObject(value);
            storeEditProposal(proposal);

            if (
                proposal.value(QStringLiteral("status")).toString()
                    == QStringLiteral("proposed")
            ) {
                requestEditProposal(
                    proposal.value(QStringLiteral("id")).toString(),
                    proposal.value(QStringLiteral("runId")).toString()
                );
            }
        }

        setMessages(m_messages);
    });
}

void ChatStore::requestEditProposal(
    const QString &proposalId,
    const QString &runId
)
{
    AIRuntime *runtime = AIRuntime::active();

    if (proposalId.isEmpty() || !runtime) {
        return;
    }

    if (
        !runId.isEmpty()
        && runId == m_activeRunId
        && !m_activeRunAssistantMessageId.isEmpty()
    ) {
        m_runAssistantMessageIds.insert(
            runId,
            m_activeRunAssistantMessageId
        );
    }

    const QString requestedChatId = m_selectedChatId;

    runtime->editProposal(proposalId, this, [this, requestedChatId](const CoreResult &result) {
        if (requestedChatId != m_selectedChatId) {
            return;
        }

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            return;
        }

        storeEditProposal(jsonObject(result.value));
    });
}

void ChatStore::submitEditProposalAction(
    const QString &proposalId,
    const QString &action,
    const QVariantList &operationIds,
    bool includeOperationIds
)
{
    if (
        proposalId.isEmpty()
        || action.isEmpty()
        || m_mutatingEditProposal
    ) {
        return;
    }

    AIRuntime *runtime = AIRuntime::active();

    if (!runtime) {
        setErrorMessage(aiUnavailableMessage());
        return;
    }

    std::optional<QStringList> selectedOperationIds;

    if (includeOperationIds) {
        if (operationIds.isEmpty()) {
            setErrorMessage(
                QStringLiteral("Select at least one proposed edit to approve.")
            );
            return;
        }

        QStringList ids;

        for (const QVariant &value : operationIds) {
            ids.append(value.toString());
        }

        selectedOperationIds = ids;
    }

    const QString requestedChatId = m_selectedChatId;
    setErrorMessage({});
    setMutatingEditProposal(true, proposalId);

    auto done = [this, requestedChatId](const CoreResult &result) {
        setMutatingEditProposal(false);

        if (requestedChatId != m_selectedChatId) {
            return;
        }

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            return;
        }

        const QJsonObject proposal = jsonObject(
            result.value.toMap().value(QStringLiteral("proposal"))
        );

        if (proposal.isEmpty()) {
            setErrorMessage(
                QStringLiteral("Archivist returned an invalid edit proposal.")
            );
            return;
        }

        storeEditProposal(proposal);

        const QString status = proposal.value(QStringLiteral("status")).toString();
        const QString libraryId = proposal
            .value(QStringLiteral("libraryId"))
            .toString();

        if (
            !libraryId.isEmpty()
            && (
                status == QStringLiteral("completed")
                || status == QStringLiteral("undone")
            )
        ) {
            emit editTransactionSynchronized(libraryId);
        }
    };

    if (action == QStringLiteral("approve")) {
        runtime->approveEditProposal(proposalId, selectedOperationIds, this, done);
    } else if (action == QStringLiteral("reject")) {
        runtime->rejectEditProposal(proposalId, this, done);
    } else {
        runtime->undoEditProposal(proposalId, this, done);
    }
}

void ChatStore::storeEditProposal(const QJsonObject &proposal)
{
    const QString runId = proposal.value(QStringLiteral("runId")).toString();

    if (runId.isEmpty()) {
        return;
    }

    const QVariantMap incoming = proposal.toVariantMap();
    const auto existing = m_editProposalsByRunId.constFind(runId);

    if (existing != m_editProposalsByRunId.cend()) {
        const QString existingId = existing
            .value()
            .value(QStringLiteral("id"))
            .toString();
        const QString incomingId = incoming
            .value(QStringLiteral("id"))
            .toString();
        const QString existingStatus = existing
            .value()
            .value(QStringLiteral("status"))
            .toString();
        const QString incomingStatus = incoming
            .value(QStringLiteral("status"))
            .toString();
        const int existingRank = editProposalStatusRank(existingStatus);
        const int incomingRank = editProposalStatusRank(incomingStatus);

        if (
            existingId == incomingId
            && (
                incomingRank < existingRank
                || (
                    existingRank >= 2
                    && incomingRank == existingRank
                    && existingStatus != incomingStatus
                )
                || (
                    existingStatus == QStringLiteral("proposed")
                    && incomingStatus == QStringLiteral("proposed")
                    && incoming
                        .value(QStringLiteral("operations"))
                        .toList()
                        .size()
                        < existing
                            .value()
                            .value(QStringLiteral("operations"))
                            .toList()
                            .size()
                )
            )
        ) {
            return;
        }
    }

    m_editProposalsByRunId.insert(runId, incoming);
    setMessages(m_messages);
}

QVariantList ChatStore::messagesWithEditProposals(
    const QVariantList &messages
) const
{
    QHash<QString, QVariantMap> proposalsByMessageId;

    for (
        auto iterator = m_editProposalsByRunId.cbegin();
        iterator != m_editProposalsByRunId.cend();
        ++iterator
    ) {
        const QString assistantMessageId = m_runAssistantMessageIds
            .value(iterator.key());

        if (!assistantMessageId.isEmpty()) {
            proposalsByMessageId.insert(
                assistantMessageId,
                iterator.value()
            );
        }
    }

    QVariantList result;
    result.reserve(messages.size());

    for (const QVariant &value : messages) {
        QVariantMap message = value.toMap();
        const QString messageId = message
            .value(QStringLiteral("id"))
            .toString();
        message.remove(QStringLiteral("editProposal"));
        message.remove(QStringLiteral("chatActions"));
        if (const auto actions = m_chatActionsByMessageId.constFind(messageId); actions != m_chatActionsByMessageId.cend()) {
            message.insert(QStringLiteral("chatActions"), actions.value());
        }

        const auto proposal = proposalsByMessageId.constFind(messageId);

        if (proposal != proposalsByMessageId.cend()) {
            message.insert(QStringLiteral("editProposal"), proposal.value());
        }

        result.append(message);
    }

    return result;
}

void ChatStore::subscribeToRunEvents(const QString &runId, int afterSequence)
{
    AIRuntime *runtime = AIRuntime::active();

    if (runId.isEmpty() || runId != m_activeRunId || !runtime) {
        return;
    }

    if (!m_runEventConnection) {
        m_runEventConnection = connect(runtime, &AIRuntime::runEvent, this, &ChatStore::receiveRunEvent);
    }

    // Live events can overtake the stored ones, so hold them until the
    // replay of everything after `afterSequence` has been applied.
    m_runReplayPending = true;
    m_heldRunEvents.clear();
    ++m_runDiagnosticSubscriptions;

    qInfo().noquote()
        << "[AIRunClient] subscribe"
        << "runId=" + runId
        << "afterSequence=" + QString::number(std::max(0, afterSequence))
        << "subscription=" + QString::number(m_runDiagnosticSubscriptions);

    runtime->runWithEvents(runId, std::max(0, afterSequence), this, [this, runId](const CoreResult &result) {
        if (runId != m_activeRunId) {
            return;
        }

        m_runReplayPending = false;
        const QList<QJsonObject> held = std::exchange(m_heldRunEvents, {});

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            clearActiveRun();
            return;
        }

        const QVariantMap snapshot = result.value.toMap();

        for (const QVariant &event : snapshot.value(QStringLiteral("events")).toList()) {
            handleRunEvent(jsonObject(event));
        }

        for (const QJsonObject &event : held) {
            handleRunEvent(event);
        }

        // The run may have ended before this Chat attached to it.
        if (runId == m_activeRunId && m_responding) {
            const QJsonObject run = jsonObject(snapshot.value(QStringLiteral("run")));

            if (run.value(QStringLiteral("status")).toString() != QStringLiteral("running")) {
                applyRunSnapshot(run);
            }
        }
    });
}

void ChatStore::receiveRunEvent(const QVariantMap &event)
{
    if (event.value(QStringLiteral("runId")).toString() != m_activeRunId || m_activeRunId.isEmpty()) {
        return;
    }

    if (m_runReplayPending) {
        m_heldRunEvents.append(QJsonObject::fromVariantMap(event));
        return;
    }

    handleRunEvent(QJsonObject::fromVariantMap(event));
}

void ChatStore::handleRunEvent(const QJsonObject &event)
{
    const QString runId = event.value(QStringLiteral("runId")).toString();
    const int sequence = event.value(QStringLiteral("sequence")).toInt();
    const QString eventType = event.value(QStringLiteral("eventType")).toString();

    if (
        runId.isEmpty()
        || runId != m_activeRunId
        || eventType.isEmpty()
        || sequence <= m_lastRunEventSequence
    ) {
        return;
    }

    m_lastRunEventSequence = sequence;
    m_runReconnectAttempts = 0;
    ++m_runDiagnosticEventCount;

    const QJsonObject payload = event.value(QStringLiteral("payload")).toObject();

    setRunPhase(eventType);

    if (
        eventType != QStringLiteral("model.delta")
        || !m_runActivity
            .value(QStringLiteral("modelOutputStarted"))
            .toBool()
    ) {
        updateRunActivity(eventType, payload);
    }

    if (eventType == QStringLiteral("chat.action.proposed")) {
        refreshChatActionsForSelectedChat();
    }

    if (eventType.startsWith(QStringLiteral("edit."))) {
        const QString proposalId = payload
            .value(QStringLiteral("proposalId"))
            .toString();

        if (!proposalId.isEmpty()) {
            requestEditProposal(proposalId, runId);
        }
    }

    if (eventType == QStringLiteral("model.delta")) {
        const QString delta = payload.value(QStringLiteral("delta")).toString();
        if (LiveEvents::recording()) {
            if (m_runPresentation.firstDeltaNs < 0) {
                m_runPresentation.firstDeltaNs = LiveEvents::nowNs();
                LiveEvents::marker(QStringLiteral("chat"), QStringLiteral("ai-first-delta-received"), {{QStringLiteral("runId"), runId}});
            }
            ++m_runPresentation.deltas;
        }
        ++m_runDiagnosticDeltaCount;
        m_runDiagnosticDeltaCharacters += delta.size();
        m_pendingRunDelta.append(delta);

        if (!m_runDeltaFlushTimer.isActive()) {
            m_runDeltaFlushTimer.start();
        }

        return;
    }

    qInfo().noquote()
        << "[AIRunClient] event"
        << "runId=" + runId
        << "sequence=" + QString::number(sequence)
        << "event=" + eventType
        << "elapsedMs=" + QString::number(
            m_activeRunClock.isValid() ? m_activeRunClock.elapsed() : -1
        );

    if (
        eventType == QStringLiteral("run.completed")
        || eventType == QStringLiteral("run.cancelled")
        || eventType == QStringLiteral("run.failed")
    ) {
        flushPendingRunDelta();
        endRunPresentationTrace(runId, eventType.mid(4));
    }

    if (
        eventType == QStringLiteral("run.completed")
        || eventType == QStringLiteral("run.cancelled")
        || eventType == QStringLiteral("run.failed")
    ) {
        refreshMessageWork(m_activeRunAssistantMessageId);
    }

    if (eventType == QStringLiteral("run.completed")) {
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("complete")
        );
        requestRunSnapshot(runId, false);
        return;
    }

    if (eventType == QStringLiteral("run.cancelled")) {
        setCancellingRun(false);
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("cancelled")
        );
        requestRunSnapshot(runId, false);
        return;
    }

    if (eventType == QStringLiteral("run.failed")) {
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("failed")
        );

        const QString message = payload.value(QStringLiteral("message")).toString();

        if (!message.isEmpty()) {
            setErrorMessage(message);
        }

        requestRunSnapshot(runId, false);
    }
}

void ChatStore::requestRunSnapshot(
    const QString &runId,
    bool reconnectIfRunning
)
{
    AIRuntime *runtime = AIRuntime::active();

    if (
        runId.isEmpty()
        || runId != m_activeRunId
        || m_runSnapshotPending
    ) {
        return;
    }

    if (!runtime) {
        setErrorMessage(aiUnavailableMessage());
        clearActiveRun();
        return;
    }

    m_runSnapshotPending = true;

    runtime->runWithEvents(runId, m_lastRunEventSequence, this, [this, runId, reconnectIfRunning](const CoreResult &result) {
        if (runId != m_activeRunId) {
            return;
        }

        m_runSnapshotPending = false;

        if (!result.ok) {
            setErrorMessage(result.errorMessage);
            clearActiveRun();
            return;
        }

        const QVariantMap snapshot = result.value.toMap();
        const QJsonObject run = jsonObject(snapshot.value(QStringLiteral("run")));

        if (run.value(QStringLiteral("status")).toString() == QStringLiteral("running")) {
            if (reconnectIfRunning) {
                subscribeToRunEvents(runId, m_lastRunEventSequence);
            }

            return;
        }

        applyRunSnapshot(run);
    });
}

void ChatStore::applyRunSnapshot(const QJsonObject &run)
{
    const QString runId = run.value(QStringLiteral("id")).toString();

    if (runId.isEmpty() || runId != m_activeRunId) {
        return;
    }

    const QString assistantMessageId = run
        .value(QStringLiteral("assistantMessageId"))
        .toString();

    if (!assistantMessageId.isEmpty()) {
        m_activeRunAssistantMessageId = assistantMessageId;
    }

    const QJsonValue finalResponse = run.value(QStringLiteral("finalResponse"));

    if (finalResponse.isString()) {
        const QString responseContent = finalResponse.toString();

        if (m_activeRunContent != responseContent) {
            m_activeRunContent = responseContent;
            emit activeRunContentChanged();
        }

        updateMessageContent(
            m_activeRunAssistantMessageId,
            responseContent
        );
    }

    const QString phase = run.value(QStringLiteral("phase")).toString();

    if (!phase.isEmpty()) {
        setRunPhase(phase);
    }

    setCompletionMetadata(
        run.value(QStringLiteral("provider")).toString(),
        run.value(QStringLiteral("model")).toString()
    );

    const QString status = run.value(QStringLiteral("status")).toString();

    if (status == QStringLiteral("running")) {
        setResponding(true);
        return;
    }

    qInfo().noquote()
        << "[AIRunClient] terminal"
        << "runId=" + runId
        << "status=" + status
        << "phase=" + phase
        << "elapsedMs=" + QString::number(
            m_activeRunClock.isValid() ? m_activeRunClock.elapsed() : -1
        )
        << "events=" + QString::number(m_runDiagnosticEventCount)
        << "deltas=" + QString::number(m_runDiagnosticDeltaCount)
        << "characters=" + QString::number(m_runDiagnosticDeltaCharacters)
        << "subscriptions=" + QString::number(m_runDiagnosticSubscriptions);

    if (status == QStringLiteral("completed")) {
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("complete")
        );
    } else if (status == QStringLiteral("cancelled")) {
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("cancelled")
        );
    } else {
        updateMessageStatus(
            m_activeRunAssistantMessageId,
            QStringLiteral("failed")
        );

        const QString message = run.value(QStringLiteral("errorMessage")).toString();

        if (!message.isEmpty()) {
            setErrorMessage(message);
        }
    }

    promoteSelectedChat();
    clearActiveRun();
}

void ChatStore::setActiveRun(const QJsonObject &run)
{
    const QString runId = run.value(QStringLiteral("id")).toString();

    if (runId.isEmpty()) {
        return;
    }

    const bool changed = runId != m_activeRunId;
    const QString assistantMessageId = run
        .value(QStringLiteral("assistantMessageId"))
        .toString();

    m_activeRunId = runId;
    m_activeRunAssistantMessageId = assistantMessageId;

    if (!assistantMessageId.isEmpty()) {
        m_runAssistantMessageIds.insert(runId, assistantMessageId);
    }
    m_runPhase = run.value(QStringLiteral("phase")).toString();
    m_cancellingRun = false;
    m_runSnapshotPending = false;

    if (changed) {
        QString initialContent;

        m_runActivity = {
            {
                QStringLiteral("provider"),
                run.value(QStringLiteral("provider")).toString()
            },
            {
                QStringLiteral("model"),
                run.value(QStringLiteral("model")).toString()
            },
        };

        for (const QVariant &value : m_messages) {
            const QVariantMap message = value.toMap();

            if (
                message.value(QStringLiteral("id")).toString()
                == assistantMessageId
            ) {
                initialContent = message
                    .value(QStringLiteral("content"))
                    .toString();
                break;
            }
        }

        m_runDeltaFlushTimer.stop();
        m_pendingRunDelta.clear();
        m_activeRunContent = initialContent;
        m_lastRunEventSequence = 0;
        m_runReconnectAttempts = 0;
        m_runDiagnosticEventCount = 0;
        m_runDiagnosticDeltaCount = 0;
        m_runDiagnosticDeltaCharacters = 0;
        m_runDiagnosticSubscriptions = 0;
        m_runPresentation = {};
        m_runReplayPending = false;
        m_heldRunEvents.clear();
        m_activeRunClock.restart();
        emit activeRunContentChanged();

        qInfo().noquote()
            << "[AIRunClient] attached"
            << "runId=" + runId
            << "assistantMessageId=" + assistantMessageId
            << "phase=" + m_runPhase;
    }

    setResponding(
        run.value(QStringLiteral("status")).toString()
            == QStringLiteral("running")
    );
    emit activeRunChanged();
}

void ChatStore::setRunPhase(const QString &phase)
{
    if (m_runPhase == phase) {
        return;
    }

    m_runPhase = phase;
    emit activeRunChanged();
}

void ChatStore::updateRunActivity(
    const QString &eventType,
    const QJsonObject &payload
)
{
    QVariantMap nextActivity = m_runActivity;

    if (eventType == QStringLiteral("run.started")) {
        nextActivity.insert(
            QStringLiteral("attachedFiles"),
            payload.value(QStringLiteral("attachedFiles")).toArray().toVariantList()
        );
        nextActivity.insert(
            QStringLiteral("provider"),
            payload.value(QStringLiteral("provider")).toString()
        );
        nextActivity.insert(
            QStringLiteral("model"),
            payload.value(QStringLiteral("model")).toString()
        );
    } else if (eventType == QStringLiteral("retrieval.started")) {
        nextActivity.insert(QStringLiteral("retrievalStarted"), true);
    } else if (eventType == QStringLiteral("retrieval.completed")) {
        nextActivity.insert(QStringLiteral("retrievalComplete"), true);
        nextActivity.insert(
            QStringLiteral("attachedSourceCount"),
            payload.value(QStringLiteral("attachedSourceCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("attachedSources"),
            payload.value(QStringLiteral("attachedSources")).toArray().toVariantList()
        );
        nextActivity.insert(
            QStringLiteral("retrievedSourceCount"),
            payload.value(QStringLiteral("retrievedSourceCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("retrievedFileCount"),
            payload.value(QStringLiteral("retrievedFileCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("retrievedSources"),
            payload.value(QStringLiteral("retrievedSources")).toArray().toVariantList()
        );
        nextActivity.insert(
            QStringLiteral("warningCount"),
            payload.value(QStringLiteral("warningCount")).toInt()
        );
    } else if (eventType == QStringLiteral("context.started")) {
        nextActivity.insert(QStringLiteral("contextStarted"), true);
    } else if (eventType == QStringLiteral("context.completed")) {
        nextActivity.insert(QStringLiteral("contextComplete"), true);
        nextActivity.insert(
            QStringLiteral("includedMessageCount"),
            payload.value(QStringLiteral("includedMessageCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("omittedMessageCount"),
            payload.value(QStringLiteral("omittedMessageCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("estimatedInputTokens"),
            payload.value(QStringLiteral("estimatedInputTokens")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("sourceCount"),
            payload.value(QStringLiteral("sourceCount")).toInt()
        );
        nextActivity.insert(
            QStringLiteral("warningCount"),
            payload.value(QStringLiteral("warningCount")).toInt()
        );
    } else if (eventType == QStringLiteral("model.started")) {
        nextActivity.insert(QStringLiteral("modelStarted"), true);
        nextActivity.insert(
            QStringLiteral("provider"),
            payload.value(QStringLiteral("provider")).toString()
        );
        nextActivity.insert(
            QStringLiteral("model"),
            payload.value(QStringLiteral("model")).toString()
        );
        nextActivity.insert(
            QStringLiteral("toolsEnabled"),
            payload.value(QStringLiteral("toolsEnabled")).toBool(false)
        );
        nextActivity.insert(
            QStringLiteral("availableToolCount"),
            payload.value(QStringLiteral("toolCount")).toInt()
        );
    } else if (eventType == QStringLiteral("model.delta")) {
        nextActivity.insert(QStringLiteral("modelOutputStarted"), true);
    } else if (
        eventType == QStringLiteral("tool.requested")
        || eventType == QStringLiteral("tool.started")
        || eventType == QStringLiteral("tool.completed")
        || eventType == QStringLiteral("tool.failed")
        || eventType == QStringLiteral("tool.cancelled")
    ) {
        QVariantList executions = nextActivity
            .value(QStringLiteral("toolExecutions"))
            .toList();
        const QString executionId = payload
            .value(QStringLiteral("executionId"))
            .toString();
        int executionIndex = -1;

        for (qsizetype index = 0; index < executions.size(); ++index) {
            if (
                executions.at(index)
                    .toMap()
                    .value(QStringLiteral("executionId"))
                    .toString()
                == executionId
            ) {
                executionIndex = static_cast<int>(index);
                break;
            }
        }

        QVariantMap execution = executionIndex >= 0
            ? executions.at(executionIndex).toMap()
            : QVariantMap{};
        execution.insert(QStringLiteral("executionId"), executionId);
        execution.insert(
            QStringLiteral("toolId"),
            payload.value(QStringLiteral("toolId")).toString()
        );

        const QString toolName = payload
            .value(QStringLiteral("toolName"))
            .toString();

        if (!toolName.isEmpty()) {
            execution.insert(QStringLiteral("toolName"), toolName);
        }

        if (eventType == QStringLiteral("tool.requested")) {
            execution.insert(QStringLiteral("status"), QStringLiteral("requested"));
        } else if (eventType == QStringLiteral("tool.started")) {
            execution.insert(QStringLiteral("status"), QStringLiteral("running"));
            execution.insert(
                QStringLiteral("input"),
                payload.value(QStringLiteral("input")).toObject().toVariantMap()
            );
        } else if (eventType == QStringLiteral("tool.completed")) {
            execution.insert(QStringLiteral("status"), QStringLiteral("completed"));
            execution.insert(
                QStringLiteral("output"),
                payload.value(QStringLiteral("output")).toObject().toVariantMap()
            );
            execution.insert(
                QStringLiteral("durationMs"),
                payload.value(QStringLiteral("durationMs")).toDouble()
            );
        } else if (eventType == QStringLiteral("tool.cancelled")) {
            execution.insert(QStringLiteral("status"), QStringLiteral("cancelled"));
            execution.insert(
                QStringLiteral("errorCode"),
                payload.value(QStringLiteral("errorCode")).toString()
            );
            execution.insert(
                QStringLiteral("message"),
                payload.value(QStringLiteral("message")).toString()
            );
        } else {
            execution.insert(QStringLiteral("status"), QStringLiteral("failed"));
            execution.insert(
                QStringLiteral("errorCode"),
                payload.value(QStringLiteral("errorCode")).toString()
            );
            execution.insert(
                QStringLiteral("message"),
                payload.value(QStringLiteral("message")).toString()
            );
        }

        if (executionIndex >= 0) {
            executions[executionIndex] = execution;
        } else {
            executions.append(execution);
        }

        nextActivity.insert(QStringLiteral("toolExecutions"), executions);
        nextActivity.insert(QStringLiteral("toolCallCount"), executions.size());

        if (
            eventType == QStringLiteral("tool.requested")
            || eventType == QStringLiteral("tool.started")
        ) {
            nextActivity.insert(QStringLiteral("activeToolExecutionId"), executionId);
            nextActivity.insert(
                QStringLiteral("activeToolName"),
                execution.value(QStringLiteral("toolName")).toString()
            );
        } else if (
            nextActivity
                .value(QStringLiteral("activeToolExecutionId"))
                .toString()
            == executionId
        ) {
            nextActivity.remove(QStringLiteral("activeToolExecutionId"));
            nextActivity.remove(QStringLiteral("activeToolName"));
        }
    } else if (eventType == QStringLiteral("model.completed")) {
        nextActivity.insert(QStringLiteral("modelComplete"), true);
        nextActivity.insert(
            QStringLiteral("toolCallCount"),
            payload.value(QStringLiteral("toolCallCount")).toInt(
                nextActivity.value(QStringLiteral("toolCallCount")).toInt()
            )
        );
        nextActivity.insert(
            QStringLiteral("toolRoundCount"),
            payload.value(QStringLiteral("toolRoundCount")).toInt()
        );
    }

    if (nextActivity == m_runActivity) {
        return;
    }

    m_runActivity = nextActivity;
    emit activeRunChanged();
}

void ChatStore::setCancellingRun(bool cancelling)
{
    if (m_cancellingRun == cancelling) {
        return;
    }

    m_cancellingRun = cancelling;
    emit activeRunChanged();
}

// Opening another chat while a reply streams: the run goes on in Core and
// finishes on its own (Activity says when it is ready). Opening its chat
// again picks it up live (resumeActiveRunForSelectedChat). Replies used to
// hold the person on their chat until they ended, minutes with a local model.
void ChatStore::leaveActiveRun()
{
    if (!m_responding && m_activeRunId.isEmpty()) {
        return;
    }

    clearActiveRun();
}

void ChatStore::clearActiveRun()
{
    const bool hadRun = !m_activeRunId.isEmpty()
        || !m_runPhase.isEmpty()
        || !m_runActivity.isEmpty()
        || m_cancellingRun;
    const bool hadActiveContent = !m_activeRunContent.isEmpty();

    if (
        !m_activeRunAssistantMessageId.isEmpty()
        && hadActiveContent
    ) {
        updateMessageContent(
            m_activeRunAssistantMessageId,
            m_activeRunContent
        );
    }

    m_runDeltaFlushTimer.stop();
    m_activeRunId.clear();
    m_activeRunAssistantMessageId.clear();
    m_activeRunContent.clear();
    m_runPhase.clear();
    m_runActivity.clear();
    m_pendingRunDelta.clear();
    m_runReplayPending = false;
    m_heldRunEvents.clear();
    m_lastRunEventSequence = 0;
    m_runReconnectAttempts = 0;
    m_runDiagnosticEventCount = 0;
    m_runDiagnosticDeltaCount = 0;
    m_runDiagnosticDeltaCharacters = 0;
    m_runDiagnosticSubscriptions = 0;
    m_runPresentation = {};
    m_activeRunClock.invalidate();
    m_cancellingRun = false;
    m_runSnapshotPending = false;
    setResponding(false);

    if (hadActiveContent) {
        emit activeRunContentChanged();
    }

    if (hadRun) {
        emit activeRunChanged();
    }
}

void ChatStore::flushPendingRunDelta()
{
    if (m_pendingRunDelta.isEmpty()) {
        return;
    }

    const qint64 startNs = m_runPresentation.firstDeltaNs >= 0 ? LiveEvents::nowNs() : -1;
    m_activeRunContent.append(m_pendingRunDelta);
    m_pendingRunDelta.clear();
    emit activeRunContentChanged();
    if (startNs >= 0) {
        // The bindings that show the text run inside the emit; the frame
        // that paints it comes after.
        const qint64 spent = LiveEvents::nowNs() - startNs;
        m_runPresentation.flushNs += spent;
        m_runPresentation.flushMaxNs = std::max(m_runPresentation.flushMaxNs, spent);
        ++m_runPresentation.flushes;
        if (!m_runPresentation.shown) {
            m_runPresentation.shown = true;
            LiveEvents::marker(QStringLiteral("chat"), QStringLiteral("ai-first-text-shown"), {{QStringLiteral("runId"), m_activeRunId}});
        }
    }
}

// One span per run for its presentation, from the first delta received to
// the run's end: flush count and time, not one event per token.
void ChatStore::endRunPresentationTrace(const QString &runId, const QString &outcome)
{
    if (m_runPresentation.firstDeltaNs < 0) {
        return;
    }
    LiveEvents::span(QStringLiteral("chat"), QStringLiteral("ai-presentation"), m_runPresentation.firstDeltaNs, LiveEvents::nowNs(),
                     outcome == QStringLiteral("completed") ? 1 : 0, {
                         {QStringLiteral("runId"), runId},
                         {QStringLiteral("outcome"), outcome},
                         {QStringLiteral("deltas"), m_runPresentation.deltas},
                         {QStringLiteral("flushes"), m_runPresentation.flushes},
                         {QStringLiteral("flushMs"), std::round(m_runPresentation.flushNs / 1e4) / 100.0},
                         {QStringLiteral("flushMaxMs"), std::round(m_runPresentation.flushMaxNs / 1e4) / 100.0},
                     });
    m_runPresentation = {};
}

void ChatStore::updateMessageContent(
    const QString &messageId,
    const QString &content
)
{
    if (messageId.isEmpty()) {
        return;
    }

    QVariantList nextMessages = m_messages;

    for (qsizetype index = 0; index < nextMessages.size(); ++index) {
        QVariantMap message = nextMessages.at(index).toMap();

        if (message.value(QStringLiteral("id")).toString() != messageId) {
            continue;
        }

        message.insert(QStringLiteral("content"), content);
        nextMessages[index] = message;
        setMessages(nextMessages);
        return;
    }
}

void ChatStore::updateMessageStatus(
    const QString &messageId,
    const QString &status
)
{
    if (messageId.isEmpty() || status.isEmpty()) {
        return;
    }

    QVariantList nextMessages = m_messages;

    for (qsizetype index = 0; index < nextMessages.size(); ++index) {
        QVariantMap message = nextMessages.at(index).toMap();

        if (message.value(QStringLiteral("id")).toString() != messageId) {
            continue;
        }

        message.insert(QStringLiteral("status"), status);
        nextMessages[index] = message;
        setMessages(nextMessages);
        return;
    }
}

// What the reply did, from its run's tool records, once the run ends.
void ChatStore::refreshMessageWork(const QString &messageId)
{
    CoreRuntime *core = CoreRuntime::active();

    if (messageId.isEmpty() || !core) {
        return;
    }

    core->read(
        [messageId](CoreDatabase &database) { return QVariant(AIRunWork::byMessage(database, {messageId})); },
        this,
        [this, messageId](const CoreResult &result) {
            const QVariantMap work = result.ok ? result.value.toMap().value(messageId).toMap() : QVariantMap{};

            if (work.isEmpty()) {
                return;
            }

            QVariantList nextMessages = m_messages;

            for (qsizetype index = 0; index < nextMessages.size(); ++index) {
                QVariantMap message = nextMessages.at(index).toMap();

                if (message.value(QStringLiteral("id")).toString() == messageId) {
                    message.insert(QStringLiteral("work"), work);
                    nextMessages[index] = message;
                    setMessages(nextMessages);
                    return;
                }
            }
        }
    );
}

void ChatStore::searchMessages(const QString &query)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        emit messageSearchFinished(query, {}, coreUnavailableMessage());
        return;
    }
    core->read(
        [query](CoreDatabase &database) { return QVariant(ChatRepository::searchMessages(database, query, 20)); },
        this,
        [this, query](const CoreResult &result) {
            emit messageSearchFinished(query, result.ok ? result.value.toList() : QVariantList{}, result.ok ? QString() : result.errorMessage);
        }
    );
}

void ChatStore::refresh()
{
    if (m_loadingChats) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    setErrorMessage({});
    setLoadingChats(true);

    core->read(
        [](CoreDatabase &database) { return QVariant(ChatRepository::activeChats(database)); },
        this,
        [this](const CoreResult &result) {
            if (!result.ok) {
                setLoadingChats(false);
                setErrorMessage(result.errorMessage);
                return;
            }

            setChats(result.value.toList());
            fetchAppState();
        }
    );
}

void ChatStore::refreshArchived()
{
    if (m_loadingArchivedChats) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setLoadingArchivedChats(true);

    core->read(
        [](CoreDatabase &database) { return QVariant(ChatRepository::archivedChats(database)); },
        this,
        [this](const CoreResult &result) {
            setLoadingArchivedChats(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            setArchivedChats(result.value.toList());
        }
    );
}

void ChatStore::createChat(
    const QString &libraryId,
    const QString &agentId
)
{
    createChatWithMessage(libraryId, agentId, {});
}

void ChatStore::startChat(
    const QString &libraryId,
    const QString &agentId,
    const QString &firstMessage, const QStringList &files
)
{
    createChatWithMessage(libraryId, agentId, firstMessage.trimmed(), files);
}

void ChatStore::createChatWithMessage(
    const QString &libraryId,
    const QString &agentId,
    const QString &firstMessage, const QStringList &files
)
{
    // An empty libraryId starts a conversation with no folder. A reply
    // streaming in the current chat goes on without it (leaveActiveRun).
    if (
        m_mutating
        || m_mutatingAttachment
        || m_assigningAgent
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);

    QVariantMap input;

    if (!libraryId.isEmpty()) {
        input.insert(QStringLiteral("libraryId"), libraryId);
    }

    if (!agentId.isEmpty()) {
        input.insert(QStringLiteral("agentId"), agentId);
    }

    core->write(
        [input](CoreDatabase &database) { return QVariant(ChatRepository::createChat(database, input)); },
        this,
        [this, firstMessage, files](const CoreResult &result) {
            setMutating(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            const QVariantMap chat = result.value.toMap();
            const QString chatId = chat.value(QStringLiteral("id")).toString();

            upsertActiveChat(chat);
            leaveActiveRun();
            setMessages({});
            resetMessagePageState();
            setSelectedChatId(chatId);
            emit chatCreated(chat);

            if (!firstMessage.isEmpty() && m_selectedChatId == chatId) {
                sendMessage(firstMessage, files);
            }
        }
    );
}

void ChatStore::fetchAppState()
{
    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setLoadingChats(false);
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    core->read(
        [](CoreDatabase &database) {
            return QVariant(AppStateRepository::appState(database));
        },
        this,
        [this](const CoreResult &result) {
            if (!result.ok) {
                setLoadingChats(false);
                setErrorMessage(result.errorMessage);
                return;
            }

            QString nextChatId = result.value.toMap()
                .value(QStringLiteral("selectedChatId")).toString();

            if (!containsChat(nextChatId)) {
                nextChatId.clear();
            }

            setLoadingChats(false);

            if (nextChatId.isEmpty() && !m_chats.isEmpty()) {
                selectChat(m_chats.first().toMap().value(QStringLiteral("id")).toString());
                return;
            }

            setSelectedChatId(nextChatId);
            refreshSelectedMessages();
        }
    );
}

void ChatStore::selectChat(const QString &chatId)
{
    if (
        m_assigningAgent
        || m_mutating
        || m_mutatingAttachment
        || m_mutatingEditProposal
        || chatId.isEmpty()
        || !containsChat(chatId)
    ) {
        return;
    }

    if (chatId == m_selectedChatId) {
        refreshSelectedMessages();
        refreshSelectedAttachments();
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    leaveActiveRun();
    setErrorMessage({});
    setMessages({});
    setAttachments({});
    resetMessagePageState();
    setLoadingMessages(true);
    // Observatory live recorder: from the click to the conversation loaded.
    const quint64 live = LiveEvents::begin(QStringLiteral("chat"), QStringLiteral("switch-conversation"));
    // And from the click to its first page of messages handed to QML.
    LiveEvents::end(m_liveOpen, 0, {{QStringLiteral("outcome"), QStringLiteral("superseded")}});
    m_liveOpen = LiveEvents::begin(QStringLiteral("chat"), QStringLiteral("open-conversation"));

    core->write(
        [chatId](CoreDatabase &database) { return ChatRepository::selectChat(database, chatId); },
        this,
        [this, live](const CoreResult &result) {
            LiveEvents::end(live, result.ok ? 1 : 0);
            if (!result.ok) {
                LiveEvents::end(m_liveOpen, 0);
                m_liveOpen = 0;
                setLoadingMessages(false);
                setErrorMessage(result.errorMessage);
                return;
            }

            setSelectedChatId(result.value.toString());
            setLoadingMessages(false);
            refreshSelectedMessages();
        }
    );
}

void ChatStore::refreshSelectedMessages()
{
    if (m_selectedChatId.isEmpty()) {
        setMessages({});
        resetMessagePageState();
        setLoadingMessages(false);
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    resetMessagePageState();
    setLoadingMessages(true);

    core->read(
        [requestedChatId](CoreDatabase &database) {
            // On the database thread: the query alone, without queueing.
            LiveEvents::Scope live(QStringLiteral("chat"), QStringLiteral("load-message-page"));
            QVariantMap page = ChatRepository::messagePage(database, requestedChatId, initialMessagePageSize);
            page.insert(QStringLiteral("messages"), AIRunWork::attach(database, page.value(QStringLiteral("messages")).toList()));
            live.setField(QStringLiteral("messages"), page.value(QStringLiteral("messages")).toList().size());
            return QVariant(page);
        },
        this,
        [this, requestedChatId](const CoreResult &result) {
            if (requestedChatId != m_selectedChatId) {
                return;
            }

            setLoadingMessages(false);

            if (!result.ok) {
                LiveEvents::end(m_liveOpen, 0);
                m_liveOpen = 0;
                setErrorMessage(result.errorMessage);
                return;
            }

            const qint64 mapNs = LiveEvents::recording() ? LiveEvents::nowNs() : -1;
            const MessagePage page = mapMessagePage(result.value.toMap());
            if (mapNs >= 0) {
                LiveEvents::span(QStringLiteral("chat"), QStringLiteral("map-messages"), mapNs, LiveEvents::nowNs());
            }
            {
                // Handing the page to QML: bindings and delegates that react
                // synchronously are included; later layout and painting are not.
                LiveEvents::Scope live(QStringLiteral("chat"), QStringLiteral("publish-messages"), {{QStringLiteral("messages"), page.messages.size()}});
                setMessages(page.messages);
                setMessagePageState(page.hasMore, page.nextBeforeMessageId);
            }
            LiveEvents::end(m_liveOpen, 1, {{QStringLiteral("messages"), page.messages.size()}});
            m_liveOpen = 0;
            resumeActiveRunForSelectedChat();
        }
    );
}

void ChatStore::refreshSelectedAttachments()
{
    if (m_selectedChatId.isEmpty()) {
        setAttachments({});
        setLoadingAttachments(false);
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setLoadingAttachments(true);

    core->read(
        [requestedChatId](CoreDatabase &database) {
            return QVariant(ChatRepository::attachments(database, requestedChatId));
        },
        this,
        [this, requestedChatId](const CoreResult &result) {
            if (requestedChatId != m_selectedChatId) {
                return;
            }

            setLoadingAttachments(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            setAttachments(result.value.toList());
        }
    );
}

void ChatStore::loadOlderMessages()
{
    if (
        m_selectedChatId.isEmpty()
        || m_loadingMessages
        || m_loadingOlderMessages
        || !m_hasOlderMessages
        || m_beforeMessageId.isEmpty()
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;
    const QString requestedBeforeMessageId = m_beforeMessageId;

    setErrorMessage({});
    setLoadingOlderMessages(true);

    core->read(
        [requestedChatId, requestedBeforeMessageId](CoreDatabase &database) {
            QVariantMap page = ChatRepository::messagePage(
                database, requestedChatId, olderMessagePageSize, requestedBeforeMessageId
            );
            page.insert(QStringLiteral("messages"), AIRunWork::attach(database, page.value(QStringLiteral("messages")).toList()));
            return QVariant(page);
        },
        this,
        [this, requestedChatId, requestedBeforeMessageId](const CoreResult &result) {
            if (
                requestedChatId != m_selectedChatId
                || requestedBeforeMessageId != m_beforeMessageId
            ) {
                return;
            }

            if (!result.ok) {
                setLoadingOlderMessages(false);
                setErrorMessage(result.errorMessage);
                return;
            }

            const MessagePage page = mapMessagePage(result.value.toMap());
            QSet<QString> existingIds;
            existingIds.reserve(m_messages.size());

            for (const QVariant &value : m_messages) {
                existingIds.insert(value.toMap().value(QStringLiteral("id")).toString());
            }

            QVariantList prependedMessages;
            prependedMessages.reserve(page.messages.size());

            for (const QVariant &value : page.messages) {
                const QString id = value.toMap().value(QStringLiteral("id")).toString();
                if (!id.isEmpty() && !existingIds.contains(id)) {
                    prependedMessages.append(value);
                }
            }

            setMessagePageState(page.hasMore, page.nextBeforeMessageId);

            if (!prependedMessages.isEmpty()) {
                QVariantList nextMessages = prependedMessages;
                nextMessages.reserve(prependedMessages.size() + m_messages.size());

                for (const QVariant &value : m_messages) {
                    nextMessages.append(value);
                }

                emit olderMessagesWillPrepend(prependedMessages.size());
                commitMessages(messagesWithEditProposals(nextMessages));
                emit olderMessagesPrepended(prependedMessages.size());
            }

            setLoadingOlderMessages(false);
        }
    );
}

void ChatStore::sendMessage(const QString &content, const QStringList &files)
{
    const QString trimmedContent = content.trimmed();

    if (
        trimmedContent.isEmpty()
        || m_selectedChatId.isEmpty()
        || m_responding
        || m_assigningAgent
        || m_mutating
        || m_mutatingAttachment
        || m_mutatingEditProposal
    ) {
        return;
    }

    const QString requestedChatId = m_selectedChatId;
    const QString optimisticUserId = QStringLiteral("optimistic-user-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString optimisticAssistantId = QStringLiteral("optimistic-assistant-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));

    setErrorMessage({});
    setResponding(true);
    setRunPhase(QStringLiteral("run.started"));

    QVariantList nextMessages = m_messages;
    QVariantMap optimisticUser = optimisticMessage(
        optimisticUserId,
        requestedChatId,
        QStringLiteral("user"),
        trimmedContent
    );
    if (!files.isEmpty()) {
        // The chips show at once; the stored message replaces them with
        // what actually reached the model.
        QVariantList sources;
        for (const QString &file : files) {
            const QUrl url(file);
            const QString path = url.isLocalFile() ? url.toLocalFile() : file;
            sources.append(QVariantMap{
                {QStringLiteral("name"), QFileInfo(path).fileName()},
                {QStringLiteral("path"), path},
            });
        }
        optimisticUser.insert(QStringLiteral("turnSources"), sources);
    }
    nextMessages.append(optimisticUser);
    nextMessages.append(optimisticMessage(
        optimisticAssistantId,
        requestedChatId,
        QStringLiteral("assistant"),
        QString{}
    ));
    setMessages(nextMessages);

    AIRuntime *runtime = AIRuntime::active();

    if (!runtime) {
        setMessages(m_messages.mid(0, m_messages.size() - 2));
        clearActiveRun();
        setErrorMessage(aiUnavailableMessage());
        emit sendFailed(requestedChatId, trimmedContent, files, aiUnavailableMessage());
        return;
    }

    runtime->startChatRun(
        requestedChatId,
        trimmedContent,
        this,
        [
            this,
            requestedChatId,
            trimmedContent,
            files,
            optimisticUserId,
            optimisticAssistantId
        ](const CoreResult &result) {

            if (!result.ok) {
                // Nothing was stored: the message goes back to its composer
                // (text and files) instead of lingering as a failed bubble.
                emit sendFailed(requestedChatId, trimmedContent, files, result.errorMessage);
            }

            if (requestedChatId != m_selectedChatId) {
                clearActiveRun();
                return;
            }

            if (!result.ok) {
                QVariantList remaining;
                remaining.reserve(m_messages.size());

                for (const QVariant &value : m_messages) {
                    const QString id = value.toMap()
                        .value(QStringLiteral("id"))
                        .toString();

                    if (id != optimisticAssistantId && id != optimisticUserId) {
                        remaining.append(value);
                    }
                }

                setMessages(remaining);
                clearActiveRun();
                setErrorMessage(result.errorMessage);
                return;
            }

            QVariantList storedMessages;
            storedMessages.reserve(m_messages.size());

            for (const QVariant &value : m_messages) {
                const QString id = value
                    .toMap()
                    .value(QStringLiteral("id"))
                    .toString();

                if (
                    id != optimisticUserId
                    && id != optimisticAssistantId
                ) {
                    storedMessages.append(value);
                }
            }

            const QVariantMap started = result.value.toMap();
            const QJsonObject run = jsonObject(started.value(QStringLiteral("run")));
            const QString chatTitle = started.value(QStringLiteral("chatTitle")).toString();

            if (!chatTitle.isEmpty()) {
                // The first message named the chat.
                const QVariantList chats = m_chats;
                for (const QVariant &value : chats) {
                    QVariantMap chat = value.toMap();
                    if (chat.value(QStringLiteral("id")).toString() == requestedChatId) {
                        chat.insert(QStringLiteral("title"), chatTitle);
                        upsertActiveChat(chat);
                        emit chatUpdated(chat);
                        break;
                    }
                }
            }

            storedMessages.append(mapMessage(started.value(QStringLiteral("userMessage")).toMap()));
            storedMessages.append(mapMessage(started.value(QStringLiteral("assistantMessage")).toMap()));
            setMessages(storedMessages);
            setActiveRun(run);
            setCompletionMetadata(
                run.value(QStringLiteral("provider")).toString(),
                run.value(QStringLiteral("model")).toString()
            );

            if (m_activeRunId.isEmpty()) {
                clearActiveRun();
                setErrorMessage(
                    QStringLiteral("Archivist returned an invalid AI Run.")
                );
                return;
            }

            subscribeToRunEvents(m_activeRunId);
        }, files
    );
}

void ChatStore::approveEditProposal(const QString &proposalId)
{
    submitEditProposalAction(
        proposalId,
        QStringLiteral("approve")
    );
}

void ChatStore::approveSelectedEditProposal(
    const QString &proposalId,
    const QVariantList &operationIds
)
{
    submitEditProposalAction(
        proposalId,
        QStringLiteral("approve"),
        operationIds,
        true
    );
}

void ChatStore::rejectEditProposal(const QString &proposalId)
{
    submitEditProposalAction(
        proposalId,
        QStringLiteral("reject")
    );
}

void ChatStore::undoEditProposal(const QString &proposalId)
{
    submitEditProposalAction(
        proposalId,
        QStringLiteral("undo")
    );
}

void ChatStore::cancelActiveRun()
{
    if (
        m_activeRunId.isEmpty()
        || !m_responding
        || m_cancellingRun
    ) {
        return;
    }

    const QString runId = m_activeRunId;
    setCancellingRun(true);

    qInfo().noquote()
        << "[AIRunClient] cancel requested"
        << "runId=" + runId
        << "characters=" + QString::number(m_activeRunContent.size())
        << "elapsedMs=" + QString::number(
            m_activeRunClock.isValid() ? m_activeRunClock.elapsed() : -1
        );

    AIRuntime *runtime = AIRuntime::active();

    if (!runtime) {
        setCancellingRun(false);
        setErrorMessage(aiUnavailableMessage());
        return;
    }

    runtime->cancelRun(runId, this, [this, runId](const CoreResult &result) {
        if (runId != m_activeRunId) {
            return;
        }

        if (!result.ok) {
            setCancellingRun(false);
            setErrorMessage(result.errorMessage);
            requestRunSnapshot(runId, true);
            return;
        }

        applyRunSnapshot(jsonObject(result.value));
    });
}

void ChatStore::finishMessageReveal(const QString &messageId)
{
    if (messageId.isEmpty()) {
        return;
    }

    QVariantList nextMessages = m_messages;

    for (qsizetype index = 0; index < nextMessages.size(); ++index) {
        QVariantMap message = nextMessages.at(index).toMap();

        if (
            message.value(QStringLiteral("id")).toString() != messageId
            || !message.value(QStringLiteral("animateReveal")).toBool()
        ) {
            continue;
        }

        message.remove(QStringLiteral("animateReveal"));
        nextMessages[index] = message;
        setMessages(nextMessages);
        return;
    }
}

void ChatStore::assignAgentToSelectedChat(const QString &agentId)
{
    if (
        m_selectedChatId.isEmpty()
        || agentId.isEmpty()
        || m_responding
        || m_assigningAgent
        || m_mutating
        || m_mutatingAttachment
        || selectedChat().value(QStringLiteral("agentId")).toString() == agentId
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    setAssigningAgent(true);

    core->write(
        [requestedChatId, agentId](CoreDatabase &database) {
            return QVariant(ChatRepository::updateChat(database, requestedChatId, {{QStringLiteral("agentId"), agentId}}));
        },
        this,
        [this, agentId](const CoreResult &result) {
            setAssigningAgent(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            replaceChat(result.value.toMap());
            emit agentAssigned(agentId);
        }
    );
}

void ChatStore::attachAgentToSelectedChat(const QString &agentId)
{
    if (
        m_selectedChatId.isEmpty()
        || agentId.isEmpty()
        || m_responding
        || m_assigningAgent
        || m_mutating
        || m_mutatingAttachment
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    setAssigningAgent(true);

    core->write(
        [requestedChatId, agentId](CoreDatabase &database) {
            return QVariant(ChatRepository::attachAgent(database, requestedChatId, agentId));
        },
        this,
        [this](const CoreResult &result) {
            setAssigningAgent(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            replaceChat(result.value.toMap());
        }
    );
}

void ChatStore::detachAgentFromSelectedChat(const QString &agentId)
{
    if (
        m_selectedChatId.isEmpty()
        || agentId.isEmpty()
        || m_responding
        || m_assigningAgent
        || m_mutating
        || m_mutatingAttachment
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    setAssigningAgent(true);

    core->write(
        [requestedChatId, agentId](CoreDatabase &database) {
            return QVariant(ChatRepository::detachAgent(database, requestedChatId, agentId));
        },
        this,
        [this](const CoreResult &result) {
            setAssigningAgent(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            replaceChat(result.value.toMap());
        }
    );
}

void ChatStore::attachFile(const QString &libraryId, const QString &fileId)
{
    if (
        m_selectedChatId.isEmpty()
        || libraryId.isEmpty()
        || fileId.isEmpty()
        || m_responding
        || m_mutating
        || m_mutatingAttachment
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    setMutatingAttachment(true);

    core->write(
        [requestedChatId, libraryId, fileId](CoreDatabase &database) {
            return QVariant(ChatRepository::createAttachment(database, requestedChatId, libraryId, fileId));
        },
        this,
        [this, requestedChatId](const CoreResult &result) {
            setMutatingAttachment(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            if (requestedChatId != m_selectedChatId) {
                return;
            }

            const QVariantMap attachment = result.value.toMap();
            upsertAttachment(attachment);
            emit attachmentAdded(attachment);
        }
    );
}

void ChatStore::removeAttachment(const QString &attachmentId)
{
    if (
        m_selectedChatId.isEmpty()
        || attachmentId.isEmpty()
        || m_responding
        || m_mutating
        || m_mutatingAttachment
    ) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    const QString requestedChatId = m_selectedChatId;

    setErrorMessage({});
    setMutatingAttachment(true);

    core->write(
        [requestedChatId, attachmentId](CoreDatabase &database) {
            ChatRepository::deleteAttachment(database, requestedChatId, attachmentId);
            return QVariant(attachmentId);
        },
        this,
        [this, requestedChatId, attachmentId](const CoreResult &result) {
            setMutatingAttachment(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            if (requestedChatId != m_selectedChatId) {
                return;
            }

            removeAttachmentFromList(attachmentId);
            emit attachmentRemoved(attachmentId);
        }
    );
}

void ChatStore::loadMessageContext(const QString &messageId)
{
    if (m_selectedChatId.isEmpty() || messageId.isEmpty()) {
        clearInspectedContext();
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setContextErrorMessage(coreUnavailableMessage());
        return;
    }

    setInspectedContext(messageId, {});
    setContextErrorMessage({});
    setLoadingContext(true);

    const QString chatId = m_selectedChatId;

    core->read(
        [chatId, messageId](CoreDatabase &database) {
            return QVariant(ChatRepository::contextRun(database, chatId, messageId));
        },
        this,
        [this, chatId, messageId](const CoreResult &result) {
            if (m_selectedChatId != chatId || m_inspectedMessageId != messageId) {
                return;
            }

            setLoadingContext(false);

            if (!result.ok) {
                setContextErrorMessage(result.errorMessage);
                return;
            }

            setInspectedContext(messageId, result.value.toMap());
        }
    );
}

void ChatStore::clearInspectedContext()
{
    setLoadingContext(false);
    setContextErrorMessage({});
    setInspectedContext({}, {});
}

void ChatStore::updateChat(const QString &chatId, const QVariantMap &input)
{
    if (chatId.isEmpty() || input.isEmpty()) {
        return;
    }

    // Busy: keep the change and apply it when the reply or the other change
    // ends (a source change waits for the current response, 0005). It used
    // to be dropped without a word.
    if (m_mutating || m_mutatingAttachment || m_responding || m_assigningAgent) {
        QVariantMap pending = m_pendingChatUpdates.value(chatId).toMap();
        pending.insert(input);
        m_pendingChatUpdates.insert(chatId, pending);
        emit pendingChatUpdatesChanged();
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);

    core->write(
        [chatId, input](CoreDatabase &database) { return QVariant(ChatRepository::updateChat(database, chatId, input)); },
        this,
        [this](const CoreResult &result) {
            setMutating(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            const QVariantMap chat = result.value.toMap();
            upsertActiveChat(chat);
            emit chatUpdated(chat);
        }
    );
}

void ChatStore::applyPendingChatUpdates()
{
    if (m_pendingChatUpdates.isEmpty()) {
        return;
    }
    QTimer::singleShot(0, this, [this]() {
        if (m_pendingChatUpdates.isEmpty() || m_mutating || m_mutatingAttachment || m_responding || m_assigningAgent) {
            return;
        }
        const QString chatId = m_pendingChatUpdates.firstKey();
        const QVariantMap input = m_pendingChatUpdates.take(chatId).toMap();
        emit pendingChatUpdatesChanged();
        // Applies one; its completion applies the next.
        updateChat(chatId, input);
    });
}

void ChatStore::archiveChat(const QString &chatId)
{
    if (m_mutating || m_mutatingAttachment || m_responding || m_assigningAgent || chatId.isEmpty()) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);

    core->write(
        [chatId](CoreDatabase &database) { return QVariant(ChatRepository::archiveChat(database, chatId)); },
        this,
        [this, chatId](const CoreResult &result) {
            setMutating(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            const QVariantMap response = result.value.toMap();
            const QVariantMap chat = response.value(QStringLiteral("chat")).toMap();
            const QString nextSelectedChatId = response.value(QStringLiteral("selectedChatId")).toString();
            const bool selectionChanged = m_selectedChatId == chatId;

            removeActiveChat(chatId);
            upsertArchivedChat(chat);

            if (selectionChanged) {
                setMessages({});
                setSelectedChatId(nextSelectedChatId);
                refreshSelectedMessages();
            }

            emit chatArchived(chat);
        }
    );
}

void ChatStore::restoreChat(const QString &chatId)
{
    if (m_mutating || m_mutatingAttachment || m_responding || m_assigningAgent || chatId.isEmpty()) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);

    core->write(
        [chatId](CoreDatabase &database) { return QVariant(ChatRepository::restoreChat(database, chatId)); },
        this,
        [this, chatId](const CoreResult &result) {
            setMutating(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            const QVariantMap chat = result.value.toMap();
            removeArchivedChat(chatId);
            upsertActiveChat(chat);
            emit chatRestored(chat);
        }
    );
}

void ChatStore::deleteChat(const QString &chatId)
{
    if (m_mutating || m_mutatingAttachment || m_responding || m_assigningAgent || chatId.isEmpty()) {
        return;
    }

    CoreRuntime *core = CoreRuntime::active();

    if (!core) {
        setErrorMessage(coreUnavailableMessage());
        return;
    }

    clearError();
    setMutating(true);

    core->write(
        [chatId](CoreDatabase &database) { return ChatRepository::deleteChat(database, chatId); },
        this,
        [this, chatId](const CoreResult &result) {
            setMutating(false);

            if (!result.ok) {
                setErrorMessage(result.errorMessage);
                return;
            }

            const QString nextSelectedChatId = result.value.toString();
            const bool selectionChanged = m_selectedChatId == chatId;

            removeActiveChat(chatId);
            removeArchivedChat(chatId);

            if (selectionChanged) {
                setMessages({});
                setSelectedChatId(nextSelectedChatId);
                refreshSelectedMessages();
            }

            emit chatDeleted(chatId);
        }
    );
}

void ChatStore::clearError()
{
    setErrorMessage({});
}

void ChatStore::setChats(const QVariantList &chats)
{
    if (m_chats == chats) {
        return;
    }

    m_chats = chats;
    emit chatsChanged();
    emit selectedChatChanged();
}

void ChatStore::setArchivedChats(const QVariantList &chats)
{
    if (m_archivedChats == chats) {
        return;
    }

    m_archivedChats = chats;
    emit archivedChatsChanged();
}

void ChatStore::setSelectedChatId(const QString &chatId)
{
    if (m_selectedChatId == chatId) {
        return;
    }

    m_selectedChatId = chatId;
    m_runAssistantMessageIds.clear();
    m_editProposalsByRunId.clear();
    resetMessagePageState();
    clearInspectedContext();
    setAttachments({});
    setCompletionMetadata({}, {}, {});
    emit selectedChatIdChanged();
    emit selectedChatChanged();
    refreshSelectedAttachments();
}

void ChatStore::setMessages(const QVariantList &messages)
{
    const QVariantList enrichedMessages = messagesWithEditProposals(messages);

    if (m_messages == enrichedMessages) {
        return;
    }

    commitMessages(enrichedMessages);
}

void ChatStore::commitMessages(const QVariantList &enrichedMessages)
{
    m_messages = enrichedMessages;
    m_messageModel->sync(m_messages);
    emit messagesChanged();
}

void ChatStore::setAttachments(const QVariantList &attachments)
{
    if (m_attachments == attachments) {
        return;
    }

    m_attachments = attachments;
    emit attachmentsChanged();
}

void ChatStore::setLoadingChats(bool loading)
{
    if (m_loadingChats == loading) {
        return;
    }

    m_loadingChats = loading;
    emit loadingChatsChanged();
}

void ChatStore::setLoadingArchivedChats(bool loading)
{
    if (m_loadingArchivedChats == loading) {
        return;
    }

    m_loadingArchivedChats = loading;
    emit loadingArchivedChatsChanged();
}

void ChatStore::setLoadingMessages(bool loading)
{
    if (m_loadingMessages == loading) {
        return;
    }

    m_loadingMessages = loading;
    emit loadingMessagesChanged();
}

void ChatStore::setLoadingAttachments(bool loading)
{
    if (m_loadingAttachments == loading) {
        return;
    }

    m_loadingAttachments = loading;
    emit loadingAttachmentsChanged();
}

void ChatStore::setLoadingOlderMessages(bool loading)
{
    if (m_loadingOlderMessages == loading) {
        return;
    }

    m_loadingOlderMessages = loading;
    emit loadingOlderMessagesChanged();
}

void ChatStore::setHasOlderMessages(bool hasOlderMessages)
{
    if (m_hasOlderMessages == hasOlderMessages) {
        return;
    }

    m_hasOlderMessages = hasOlderMessages;
    emit hasOlderMessagesChanged();
}

void ChatStore::setResponding(bool responding)
{
    if (m_responding == responding) {
        return;
    }

    m_responding = responding;
    emit respondingChanged();
    if (!responding) {
        applyPendingChatUpdates();
    }
}

void ChatStore::setAssigningAgent(bool assigning)
{
    if (m_assigningAgent == assigning) {
        return;
    }

    m_assigningAgent = assigning;
    emit assigningAgentChanged();
    if (!assigning) {
        applyPendingChatUpdates();
    }
}

void ChatStore::setMutating(bool mutating)
{
    if (m_mutating == mutating) {
        return;
    }

    m_mutating = mutating;
    emit mutatingChanged();
    if (!mutating) {
        applyPendingChatUpdates();
    }
}

void ChatStore::setMutatingAttachment(bool mutating)
{
    if (m_mutatingAttachment == mutating) {
        return;
    }

    m_mutatingAttachment = mutating;
    emit mutatingAttachmentChanged();
    if (!mutating) {
        applyPendingChatUpdates();
    }
}

void ChatStore::setMutatingEditProposal(
    bool mutating,
    const QString &proposalId
)
{
    const QString nextProposalId = mutating ? proposalId : QString{};

    if (
        m_mutatingEditProposal == mutating
        && m_mutatingEditProposalId == nextProposalId
    ) {
        return;
    }

    m_mutatingEditProposal = mutating;
    m_mutatingEditProposalId = nextProposalId;
    emit mutatingEditProposalChanged();
}

void ChatStore::setLoadingContext(bool loading)
{
    if (m_loadingContext == loading) {
        return;
    }

    m_loadingContext = loading;
    emit loadingContextChanged();
}

void ChatStore::setContextErrorMessage(const QString &message)
{
    if (m_contextErrorMessage == message) {
        return;
    }

    m_contextErrorMessage = message;
    emit contextErrorMessageChanged();
}

void ChatStore::setInspectedContext(
    const QString &messageId,
    const QVariantMap &context
)
{
    if (m_inspectedMessageId == messageId && m_inspectedContext == context) {
        return;
    }

    m_inspectedMessageId = messageId;
    m_inspectedContext = context;
    emit inspectedContextChanged();
}

void ChatStore::setErrorMessage(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }

    m_errorMessage = message;
    emit errorMessageChanged();
}

void ChatStore::setCompletionMetadata(
    const QString &provider,
    const QString &model,
    const QVariantList &sources
)
{
    if (
        m_lastProvider == provider
        && m_lastModel == model
        && m_lastSources == sources
    ) {
        return;
    }

    m_lastProvider = provider;
    m_lastModel = model;
    m_lastSources = sources;
    emit completionMetadataChanged();
}

void ChatStore::setMessagePageState(bool hasMore, const QString &beforeMessageId)
{
    const bool usablePage = hasMore && !beforeMessageId.isEmpty();
    m_beforeMessageId = usablePage ? beforeMessageId : QString{};
    setHasOlderMessages(usablePage);
}

void ChatStore::resetMessagePageState()
{
    m_beforeMessageId.clear();
    setHasOlderMessages(false);
    setLoadingOlderMessages(false);
}

void ChatStore::promoteSelectedChat()
{
    if (m_selectedChatId.isEmpty()) {
        return;
    }

    for (qsizetype index = 0; index < m_chats.size(); ++index) {
        if (m_chats.at(index).toMap().value(QStringLiteral("id")).toString() != m_selectedChatId) {
            continue;
        }

        if (index == 0) {
            return;
        }

        QVariantList nextChats = m_chats;
        const QVariant selected = nextChats.takeAt(index);
        nextChats.prepend(selected);
        setChats(nextChats);
        return;
    }
}

void ChatStore::upsertActiveChat(const QVariantMap &chat)
{
    const QString chatId = chat.value(QStringLiteral("id")).toString();

    if (chatId.isEmpty()) {
        return;
    }

    QVariantList nextChats = withoutChat(m_chats, chatId);
    nextChats.prepend(chat);
    setChats(nextChats);
}

void ChatStore::upsertArchivedChat(const QVariantMap &chat)
{
    const QString chatId = chat.value(QStringLiteral("id")).toString();

    if (chatId.isEmpty()) {
        return;
    }

    QVariantList nextChats = withoutChat(m_archivedChats, chatId);
    nextChats.prepend(chat);
    setArchivedChats(nextChats);
}

void ChatStore::removeActiveChat(const QString &chatId)
{
    setChats(withoutChat(m_chats, chatId));
}

void ChatStore::removeArchivedChat(const QString &chatId)
{
    setArchivedChats(withoutChat(m_archivedChats, chatId));
}

void ChatStore::replaceChat(const QVariantMap &chat)
{
    const QString chatId = chat.value(QStringLiteral("id")).toString();

    if (chatId.isEmpty()) {
        return;
    }

    QVariantList nextChats = m_chats;

    for (qsizetype index = 0; index < nextChats.size(); ++index) {
        if (nextChats.at(index).toMap().value(QStringLiteral("id")).toString() != chatId) {
            continue;
        }

        nextChats[index] = chat;
        setChats(nextChats);
        return;
    }
}

void ChatStore::upsertAttachment(const QVariantMap &attachment)
{
    const QString attachmentId = attachment.value(QStringLiteral("id")).toString();

    if (attachmentId.isEmpty()) {
        return;
    }

    QVariantList nextAttachments;
    nextAttachments.reserve(m_attachments.size() + 1);

    bool replaced = false;

    for (const QVariant &value : m_attachments) {
        if (value.toMap().value(QStringLiteral("id")).toString() == attachmentId) {
            nextAttachments.append(attachment);
            replaced = true;
        } else {
            nextAttachments.append(value);
        }
    }

    if (!replaced) {
        nextAttachments.append(attachment);
    }

    setAttachments(nextAttachments);
}

void ChatStore::removeAttachmentFromList(const QString &attachmentId)
{
    setAttachments(withoutAttachment(m_attachments, attachmentId));
}

bool ChatStore::containsChat(const QString &chatId) const
{
    if (chatId.isEmpty()) {
        return false;
    }

    for (const QVariant &value : m_chats) {
        if (value.toMap().value(QStringLiteral("id")).toString() == chatId) {
            return true;
        }
    }

    return false;
}
