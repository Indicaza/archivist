#include "agent_draft_store.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Agents/agent_behavior.h"
#include "Core/Domains/Agents/agent_commands.h"
#include "Core/Domains/Agents/agent_defaults.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_starters.h"
#include "Core/Domains/Agents/personality_extensions.h"
#include "Core/Domains/Orchestration/agent_draft_tool.h"
#include "Core/Domains/Studio/studio_yaml.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"

#include <QDateTime>
#include <QDir>

namespace
{
using Map = QVariantMap;
using List = QVariantList;

// Typing in one field within this long is one undo step.
const qint64 kCoalesceMs = 1500;
const int kUndoLimit = 200;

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

QStringList yamlOrder()
{
    return {
        QStringLiteral("name"), QStringLiteral("role"), QStringLiteral("personality"), QStringLiteral("text"), QStringLiteral("extensions"),
        QStringLiteral("enabled"), QStringLiteral("version"), QStringLiteral("traits"), QStringLiteral("instructions"),
        QStringLiteral("generation"), QStringLiteral("provider"), QStringLiteral("model"), QStringLiteral("temperature"),
        QStringLiteral("maxOutputTokens"), QStringLiteral("topP"), QStringLiteral("context"), QStringLiteral("policy"),
        QStringLiteral("permissions"),
    };
}

// A definition in the one shape drafts use, or the blank one.
Map normalized(const Map &definition)
{
    const AgentCommands::Result result = AgentCommands::normalizeDefinition(definition);
    return result.ok ? result.definition : definition;
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}
}

AgentDraftStore::AgentDraftStore(QObject *parent)
    : QObject(parent)
{
    connect(&m_lab, &StudioLab::finished, this, &AgentDraftStore::onTrialFinished);
}

AgentDraftStore::~AgentDraftStore()
{
    shutdown();
}

void AgentDraftStore::start(const QString &databasePath, const QString &dataLocation)
{
    // The Studio's lab folder: the Studio clears what a crash left there.
    m_lab.configure(QDir(dataLocation).filePath(QStringLiteral("studio-lab")), databasePath);
    m_labStarted = true;
}

void AgentDraftStore::shutdown()
{
    if (m_labStarted) {
        m_labStarted = false;
        m_lab.shutdown();
    }
}

void AgentDraftStore::setLabModelFactory(StudioLab::ModelFactory factory)
{
    m_lab.setModelFactory(std::move(factory));
}

// --- State ------------------------------------------------------------------

bool AgentDraftStore::dirty() const
{
    return isOpen() && (m_agentId.isEmpty() || !AgentCommands::changedPaths(m_saved, m_definition).isEmpty());
}

QStringList AgentDraftStore::changedPaths() const
{
    return isOpen() ? AgentCommands::changedPaths(m_saved, m_definition) : QStringList();
}

QString AgentDraftStore::undoText() const
{
    return m_undo.isEmpty() ? QString() : m_undo.last().summary;
}

QString AgentDraftStore::redoText() const
{
    return m_redo.isEmpty() ? QString() : m_redo.last().summary;
}

QVariantMap AgentDraftStore::compiled() const
{
    return isOpen() ? AgentBehavior::preview(m_definition) : Map();
}

QVariantMap AgentDraftStore::previewOf(const QVariantMap &definition) const
{
    return AgentBehavior::preview(definition);
}

QVariantList AgentDraftStore::extensions() const
{
    return PersonalityExtensions::catalog();
}

QVariantList AgentDraftStore::starters() const
{
    return AgentStarters::catalog();
}

void AgentDraftStore::setError(const QString &message)
{
    if (m_errorMessage != message) {
        m_errorMessage = message;
        emit errorMessageChanged();
    }
}

void AgentDraftStore::clearError()
{
    setError({});
}

void AgentDraftStore::setConflict(const QVariantMap &conflict)
{
    if (m_conflict != conflict) {
        m_conflict = conflict;
        emit conflictChanged();
    }
}

void AgentDraftStore::setDefinition(const QVariantMap &definition)
{
    m_definition = definition;
    ++m_revision;
    const AgentCommands::Result check = AgentCommands::normalizeDefinition(definition);
    m_problem = check.ok ? QString() : check.message;
    emit definitionChanged();
}

// --- Opening ----------------------------------------------------------------

