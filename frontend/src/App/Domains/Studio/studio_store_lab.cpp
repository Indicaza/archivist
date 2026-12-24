// StudioStore: trying the draft out. Private conversations with one agent,
// test runs, the spending the person allowed, and what is active right now.

#include "studio_store.h"

#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Studio/studio_repository.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"

#include <QDateTime>

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const int kMaxRunsPerRequest = 8;

Map reply(bool ok, const QString &code = {}, const QString &message = {})
{
    Map out{{QStringLiteral("ok"), ok}};
    if (!code.isEmpty()) {
        out.insert(QStringLiteral("code"), code);
    }
    if (!message.isEmpty()) {
        out.insert(QStringLiteral("message"), message);
    }
    return out;
}

// The definitions of the saved Agents a document's members are bound to,
// read from this profile: the version a member is locked to, else the
// current one. A missing or archived Agent is left out, so the lab refuses
// the run (HARNESS_BINDING) before anything is sent.
Map snapshotsFor(CoreDatabase &database, const Map &document)
{
    Map out;
    for (const QVariant &item : document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("members")).toList()) {
        const Map member = item.toMap();
        const QString agentId = member.value(QStringLiteral("agentId")).toString();
        if (agentId.isEmpty() || out.contains(agentId)) {
            continue;
        }
        const auto agent = AgentRepository::agentById(database, agentId);
        if (!agent || !agent->value(QStringLiteral("archivedAt")).toString().isEmpty()) {
            continue;
        }
        const QVariant locked = member.value(QStringLiteral("agentVersion"));
        if (!locked.isValid() || locked.isNull()) {
            out.insert(agentId, AgentPortable::definition(*agent));
            continue;
        }
        for (const QVariant &version : AgentVersions::history(database, agentId)) {
            if (version.toMap().value(QStringLiteral("version")).toInt() == locked.toInt()) {
                out.insert(agentId, version.toMap().value(QStringLiteral("definition")));
            }
        }
    }
    return out;
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

Map message(const QString &id, const QString &role, const QString &text, const QString &status, const QString &runId = {}, const Map &details = {})
{
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("role"), role},
        {QStringLiteral("text"), text},
        {QStringLiteral("status"), status},
        {QStringLiteral("runId"), runId},
        {QStringLiteral("details"), details},
        {QStringLiteral("createdAt"), nowIso()},
    };
}
}

// --- Spending ---------------------------------------------------------------

QVariantMap StudioStore::spending() const
{
    return {
        {QStringLiteral("allowed"), m_spendingAllowed},
        {QStringLiteral("limitMicros"), m_spendLimitMicros},
        {QStringLiteral("spentMicros"), m_spentMicros},
        {QStringLiteral("reservedMicros"), m_reservedMicros},
        {QStringLiteral("remainingMicros"), m_spendingAllowed ? qMax<qint64>(0, m_spendLimitMicros - m_spentMicros - m_reservedMicros) : 0},
    };
}

void StudioStore::authorizeSpending(double dollars)
{
    if (!(dollars > 0) || dollars > 1000) {
        return;
    }
    m_spendingAllowed = true;
    // A new limit starts a new allowance: what was spent under the old one
    // is not counted against it.
    m_spendLimitMicros = qint64(dollars * 1'000'000.0 + 0.5);
    m_spentMicros = 0;
    emit spendingChanged();
    LiveEvents::marker(QStringLiteral("studio"), QStringLiteral("spending.allowed"), {{QStringLiteral("limitMicros"), m_spendLimitMicros}});
}

void StudioStore::revokeSpending()
{
    m_spendingAllowed = false;
    m_spendLimitMicros = 0;
    emit spendingChanged();
}

QVariantMap StudioStore::costProfile() const
{
    CoreRuntime *core = CoreRuntime::active();
    Map snapshots;
    if (core) {
        try {
            snapshots = snapshotsFor(core->reader(), m_document);
        } catch (const std::exception &) {
        }
    }
    return StudioLabPlan::costProfile(m_document, snapshots);
}

// --- Runs -------------------------------------------------------------------

int StudioStore::activeRunCount() const
{
    int count = 0;
    for (auto run = m_liveRuns.constBegin(); run != m_liveRuns.constEnd(); ++run) {
        count += run.value().value(QStringLiteral("kind")).toString() == QStringLiteral("test") ? 1 : 0;
    }
    return count;
}