QVariantMap AgentDraftStore::begin(const QVariantMap &definition, const QVariantMap &saved, const QString &agentId, const QString &updatedAt,
                                   const QString &chatId, bool builtIn, const QVariantMap &legacy)
{
    if (dirty() && !(m_agentId == agentId && !agentId.isEmpty())) {
        const QString message = QStringLiteral("%1 has unsaved changes. Save or discard them before opening another Agent.").arg(m_definition.value(QStringLiteral("name")).toString());
        setError(message);
        return reply(false, QStringLiteral("UNSAVED"), message);
    }
    // A spending limit is for the Agent it was set for: opening another
    // (or a new one) starts without one, and stops a try still running.
    if (agentId.isEmpty() || agentId != m_agentId) {
        stopTrial();
        m_trialRunId.clear();
        m_spendingAllowed = false;
        m_spendLimitMicros = 0;
        m_spentMicros = 0;
        m_reservedMicros = 0;
    }
    m_draftId = CoreValues::newId();
    m_starterId.clear();
    m_agentId = agentId;
    m_updatedAt = updatedAt;
    m_chatId = chatId;
    m_builtIn = builtIn;
    m_archived = false;
    m_legacy = legacy;
    m_saved = saved;
    m_undo.clear();
    m_redo.clear();
    m_lastChange.clear();
    m_trialMessages.clear();
    setConflict({});
    setError({});
    emit trialChanged();
    emit openChanged();
    setDefinition(definition);
    Map out = reply(true);
    out.insert(QStringLiteral("draftId"), m_draftId);
    return out;
}

QVariantMap AgentDraftStore::openAgent(const QString &agentId, const QString &chatId)
{
    // The same Agent, already open: keep its edits (the Studio and the
    // Workbench share them).
    if (isOpen() && m_agentId == agentId && !agentId.isEmpty()) {
        if (!chatId.isEmpty()) {
            setChat(chatId);
        }
        Map out = reply(true);
        out.insert(QStringLiteral("draftId"), m_draftId);
        return out;
    }
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return reply(false, QStringLiteral("UNAVAILABLE"), QStringLiteral("Archivist's data layer is not running."));
    }
    std::optional<QVariantMap> agent;
    try {
        agent = AgentRepository::agentById(core->reader(), agentId);
    } catch (const std::exception &) {
        agent.reset();
    }
    if (!agent) {
        return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("That Agent doesn't exist any more."));
    }
    const Map definition = normalized(AgentPortable::definition(*agent));
    Map out = begin(definition, definition, agentId, agent->value(QStringLiteral("updatedAt")).toString(), chatId,
                    agent->value(QStringLiteral("isBuiltIn")).toBool(), agent->value(QStringLiteral("legacy")).toMap());
    if (out.value(QStringLiteral("ok")).toBool() && !agent->value(QStringLiteral("archivedAt")).toString().isEmpty()) {
        m_archived = true;
        emit openChanged();
    }
    return out;
}

QVariantMap AgentDraftStore::openNew(const QString &starterId, const QString &chatId)
{
    const Map definition = normalized(AgentStarters::definition(starterId));
    Map out = begin(definition, definition, {}, {}, chatId, false, {});
    if (out.value(QStringLiteral("ok")).toBool()) {
        m_starterId = starterId.isEmpty() ? QStringLiteral("blank") : starterId;
        emit openChanged();
    }
    return out;
}

QVariantMap AgentDraftStore::openProposal(const QString &executionId, const QString &chatId)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return reply(false, QStringLiteral("UNAVAILABLE"), QStringLiteral("Archivist's data layer is not running."));
    }
    std::optional<QVariantMap> proposal;
    try {
        proposal = AgentDraftTool::draftFromExecution(core->reader(), executionId);
    } catch (const std::exception &) {
        proposal.reset();
    }
    if (!proposal) {
        return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("That draft isn't available any more."));
    }
    return openDefinition(*proposal, chatId);
}

QVariantMap AgentDraftStore::openDefinition(const QVariantMap &definition, const QString &chatId)
{
    const AgentCommands::Result check = AgentCommands::normalizeDefinition(definition);
    if (!check.ok) {
        return reply(false, check.code, check.message);
    }
    // A proposal starts from the blank Agent, so everything it brings is an
    // unsaved change the person reviews.
    return begin(check.definition, AgentCommands::blankDefinition(check.definition.value(QStringLiteral("name")).toString()), {}, {}, chatId, false, {});
}

QVariantMap AgentDraftStore::close(bool discard)
{
    if (!isOpen()) {
        return reply(true);
    }
    if (dirty() && !discard) {
        return reply(false, QStringLiteral("UNSAVED"), QStringLiteral("There are unsaved changes."));
    }
    stopTrial();
    m_draftId.clear();
    m_agentId.clear();
    m_chatId.clear();
    m_definition.clear();
    m_saved.clear();
    m_legacy.clear();
    m_undo.clear();
    m_redo.clear();
    m_lastChange.clear();
    m_trialMessages.clear();
    m_problem.clear();
    setConflict({});
    emit trialChanged();
    emit openChanged();
    emit definitionChanged();
    return reply(true);
}

void AgentDraftStore::setChat(const QString &chatId)
{
    if (m_chatId != chatId && isOpen()) {
        m_chatId = chatId;
        emit openChanged();
    }
}

// --- Editing ----------------------------------------------------------------

QVariantMap AgentDraftStore::applyFrom(const QVariantList &commands, const QString &source)
{
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Agent is open in the editor."));
    }
    if (m_archived) {
        return reply(false, QStringLiteral("ARCHIVED"), QStringLiteral("Restore this Agent to change it."));
    }
    const AgentCommands::Result result = AgentCommands::applyAll(m_definition, commands);
    if (!result.ok) {
        Map out = reply(result.code == QStringLiteral("NO_CHANGE"), result.code, result.message);
        out.insert(QStringLiteral("revision"), m_revision);
        return out;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Typing into one field is one step, not one per keystroke.
    const bool coalesce = !m_undo.isEmpty() && m_redo.isEmpty() && m_undo.last().source == source && m_undo.last().touched == result.touched
        && result.touched.size() == 1 && now - m_undo.last().at < kCoalesceMs && commands.size() == 1
        && commands.first().toMap().value(QStringLiteral("op")).toString() == QStringLiteral("agent.set");
    if (coalesce) {
        m_undo.last().at = now;
    } else {
        m_undo.append({m_definition, result.summary, source, result.touched, now});
        while (m_undo.size() > kUndoLimit) {
            m_undo.removeFirst();
        }
    }
    m_redo.clear();
    m_lastChange = Map{{QStringLiteral("summary"), result.summary}, {QStringLiteral("source"), source}, {QStringLiteral("at"), nowIso()}};
    setDefinition(result.definition);
    Map out = reply(true);
    out.insert(QStringLiteral("revision"), m_revision);
    out.insert(QStringLiteral("summary"), result.summary);
    out.insert(QStringLiteral("touched"), result.touched);
    return out;
}

QVariantMap AgentDraftStore::apply(const QVariantMap &command)
{
    return applyFrom({command}, QStringLiteral("you"));
}

QVariantMap AgentDraftStore::applyAll(const QVariantList &commands)
{
    return applyFrom(commands, QStringLiteral("you"));
}

QVariantMap AgentDraftStore::set(const QString &field, const QVariant &value)
{
    return apply({{QStringLiteral("op"), QStringLiteral("agent.set")}, {QStringLiteral("field"), field}, {QStringLiteral("value"), value}});
}

QVariantMap AgentDraftStore::setTrait(const QString &extension, const QString &trait, const QVariant &value)
{
    return apply({{QStringLiteral("op"), QStringLiteral("trait.set")}, {QStringLiteral("extension"), extension}, {QStringLiteral("trait"), trait}, {QStringLiteral("value"), value}});
}

QVariantMap AgentDraftStore::resetTraits(const QString &extension)
{
    return apply({{QStringLiteral("op"), QStringLiteral("trait.reset")}, {QStringLiteral("extension"), extension}});
}

QVariantMap AgentDraftStore::enableExtension(const QString &extension, bool enabled)
{
    return apply({{QStringLiteral("op"), QStringLiteral("extension.enable")}, {QStringLiteral("extension"), extension}, {QStringLiteral("enabled"), enabled}});
}

QVariantMap AgentDraftStore::applyPreset(const QString &extension, const QString &preset)
{
    return apply({{QStringLiteral("op"), QStringLiteral("preset.apply")}, {QStringLiteral("extension"), extension}, {QStringLiteral("preset"), preset}});
}

void AgentDraftStore::undo()
{
    if (m_undo.isEmpty()) {
        return;
    }
    Step step = m_undo.takeLast();
    m_redo.append({m_definition, step.summary, step.source, step.touched, step.at});
    m_lastChange = Map{{QStringLiteral("summary"), QStringLiteral("Undid: %1").arg(step.summary)}, {QStringLiteral("source"), QStringLiteral("you")}, {QStringLiteral("at"), nowIso()}};
    setDefinition(step.definition);
}