void StudioStore::refreshRuns()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !isOpen()) {
        return;
    }
    const QString id = m_draftId;
    // Read now: a result delivered later would replace runs started in between.
    try {
        m_runs = StudioRepository::runs(core->reader(), id, QStringLiteral("test"));
    } catch (const std::exception &) {
        m_runs.clear();
    }
    emit runsChanged();
}

QVariantMap StudioStore::run(const QString &runId) const
{
    for (const QVariant &item : m_runs) {
        if (item.toMap().value(QStringLiteral("id")).toString() == runId) {
            return item.toMap();
        }
    }
    return {};
}

QVariantMap StudioStore::startRun(const QString &kind, const QString &memberId, const QString &label, const QString &groupId, const QString &objective,
                                  const QVariantMap &document, int timeoutSeconds, qint64 capMicros)
{
    if (!m_started) {
        return reply(false, QStringLiteral("LAB_UNAVAILABLE"), QStringLiteral("The Studio lab isn't running."));
    }
    // Bound members run their saved Agent; read it now, so the run tries
    // exactly what was saved when it started.
    Map snapshots;
    if (CoreRuntime *core = CoreRuntime::active()) {
        try {
            snapshots = snapshotsFor(core->reader(), document);
        } catch (const std::exception &) {
        }
    }
    const Map profile = StudioLabPlan::costProfile(document, snapshots);
    const bool paid = profile.value(QStringLiteral("paid")).toBool();
    StudioLabPlan::Authorization authorization;
    if (paid) {
        const qint64 remaining = m_spendingAllowed ? qMax<qint64>(0, m_spendLimitMicros - m_spentMicros - m_reservedMicros) : 0;
        authorization.paid = m_spendingAllowed;
        authorization.maxSpendMicros = capMicros > 0 ? qMin(capMicros, remaining) : remaining;
        if (m_spendingAllowed && authorization.maxSpendMicros <= 0) {
            Map out = reply(false, QStringLiteral("SPENDING_LIMIT_REACHED"),
                            QStringLiteral("The spending limit you set for this session is used up. Nothing was sent. Raise it in the Studio to continue."));
            out.insert(QStringLiteral("spending"), spending());
            return out;
        }
    }
    Map refusal;
    const auto allowed = StudioLabPlan::authorized(document, authorization, &refusal, snapshots);
    if (!allowed) {
        Map out = reply(false, refusal.value(QStringLiteral("code")).toString(), refusal.value(QStringLiteral("message")).toString());
        out.insert(QStringLiteral("cost"), profile);
        return out;
    }
    const QString runId = CoreValues::newId();
    const Map models = profile.value(QStringLiteral("models")).toMap();
    const Map authorizationRecord{{QStringLiteral("paid"), paid && authorization.paid}, {QStringLiteral("maxSpendMicros"), paid ? authorization.maxSpendMicros : 0}};
    const Map input{
        {QStringLiteral("id"), runId},
        {QStringLiteral("draftId"), m_draftId},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("groupId"), groupId},
        {QStringLiteral("label"), label},
        {QStringLiteral("memberId"), memberId},
        {QStringLiteral("objective"), objective},
        {QStringLiteral("document"), document},
        {QStringLiteral("models"), models},
        {QStringLiteral("authorization"), authorizationRecord},
    };
    write([input, runId](CoreDatabase &database) {
        StudioRepository::createRun(database, input);
        StudioRepository::markRunStarted(database, runId);
        return QVariant();
    });
    if (paid) {
        m_reservedMicros += authorization.maxSpendMicros;
        emit spendingChanged();
    }
    m_liveRuns.insert(runId, Map{
        {QStringLiteral("kind"), kind},
        {QStringLiteral("memberId"), memberId},
        {QStringLiteral("draftId"), m_draftId},
        {QStringLiteral("reservedMicros"), paid ? authorization.maxSpendMicros : 0},
        {QStringLiteral("span"), qulonglong(LiveEvents::begin(QStringLiteral("studio"), kind == QStringLiteral("talk") ? QStringLiteral("talk") : QStringLiteral("test"),
                                                                {{QStringLiteral("agents"), StudioDocument::memberIds(document).size()}, {QStringLiteral("paid"), paid}}, 0))},
    });
    if (kind == QStringLiteral("test")) {
        m_runs.prepend(Map{
            {QStringLiteral("id"), runId},
            {QStringLiteral("draftId"), m_draftId},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("groupId"), groupId},
            {QStringLiteral("label"), label},
            {QStringLiteral("objective"), objective},
            {QStringLiteral("draftRevision"), m_revision},
            {QStringLiteral("savedVersion"), StudioDocument::definitionHash(document) == m_savedHash ? m_savedVersion : 0},
            {QStringLiteral("definitionHash"), StudioDocument::definitionHash(document)},
            {QStringLiteral("models"), models},
            {QStringLiteral("authorization"), authorizationRecord},
            {QStringLiteral("status"), QStringLiteral("running")},
            {QStringLiteral("result"), Map{}},
            {QStringLiteral("createdAt"), nowIso()},
            {QStringLiteral("startedAt"), nowIso()},
        });
        emit runsChanged();
    }
    StudioLab::Request request;
    request.runId = runId;
    request.kind = kind;
    request.document = document;
    request.authorization = authorization;
    request.snapshots = snapshots;
    request.fixtures = document.value(QStringLiteral("fixtures")).toMap();
    request.timeoutSeconds = timeoutSeconds > 0 ? timeoutSeconds : 300;
    m_lab.start(request);
    Map out = reply(true);
    out.insert(QStringLiteral("runId"), runId);
    return out;
}