void AgentDraftStore::redo()
{
    if (m_redo.isEmpty()) {
        return;
    }
    Step step = m_redo.takeLast();
    m_undo.append({m_definition, step.summary, step.source, step.touched, 0});
    m_lastChange = Map{{QStringLiteral("summary"), step.summary}, {QStringLiteral("source"), step.source}, {QStringLiteral("at"), nowIso()}};
    setDefinition(step.definition);
}

void AgentDraftStore::revert()
{
    if (!isOpen() || !dirty()) {
        return;
    }
    applyFrom({Map{{QStringLiteral("op"), QStringLiteral("definition.replace")}, {QStringLiteral("definition"), m_saved}}}, QStringLiteral("you"));
}

QString AgentDraftStore::yaml() const
{
    return isOpen() ? StudioYaml::write(m_definition, yamlOrder()) : QString();
}

QVariantMap AgentDraftStore::applyYaml(const QString &text, int baseRevision)
{
    if (baseRevision >= 0 && baseRevision != m_revision) {
        Map stale = reply(false, QStringLiteral("STALE_YAML"),
                          QStringLiteral("The draft changed while you were editing the YAML. Nothing was applied."));
        stale.insert(QStringLiteral("revision"), m_revision);
        return stale;
    }
    StudioYaml::Error error;
    const auto parsed = StudioYaml::parse(text, &error);
    if (!parsed) {
        Map out = reply(false, QStringLiteral("INVALID_YAML"), error.message);
        out.insert(QStringLiteral("line"), error.line);
        return out;
    }
    if (parsed->typeId() != QMetaType::QVariantMap) {
        return reply(false, QStringLiteral("INVALID_YAML"), QStringLiteral("The YAML must be a block with name, role, personality and the rest."));
    }
    return applyFrom({Map{{QStringLiteral("op"), QStringLiteral("definition.replace")}, {QStringLiteral("definition"), parsed->toMap()}}}, QStringLiteral("you"));
}

QVariantMap AgentDraftStore::restoreVersion(const QVariantMap &versionDefinition, int version)
{
    Map out = applyFrom({Map{{QStringLiteral("op"), QStringLiteral("definition.replace")}, {QStringLiteral("definition"), normalized(versionDefinition)}}}, QStringLiteral("you"));
    if (out.value(QStringLiteral("ok")).toBool() && version > 0) {
        m_lastChange.insert(QStringLiteral("summary"), QStringLiteral("Restored version %1 (save to keep it)").arg(version));
        if (!m_undo.isEmpty()) {
            m_undo.last().summary = QStringLiteral("Restore version %1").arg(version);
        }
        emit definitionChanged();
    }
    return out;
}

// --- Saving -----------------------------------------------------------------

void AgentDraftStore::save()
{
    saveWith(m_updatedAt);
}