QVariantMap StudioStore::startTest(const QString &objective, const QVariantMap &options)
{
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    if (objective.trimmed().isEmpty()) {
        return reply(false, QStringLiteral("INVALID_RUN"), QStringLiteral("Say what the swarm should do in this test."));
    }
    const int repeats = qBound(1, options.value(QStringLiteral("repeats"), 1).toInt(), 5);
    QList<QPair<QString, Map>> candidates;
    const Map compare = options.value(QStringLiteral("compare")).toMap();
    if (compare.isEmpty()) {
        candidates.append({QString(), m_document});
    } else {
        const QString target = compare.value(QStringLiteral("target")).toString();
        const QStringList names = compare.value(QStringLiteral("names")).toStringList();
        if (names.size() < 2) {
            return reply(false, QStringLiteral("INVALID_RUN"), QStringLiteral("Comparing needs at least two variants."));
        }
        for (const QString &name : names) {
            // Each candidate is a copy of the draft with one variant in use;
            // the draft itself doesn't change.
            const StudioCommands::Result used = StudioCommands::apply(m_document, {{QStringLiteral("op"), QStringLiteral("variant.use")}, {QStringLiteral("target"), target}, {QStringLiteral("name"), name}});
            if (!used.ok && used.code != QStringLiteral("NO_CHANGE")) {
                return reply(false, used.code, used.message);
            }
            candidates.append({name, used.ok ? used.document : m_document});
        }
    }
    const int total = int(candidates.size()) * repeats;
    if (total > kMaxRunsPerRequest) {
        return reply(false, QStringLiteral("INVALID_RUN"), QStringLiteral("That is %1 runs at once; the Studio starts at most %2.").arg(total).arg(kMaxRunsPerRequest));
    }
    const qint64 remaining = m_spendingAllowed ? qMax<qint64>(0, m_spendLimitMicros - m_spentMicros - m_reservedMicros) : 0;
    const qint64 share = remaining / total;
    const QString groupId = total > 1 ? CoreValues::newId() : QString();
    const Map assignment = StudioLabPlan::testObjective(objective.trimmed());
    QStringList runIds;
    for (const auto &candidate : candidates) {
        for (int repeat = 0; repeat < repeats; ++repeat) {
            QString label = candidate.first;
            if (repeats > 1) {
                label = label.isEmpty() ? QStringLiteral("Run %1").arg(repeat + 1) : QStringLiteral("%1 · run %2").arg(label).arg(repeat + 1);
            }
            const Map started = startRun(QStringLiteral("test"), QString(), label, groupId, objective.trimmed(),
                                         StudioLabPlan::withObjective(candidate.second, assignment), options.value(QStringLiteral("timeoutSeconds")).toInt(), share);
            if (!started.value(QStringLiteral("ok")).toBool()) {
                // Nothing was sent for this one; the ones already started go on.
                Map out = started;
                out.insert(QStringLiteral("runIds"), runIds);
                return out;
            }
            runIds.append(started.value(QStringLiteral("runId")).toString());
        }
    }
    Map out = reply(true);
    out.insert(QStringLiteral("runIds"), runIds);
    out.insert(QStringLiteral("groupId"), groupId);
    return out;
}

void StudioStore::cancelRun(const QString &runId)
{
    if (!m_liveRuns.contains(runId)) {
        return;
    }
    write([runId](CoreDatabase &database) {
        StudioRepository::requestCancel(database, runId);
        return QVariant();
    });
    m_lab.cancel(runId);
}

void StudioStore::onLabProgress(const QString &runId, const QVariantMap &event)
{
    auto live = m_liveRuns.find(runId);
    if (live == m_liveRuns.end()) {
        return;
    }
    Map tasks = live->value(QStringLiteral("tasks")).toMap();
    tasks.insert(event.value(QStringLiteral("taskId")).toString(), event);
    live->insert(QStringLiteral("tasks"), tasks);
    recomputeActivity();
}

// What is lit on the canvas: only agents with a task running right now, and
// only the relationships that task arrived along. Derived from the runner's
// own task events, never from a timer.
void StudioStore::recomputeActivity()
{
    Map activity;
    Map traffic;
    for (auto live = m_liveRuns.constBegin(); live != m_liveRuns.constEnd(); ++live) {
        if (live.value().value(QStringLiteral("draftId")).toString() != m_draftId) {
            continue;
        }
        const Map tasks = live.value().value(QStringLiteral("tasks")).toMap();
        for (auto entry = tasks.constBegin(); entry != tasks.constEnd(); ++entry) {
            const Map task = entry.value().toMap();
            const QString status = task.value(QStringLiteral("status")).toString();
            const QString member = task.value(QStringLiteral("memberId")).toString();
            if (member.isEmpty() || (status != QStringLiteral("running") && status != QStringLiteral("reviewing"))) {
                continue;
            }
            activity.insert(member, status);
            const QString parentMember = tasks.value(task.value(QStringLiteral("parentTaskId")).toString()).toMap().value(QStringLiteral("memberId")).toString();
            if (parentMember.isEmpty() || status != QStringLiteral("running")) {
                continue;
            }
            for (const QString &candidate : {QStringLiteral("%1->%2:delegates").arg(parentMember, member), QStringLiteral("%1->%2:reviews").arg(member, parentMember)}) {
                if (!m_edges.byId(candidate).isEmpty()) {
                    traffic.insert(candidate, true);
                }
            }
        }
    }
    if (activity != m_activity || traffic != m_traffic) {
        m_activity = activity;
        m_traffic = traffic;
        emit activityChanged();
    }
}

void StudioStore::onLabFinished(const QString &runId, const QString &status, const QVariantMap &result, const QString &code, const QString &errorMessage)
{
    const Map live = m_liveRuns.take(runId);
    if (live.isEmpty()) {
        return;
    }
    const qint64 cost = result.value(QStringLiteral("usage")).toMap().value(QStringLiteral("costMicros")).toLongLong();
    m_reservedMicros = qMax<qint64>(0, m_reservedMicros - live.value(QStringLiteral("reservedMicros")).toLongLong());
    m_spentMicros += cost;
    emit spendingChanged();
    LiveEvents::end(live.value(QStringLiteral("span")).toULongLong(), status == QStringLiteral("completed") ? 1 : 0,
                    {{QStringLiteral("status"), status},
                     {QStringLiteral("costMicros"), cost},
                     {QStringLiteral("tasks"), result.value(QStringLiteral("tasks")).toList().size()},
                     {QStringLiteral("tools"), result.value(QStringLiteral("tools")).toList().size()},
                     {QStringLiteral("errorCode"), code}});
    write([runId, status, result, code, errorMessage](CoreDatabase &database) {
        StudioRepository::finishRun(database, runId, status, result, code, errorMessage);
        return QVariant();
    });

    if (live.value(QStringLiteral("kind")).toString() == QStringLiteral("talk")) {
        const QString member = live.value(QStringLiteral("memberId")).toString();
        const QString messageId = live.value(QStringLiteral("messageId")).toString();
        const bool ok = status == QStringLiteral("completed");
        const QString reply = ok ? result.value(QStringLiteral("outcome")).toMap().value(QStringLiteral("summary")).toString()
            : status == QStringLiteral("cancelled") ? QStringLiteral("Stopped.")
            : errorMessage.isEmpty() ? QStringLiteral("The reply didn't arrive.") : errorMessage;
        const QString messageStatus = ok ? QStringLiteral("completed") : status == QStringLiteral("cancelled") ? QStringLiteral("cancelled") : QStringLiteral("failed");
        Map details = live.value(QStringLiteral("details")).toMap();
        details.insert(QStringLiteral("usage"), result.value(QStringLiteral("usage")));
        details.insert(QStringLiteral("latencyMs"), result.value(QStringLiteral("latencyMs")));
        details.insert(QStringLiteral("errorCode"), code);
        const QString uid = live.value(QStringLiteral("memberUid")).toString();
        if (live.value(QStringLiteral("draftId")).toString() == m_draftId && m_conversationCache.contains(uid)) {
            Map cached = m_conversationCache.value(uid);
            List messages = cached.value(QStringLiteral("messages")).toList();
            for (QVariant &item : messages) {
                Map entry = item.toMap();
                if (entry.value(QStringLiteral("id")).toString() == messageId) {
                    entry.insert(QStringLiteral("text"), reply);
                    entry.insert(QStringLiteral("status"), messageStatus);
                    entry.insert(QStringLiteral("details"), details);
                    item = entry;
                }
            }
            cached.insert(QStringLiteral("messages"), messages);
            m_conversationCache.insert(uid, cached);
            if (StudioCommands::identityOf(m_document, m_talkTarget) == uid) {
                m_talkMessages = messages;
                emit talkMessagesChanged();
            }
        }
        write([messageId, reply, messageStatus, details](CoreDatabase &database) {
            StudioRepository::updateMessage(database, messageId, reply, messageStatus, details);
            return QVariant();
        });
    } else {
        for (QVariant &item : m_runs) {
            Map entry = item.toMap();
            if (entry.value(QStringLiteral("id")).toString() == runId) {
                entry.insert(QStringLiteral("status"), status);
                entry.insert(QStringLiteral("result"), result);
                entry.insert(QStringLiteral("errorCode"), code);
                entry.insert(QStringLiteral("errorMessage"), errorMessage);
                entry.insert(QStringLiteral("completedAt"), nowIso());
                item = entry;
            }
        }
        emit runsChanged();
    }
    recomputeActivity();
    emit runFinished(runId, status);
}