void AgentDraftStore::saveWith(const QString &expectedUpdatedAt)
{
    if (!isOpen() || m_saving) {
        return;
    }
    if (!m_problem.isEmpty()) {
        setError(m_problem);
        return;
    }
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        setError(QStringLiteral("Archivist's data layer is not running. Restart the app."));
        return;
    }
    m_saving = true;
    emit savingChanged();
    setError({});
    const QString agentId = m_agentId;
    const QString draftId = m_draftId;
    const int revision = m_revision;
    Map input = AgentPortable::definition(m_definition);
    if (!agentId.isEmpty()) {
        input.insert(QStringLiteral("expectedUpdatedAt"), expectedUpdatedAt);
    }
    core->write(
        [agentId, input](CoreDatabase &database) {
            return QVariant(agentId.isEmpty() ? AgentRepository::createAgent(database, input) : AgentRepository::updateAgent(database, agentId, input));
        },
        this,
        [this, agentId, draftId, revision](const CoreResult &result) {
            m_saving = false;
            emit savingChanged();
            if (m_draftId != draftId) {
                return;
            }
            if (!result.ok) {
                if (result.errorDetails.value(QStringLiteral("code")).toString() == QStringLiteral("STALE_AGENT")) {
                    Map theirs;
                    if (CoreRuntime *core = CoreRuntime::active()) {
                        try {
                            if (const auto agent = AgentRepository::agentById(core->reader(), agentId)) {
                                theirs = Map{{QStringLiteral("definition"), normalized(AgentPortable::definition(*agent))},
                                             {QStringLiteral("updatedAt"), agent->value(QStringLiteral("updatedAt"))}};
                            }
                        } catch (const std::exception &) {
                        }
                    }
                    setConflict({{QStringLiteral("message"), result.errorMessage},
                                 {QStringLiteral("theirs"), theirs},
                                 {QStringLiteral("changed"), AgentCommands::changedPaths(m_saved, theirs.value(QStringLiteral("definition")).toMap())}});
                    return;
                }
                setError(result.errorMessage);
                return;
            }
            const Map agent = result.value.toMap();
            const bool created = m_agentId.isEmpty();
            m_agentId = agent.value(QStringLiteral("id")).toString();
            m_updatedAt = agent.value(QStringLiteral("updatedAt")).toString();
            m_saved = normalized(AgentPortable::definition(agent));
            m_legacy = agent.value(QStringLiteral("legacy")).toMap();
            setConflict({});
            // Edits made while the save was on its way stay unsaved.
            if (m_revision == revision) {
                m_definition = m_saved;
            }
            m_lastChange = Map{{QStringLiteral("summary"), created ? QStringLiteral("Created") : QStringLiteral("Saved")}, {QStringLiteral("source"), QStringLiteral("you")}, {QStringLiteral("at"), nowIso()}};
            emit openChanged();
            emit definitionChanged();
            emit agentSaved(agent, created);
        }
    );
}

void AgentDraftStore::reloadTheirs()
{
    const Map theirs = m_conflict.value(QStringLiteral("theirs")).toMap();
    if (theirs.isEmpty()) {
        return;
    }
    m_saved = theirs.value(QStringLiteral("definition")).toMap();
    m_updatedAt = theirs.value(QStringLiteral("updatedAt")).toString();
    setConflict({});
    applyFrom({Map{{QStringLiteral("op"), QStringLiteral("definition.replace")}, {QStringLiteral("definition"), m_saved}}}, QStringLiteral("you"));
    m_lastChange.insert(QStringLiteral("summary"), QStringLiteral("Loaded the newer saved version"));
    emit definitionChanged();
}

void AgentDraftStore::keepMine()
{
    const Map theirs = m_conflict.value(QStringLiteral("theirs")).toMap();
    if (theirs.isEmpty()) {
        return;
    }
    // The person saw the other change and chose theirs to replace it; the
    // other change stays in the version history.
    const QString expected = theirs.value(QStringLiteral("updatedAt")).toString();
    setConflict({});
    saveWith(expected);
}

// --- Trying the draft -------------------------------------------------------

QVariantMap AgentDraftStore::trialCost() const
{
    if (!isOpen()) {
        return {};
    }
    const QString trialId = m_agentId.isEmpty() ? m_draftId : m_agentId;
    return StudioLabPlan::costProfile(StudioLabPlan::trialDocument(m_definition, trialId), {{trialId, m_definition}});
}

QVariantMap AgentDraftStore::trialSpending() const
{
    return {
        {QStringLiteral("allowed"), m_spendingAllowed},
        {QStringLiteral("limitMicros"), m_spendLimitMicros},
        {QStringLiteral("spentMicros"), m_spentMicros},
        {QStringLiteral("remainingMicros"), m_spendingAllowed ? qMax<qint64>(0, m_spendLimitMicros - m_spentMicros - m_reservedMicros) : 0},
    };
}

void AgentDraftStore::authorizeTrialSpending(double dollars)
{
    if (!(dollars > 0) || dollars > 100) {
        return;
    }
    m_spendingAllowed = true;
    m_spendLimitMicros = qint64(dollars * 1'000'000.0 + 0.5);
    m_spentMicros = 0;
    emit trialChanged();
}