// --- Talking to one agent ---------------------------------------------------

QVariantMap StudioStore::talkAgent() const
{
    return m_talkTarget.isEmpty() ? Map() : m_nodes.byId(m_talkTarget);
}

bool StudioStore::talkBusy() const
{
    for (const QVariant &item : m_talkMessages) {
        if (item.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("pending")) {
            return true;
        }
    }
    return false;
}

void StudioStore::loadConversation()
{
    m_talkMessages.clear();
    m_conversationId.clear();
    if (m_talkTarget.isEmpty()) {
        return;
    }
    // Conversations belong to the agent's identity, not its handle.
    const QString uid = StudioCommands::identityOf(m_document, m_talkTarget);
    if (uid.isEmpty()) {
        return;
    }
    if (!m_conversationCache.contains(uid)) {
        Map cached;
        CoreRuntime *core = CoreRuntime::active();
        const QString draftId = m_draftId;
        const QString member = m_talkTarget;
        if (core) {
            // Read now, on the UI thread's own connection: CoreRuntime::read
            // delivers its result later, after this function has returned.
            try {
                const List found = StudioRepository::conversations(core->reader(), draftId, uid);
                if (!found.isEmpty()) {
                    const QString id = found.first().toMap().value(QStringLiteral("id")).toString();
                    cached = Map{{QStringLiteral("conversationId"), id}, {QStringLiteral("messages"), StudioRepository::messages(core->reader(), id)}};
                }
            } catch (const std::exception &) {
                cached.clear();
            }
        }
        if (cached.isEmpty()) {
            const QString id = CoreValues::newId();
            cached = Map{{QStringLiteral("conversationId"), id}, {QStringLiteral("messages"), List{}}};
            write([draftId, member, uid, id](CoreDatabase &database) {
                StudioRepository::newConversation(database, draftId, member, uid, id);
                return QVariant();
            });
        }
        m_conversationCache.insert(uid, cached);
    }
    const Map cached = m_conversationCache.value(uid);
    m_conversationId = cached.value(QStringLiteral("conversationId")).toString();
    m_talkMessages = cached.value(QStringLiteral("messages")).toList();
}

void StudioStore::talkTo(const QString &memberId)
{
    const QString target = !memberId.isEmpty() && !StudioDocument::member(m_document, memberId).isEmpty() ? memberId : QString();
    if (target == m_talkTarget) {
        return;
    }
    m_talkTarget = target;
    loadConversation();
    emit talkChanged();
    emit talkMessagesChanged();
}

void StudioStore::newAgentConversation()
{
    if (m_talkTarget.isEmpty() || talkBusy()) {
        return;
    }
    const QString id = CoreValues::newId();
    const QString draftId = m_draftId;
    const QString member = m_talkTarget;
    const QString uid = StudioCommands::identityOf(m_document, member);
    if (uid.isEmpty()) {
        return;
    }
    write([draftId, member, uid, id](CoreDatabase &database) {
        StudioRepository::newConversation(database, draftId, member, uid, id);
        return QVariant();
    });
    m_conversationCache.insert(uid, Map{{QStringLiteral("conversationId"), id}, {QStringLiteral("messages"), List{}}});
    m_conversationId = id;
    m_talkMessages.clear();
    emit talkMessagesChanged();
}

void StudioStore::stopAgentReply()
{
    for (const QVariant &item : m_talkMessages) {
        const Map entry = item.toMap();
        if (entry.value(QStringLiteral("status")).toString() == QStringLiteral("pending")) {
            cancelRun(entry.value(QStringLiteral("runId")).toString());
        }
    }
}

QVariantMap StudioStore::sendToAgent(const QString &text)
{
    const QString said = text.trimmed();
    if (!isOpen() || m_talkTarget.isEmpty()) {
        return reply(false, QStringLiteral("NO_AGENT"), QStringLiteral("Choose an agent to talk to first."));
    }
    if (said.isEmpty()) {
        return reply(false, QStringLiteral("INVALID_RUN"), QStringLiteral("Write a message first."));
    }
    if (talkBusy()) {
        return reply(false, QStringLiteral("BUSY"), QStringLiteral("Wait for the reply, or stop it, before sending another message."));
    }
    const QString member = m_talkTarget;
    const Map node = m_nodes.byId(member);
    // Only this agent, and only this conversation's own turns.
    const Map solo = StudioLabPlan::soloDocument(m_document, member);
    const Map document = StudioLabPlan::withObjective(solo, StudioLabPlan::talkObjective(node.value(QStringLiteral("name")).toString(), m_talkMessages, said));
    const Map started = startRun(QStringLiteral("talk"), member, QString(), QString(), said, document, 180, 0);
    if (!started.value(QStringLiteral("ok")).toBool()) {
        return started;
    }
    const QString runId = started.value(QStringLiteral("runId")).toString();
    const QString userId = CoreValues::newId();
    const QString agentId = CoreValues::newId();
    QString variant;
    for (const QVariant &item : StudioDocument::variantsOf(m_document, member, QStringLiteral("personality"))) {
        if (item.toMap().value(QStringLiteral("active")).toBool()) {
            variant = item.toMap().value(QStringLiteral("name")).toString();
        }
    }
    const Map details{
        {QStringLiteral("definitionHash"), m_definitionHash},
        {QStringLiteral("revision"), m_revision},
        {QStringLiteral("variant"), variant},
        {QStringLiteral("model"), QStringLiteral("%1/%2").arg(node.value(QStringLiteral("provider")).toString(), node.value(QStringLiteral("model")).toString())},
    };
    m_talkMessages.append(message(userId, QStringLiteral("user"), said, QStringLiteral("completed")));
    m_talkMessages.append(message(agentId, QStringLiteral("agent"), QString(), QStringLiteral("pending"), runId, details));
    const QString uid = StudioCommands::identityOf(m_document, member);
    Map cached = m_conversationCache.value(uid);
    cached.insert(QStringLiteral("messages"), m_talkMessages);
    m_conversationCache.insert(uid, cached);
    Map live = m_liveRuns.value(runId);
    live.insert(QStringLiteral("memberUid"), uid);
    live.insert(QStringLiteral("messageId"), agentId);
    live.insert(QStringLiteral("details"), details);
    m_liveRuns.insert(runId, live);
    const QString conversationId = m_conversationId;
    write([conversationId, userId, agentId, said, runId, details](CoreDatabase &database) {
        StudioRepository::appendMessage(database, conversationId, QStringLiteral("user"), said, QStringLiteral("completed"), {}, {}, userId);
        StudioRepository::appendMessage(database, conversationId, QStringLiteral("agent"), QString(), QStringLiteral("pending"), runId, details, agentId);
        return QVariant();
    });
    emit talkMessagesChanged();
    Map out = reply(true);
    out.insert(QStringLiteral("runId"), runId);
    return out;
}