QVariantMap AgentDraftStore::sendTrial(const QString &message)
{
    const QString text = message.trimmed();
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Agent is open in the editor."));
    }
    if (text.isEmpty() || trialBusy()) {
        return reply(false, QStringLiteral("INVALID_RUN"), QStringLiteral("Wait for the reply, then send the next message."));
    }
    if (!m_labStarted) {
        return reply(false, QStringLiteral("LAB_UNAVAILABLE"), QStringLiteral("Trying Agents isn't available right now."));
    }
    if (!m_problem.isEmpty()) {
        return reply(false, QStringLiteral("INVALID_DRAFT"), m_problem);
    }
    // The draft as it is now, saved or not, under the saved Agent's id (or
    // the draft's, for a new one). It runs in a disposable profile.
    const QString trialId = m_agentId.isEmpty() ? m_draftId : m_agentId;
    const Map snapshots{{trialId, AgentPortable::definition(m_definition)}};
    const QString name = m_definition.value(QStringLiteral("name")).toString();
    const Map document = StudioLabPlan::withObjective(StudioLabPlan::trialDocument(m_definition, trialId),
                                                      StudioLabPlan::talkObjective(name, m_trialMessages, text));
    const Map cost = StudioLabPlan::costProfile(document, snapshots);
    StudioLabPlan::Authorization authorization;
    if (cost.value(QStringLiteral("paid")).toBool()) {
        const qint64 remaining = m_spendingAllowed ? qMax<qint64>(0, m_spendLimitMicros - m_spentMicros - m_reservedMicros) : 0;
        if (!m_spendingAllowed) {
            return reply(false, QStringLiteral("PAID_NOT_AUTHORIZED"),
                         QStringLiteral("%1 is a paid model. Nothing was sent. Set a spending limit for tries first.").arg(cost.value(QStringLiteral("models")).toMap().values().value(0).toString()));
        }
        if (remaining <= 0) {
            return reply(false, QStringLiteral("SPENDING_LIMIT_REACHED"), QStringLiteral("The spending limit for tries is used up. Nothing was sent."));
        }
        authorization.paid = true;
        authorization.maxSpendMicros = remaining;
    }
    QVariantMap refusal;
    const auto allowed = StudioLabPlan::authorized(document, authorization, &refusal, snapshots);
    if (!allowed) {
        return reply(false, refusal.value(QStringLiteral("code")).toString(), refusal.value(QStringLiteral("message")).toString());
    }
    const Map details{
        {QStringLiteral("revision"), m_revision},
        {QStringLiteral("unsaved"), dirty()},
        {QStringLiteral("model"), cost.value(QStringLiteral("models")).toMap().value(QStringLiteral("agent"))},
        {QStringLiteral("paid"), cost.value(QStringLiteral("paid"))},
        {QStringLiteral("permissions"), m_definition.value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions"))},
    };
    m_trialMessages.append(Map{{QStringLiteral("id"), CoreValues::newId()}, {QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("text"), text},
                               {QStringLiteral("status"), QStringLiteral("completed")}, {QStringLiteral("details"), Map{}}});
    m_trialMessageId = CoreValues::newId();
    m_trialMessages.append(Map{{QStringLiteral("id"), m_trialMessageId}, {QStringLiteral("role"), QStringLiteral("agent")}, {QStringLiteral("text"), QString()},
                               {QStringLiteral("status"), QStringLiteral("pending")}, {QStringLiteral("details"), details}});
    m_trialRunId = CoreValues::newId();
    m_reservedMicros += authorization.paid ? authorization.maxSpendMicros : 0;
    StudioLab::Request request;
    request.runId = m_trialRunId;
    request.kind = QStringLiteral("talk");
    request.document = document;
    request.authorization = authorization;
    request.snapshots = snapshots;
    request.timeoutSeconds = 180;
    m_lab.start(request);
    emit trialChanged();
    Map out = reply(true);
    out.insert(QStringLiteral("runId"), m_trialRunId);
    return out;
}

void AgentDraftStore::onTrialFinished(const QString &runId, const QString &status, const QVariantMap &result, const QString &code, const QString &message)
{
    if (runId != m_trialRunId) {
        return;
    }
    const qint64 cost = result.value(QStringLiteral("usage")).toMap().value(QStringLiteral("costMicros")).toLongLong();
    m_reservedMicros = 0;
    m_spentMicros += cost;
    const bool ok = status == QStringLiteral("completed");
    const QString text = ok ? result.value(QStringLiteral("outcome")).toMap().value(QStringLiteral("summary")).toString()
        : status == QStringLiteral("cancelled") ? QStringLiteral("Stopped.")
        : message.isEmpty() ? QStringLiteral("The reply didn't arrive.") : message;
    for (QVariant &item : m_trialMessages) {
        Map entry = item.toMap();
        if (entry.value(QStringLiteral("id")).toString() == m_trialMessageId) {
            Map details = entry.value(QStringLiteral("details")).toMap();
            details.insert(QStringLiteral("usage"), result.value(QStringLiteral("usage")));
            details.insert(QStringLiteral("latencyMs"), result.value(QStringLiteral("latencyMs")));
            details.insert(QStringLiteral("tools"), result.value(QStringLiteral("tools")));
            details.insert(QStringLiteral("errors"), result.value(QStringLiteral("errors")));
            details.insert(QStringLiteral("errorCode"), code);
            entry.insert(QStringLiteral("text"), text);
            entry.insert(QStringLiteral("status"), ok ? QStringLiteral("completed") : status == QStringLiteral("cancelled") ? QStringLiteral("cancelled") : QStringLiteral("failed"));
            entry.insert(QStringLiteral("details"), details);
            item = entry;
        }
    }
    m_trialRunId.clear();
    m_trialMessageId.clear();
    emit trialChanged();
}

void AgentDraftStore::stopTrial()
{
    if (!m_trialRunId.isEmpty()) {
        m_lab.cancel(m_trialRunId);
    }
}

void AgentDraftStore::clearTrial()
{
    if (trialBusy()) {
        return;
    }
    m_trialMessages.clear();
    emit trialChanged();
}

// --- The conversation -------------------------------------------------------

QString AgentDraftStore::snapshotText() const
{
    Map behaviour = m_definition;
    const Map policy = behaviour.take(QStringLiteral("policy")).toMap();
    behaviour.remove(QStringLiteral("context"));
    const QStringList permissions = policy.value(QStringLiteral("permissions")).toStringList();
    return QStringLiteral("draft_id: %1\nrevision: %2\nstate: %3\npermissions (the person's to change): %4\n%5")
        .arg(m_draftId)
        .arg(m_revision)
        .arg(m_agentId.isEmpty() ? QStringLiteral("new, not created yet") : dirty() ? QStringLiteral("saved Agent with unsaved changes") : QStringLiteral("saved"))
        .arg(permissions.isEmpty() ? QStringLiteral("none") : permissions.join(QStringLiteral(", ")))
        .arg(StudioYaml::write(behaviour, yamlOrder()).left(12000));
}

QVariantMap AgentDraftStore::handleRequest(const QVariantMap &request)
{
    const QString action = request.value(QStringLiteral("action")).toString();
    const QString chatId = request.value(QStringLiteral("chatId")).toString();
    // Only the conversation the editor is open beside reaches the draft.
    const bool reachable = isOpen() && !chatId.isEmpty() && chatId == m_chatId;
    if (action == QStringLiteral("snapshot")) {
        Map out = reply(true);
        out.insert(QStringLiteral("text"), reachable ? snapshotText() : QString());
        return out;
    }
    if (!reachable) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Agent is open in the editor beside this conversation."));
    }
    if (action == QStringLiteral("read")) {
        Map out = reply(true);
        out.insert(QStringLiteral("draftId"), m_draftId);
        out.insert(QStringLiteral("revision"), m_revision);
        out.insert(QStringLiteral("definition"), m_definition);
        return out;
    }
    if (action == QStringLiteral("edit")) {
        // Both the draft and the revision: a revision alone could match
        // another draft opened since.
        if (request.value(QStringLiteral("draftId")).toString() != m_draftId) {
            return reply(false, QStringLiteral("STALE_DRAFT"), QStringLiteral("That edit was for an Agent that is no longer open. Read the open one and try again."));
        }
        if (request.value(QStringLiteral("expectedRevision")).toInt() != m_revision) {
            Map out = reply(false, QStringLiteral("STALE_REVISION"),
                            QStringLiteral("The Agent changed since revision %1 (it is at %2). Read it again and redo the edit.")
                                .arg(request.value(QStringLiteral("expectedRevision")).toInt())
                                .arg(m_revision));
            out.insert(QStringLiteral("revision"), m_revision);
            return out;
        }
        const List commands = request.value(QStringLiteral("commands")).toList();
        for (const QVariant &command : commands) {
            if (AgentCommands::isSensitive(command.toMap())) {
                return reply(false, QStringLiteral("permission_denied"), QStringLiteral("Permissions, approvals and budgets are the person's to change in the editor."));
            }
        }
        Map out = applyFrom(commands, QStringLiteral("conversation"));
        out.insert(QStringLiteral("draftId"), m_draftId);
        return out;
    }
    return reply(false, QStringLiteral("INVALID_COMMAND"), QStringLiteral("Unknown action \"%1\".").arg(action));
}
