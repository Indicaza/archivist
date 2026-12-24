#include "studio_store.h"

#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Orchestration/harness_profile.h"
#include "Core/Domains/Studio/studio_repository.h"
#include "Core/Support/core_values.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"
#include "Core/core_runtime.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace
{
using Map = QVariantMap;
using List = QVariantList;

const int kUndoLimit = 40;
const double kBreathingRoom = 100.0;

QString localPath(const QString &fileUrl)
{
    const QUrl url(fileUrl);
    return url.isLocalFile() ? url.toLocalFile() : fileUrl;
}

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

Map cmd(const QString &op, Map fields = {})
{
    fields.insert(QStringLiteral("op"), op);
    return fields;
}

QString nowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QString referenceOfMember(const QString &reference)
{
    const auto target = StudioDocument::parseTarget(reference);
    return target && (target->kind == QStringLiteral("agent") || target->kind == QStringLiteral("field")) ? target->member : QString();
}
}

// ---- StudioListModel -------------------------------------------------------

int StudioListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant StudioListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) {
        return {};
    }
    const Map &row = m_rows.at(index.row());
    return role == ItemIdRole ? row.value(QStringLiteral("id")) : role == ItemRole ? QVariant(row) : QVariant();
}

QHash<int, QByteArray> StudioListModel::roleNames() const
{
    return {{ItemIdRole, "itemId"}, {ItemRole, "item"}};
}

QVariantMap StudioListModel::get(int row) const
{
    return row >= 0 && row < m_rows.size() ? m_rows.at(row) : Map();
}

QVariantMap StudioListModel::byId(const QString &id) const
{
    for (const Map &row : m_rows) {
        if (row.value(QStringLiteral("id")).toString() == id) {
            return row;
        }
    }
    return {};
}

void StudioListModel::sync(const QVariantList &rows)
{
    QStringList wanted;
    QHash<QString, Map> next;
    for (const QVariant &item : rows) {
        const Map row = item.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        wanted.append(id);
        next.insert(id, row);
    }
    const int before = int(m_rows.size());
    for (int row = int(m_rows.size()) - 1; row >= 0; --row) {
        if (!next.contains(m_rows.at(row).value(QStringLiteral("id")).toString())) {
            beginRemoveRows({}, row, row);
            m_rows.removeAt(row);
            endRemoveRows();
        }
    }
    for (int row = 0; row < wanted.size(); ++row) {
        const QString id = wanted.at(row);
        int at = -1;
        for (int existing = row; existing < m_rows.size(); ++existing) {
            if (m_rows.at(existing).value(QStringLiteral("id")).toString() == id) {
                at = existing;
                break;
            }
        }
        if (at < 0) {
            beginInsertRows({}, row, row);
            m_rows.insert(row, next.value(id));
            endInsertRows();
            continue;
        }
        if (at != row) {
            beginMoveRows({}, at, at, {}, row);
            m_rows.move(at, row);
            endMoveRows();
        }
        if (m_rows.at(row) != next.value(id)) {
            m_rows[row] = next.value(id);
            emit dataChanged(index(row), index(row), {ItemRole});
        }
    }
    if (before != m_rows.size()) {
        emit countChanged();
    }
}

// ---- StudioStore -----------------------------------------------------------

StudioStore::StudioStore(QObject *parent)
    : QObject(parent)
{
    m_persistTimer.setSingleShot(true);
    m_persistTimer.setInterval(500);
    connect(&m_persistTimer, &QTimer::timeout, this, &StudioStore::persist);
    connect(&m_lab, &StudioLab::progress, this, &StudioStore::onLabProgress);
    connect(&m_lab, &StudioLab::finished, this, &StudioStore::onLabFinished);
}

StudioStore::~StudioStore()
{
    shutdown();
}

void StudioStore::start(const QString &databasePath, const QString &dataLocation)
{
    const QString labRoot = QDir(dataLocation).filePath(QStringLiteral("studio-lab"));
    // Lab profiles a crash left behind. Only folders the lab marked as
    // disposable are ever removed.
    const QDir root(labRoot);
    for (const QString &entry : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString folder = root.filePath(entry);
        if (HarnessProfile::isDisposable(folder)) {
            QDir(folder).removeRecursively();
        }
    }
    m_lab.configure(labRoot, databasePath);
    m_started = true;
    write([](CoreDatabase &database) { return QVariant(StudioRepository::failInterruptedRuns(database)); });
    refreshDrafts();
}

void StudioStore::shutdown()
{
    if (m_persistTimer.isActive()) {
        m_persistTimer.stop();
        persist();
    }
    m_lab.shutdown();
}

void StudioStore::setLabModelFactory(StudioLab::ModelFactory factory)
{
    m_lab.setModelFactory(std::move(factory));
}

void StudioStore::write(std::function<QVariant(CoreDatabase &)> job, std::function<void(const QVariant &)> done)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    core->write(std::move(job), this, [this, done = std::move(done)](const CoreResult &result) {
        if (!result.ok) {
            setError(result.errorMessage);
            return;
        }
        if (done) {
            done(result.value);
        }
    }, "studio");
}

void StudioStore::setError(const QString &message)
{
    if (m_errorMessage != message) {
        m_errorMessage = message;
        emit errorMessageChanged();
    }
}

void StudioStore::clearError()
{
    setError({});
}

QString StudioStore::title() const
{
    return m_document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("title")).toString();
}

QString StudioStore::description() const
{
    return m_document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("description")).toString();
}

QVariantMap StudioStore::harness() const
{
    Map harness = m_document.value(QStringLiteral("harness")).toMap();
    harness.remove(QStringLiteral("members"));
    harness.remove(QStringLiteral("connections"));
    return harness;
}

bool StudioStore::dirty() const
{
    return isOpen() && m_definitionHash != m_savedHash;
}

QVariantMap StudioStore::camera() const
{
    const Map camera = m_document.value(QStringLiteral("presentation")).toMap().value(QStringLiteral("camera")).toMap();
    return {
        {QStringLiteral("x"), camera.value(QStringLiteral("x")).toDouble()},
        {QStringLiteral("y"), camera.value(QStringLiteral("y")).toDouble()},
        {QStringLiteral("zoom"), camera.contains(QStringLiteral("zoom")) ? camera.value(QStringLiteral("zoom")).toDouble() : 1.0},
        {QStringLiteral("set"), !camera.isEmpty()},
    };
}

bool StudioStore::snap() const
{
    const Map presentation = m_document.value(QStringLiteral("presentation")).toMap();
    return !presentation.contains(QStringLiteral("snap")) || presentation.value(QStringLiteral("snap")).toBool();
}

QString StudioStore::undoText() const
{
    return m_undo.isEmpty() ? QString() : m_undo.last().toMap().value(QStringLiteral("summary")).toString();
}

QString StudioStore::redoText() const
{
    return m_redo.isEmpty() ? QString() : m_redo.last().toMap().value(QStringLiteral("summary")).toString();
}

void StudioStore::setTool(const QString &tool)
{
    static const QStringList tools{QStringLiteral("select"), QStringLiteral("place"), QStringLiteral("connect"), QStringLiteral("delete")};
    if (tools.contains(tool) && m_tool != tool) {
        m_tool = tool;
        emit toolChanged();
    }
}

void StudioStore::setLayoutMode(const QString &mode)
{
    if ((mode == QStringLiteral("workbench") || mode == QStringLiteral("immersive")) && m_layoutMode != mode) {
        m_layoutMode = mode;
        emit layoutModeChanged();
    }
}

// --- Drafts -----------------------------------------------------------------

void StudioStore::refreshDrafts()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !core->ready()) {
        return;
    }
    core->read([](CoreDatabase &database) { return QVariant(StudioRepository::drafts(database)); }, this, [this](const CoreResult &result) {
        if (result.ok) {
            m_drafts = result.value.toList();
            emit draftsChanged();
        }
    }, "studio.drafts");
}

QString StudioStore::recentDraftId() const
{
    return m_drafts.isEmpty() ? QString() : m_drafts.first().toMap().value(QStringLiteral("id")).toString();
}

void StudioStore::enter(const QString &kind)
{
    const QString wanted = kind == QStringLiteral("agent") ? QStringLiteral("agent") : QStringLiteral("swarm");
    if (!isOpen() || m_kind != wanted) {
        QString recent;
        for (const QVariant &draft : std::as_const(m_drafts)) {
            if (draft.toMap().value(QStringLiteral("kind")).toString() == wanted) {
                recent = draft.toMap().value(QStringLiteral("id")).toString();
                break;
            }
        }
        if (!recent.isEmpty()) {
            openDraft(recent);
        } else if (wanted == QStringLiteral("agent")) {
            createDraft(QString(), wanted);
        } else {
            closeDraft();
        }
    }
    // One agent is the whole subject of the Agent Studio: show it.
    if (isOpen() && m_kind == QStringLiteral("agent") && m_selection.isEmpty() && m_nodes.count() == 1) {
        select(QStringLiteral("@") + m_nodes.get(0).value(QStringLiteral("id")).toString());
    }
    emit studioRequested(m_layoutMode, true);
}

void StudioStore::setChatId(const QString &chatId)
{
    if (m_chatId != chatId) {
        m_chatId = chatId;
        emit chatIdChanged();
    }
}

void StudioStore::leave()
{
    emit leaveRequested();
}

QString StudioStore::openSavedAgent(const QString &agentId)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return {};
    }
    std::optional<QVariantMap> agent;
    try {
        agent = AgentRepository::agentById(core->reader(), agentId);
    } catch (const std::exception &) {
        agent.reset();
    }
    if (!agent || !agent->value(QStringLiteral("archivedAt")).toString().isEmpty()) {
        return {};
    }
    const QString name = agent->value(QStringLiteral("name")).toString();
    // It may do here what it may do anywhere, except hand work on: in a
    // swarm, who gives work to whom is the swarm's.
    QStringList permissions = agent->value(QStringLiteral("policy")).toMap().value(QStringLiteral("permissions")).toStringList();
    permissions.removeAll(QStringLiteral("tasks.delegate"));
    Map document = StudioDocument::blank(name);
    const StudioCommands::Result added = StudioCommands::apply(document, cmd(QStringLiteral("agent.add"), {
        {QStringLiteral("name"), name},
        {QStringLiteral("agentId"), agentId},
        {QStringLiteral("permissions"), permissions},
    }));
    if (!added.ok) {
        return {};
    }
    const QString id = createDraftFrom(added.document, QStringLiteral("agent"));
    select(QStringLiteral("@") + StudioDocument::memberIds(m_document).value(0));
    emit studioRequested(m_layoutMode, true);
    return id;
}

QString StudioStore::createDraft(const QString &title, const QString &kind)
{
    const QString name = title.trimmed().isEmpty() ? (kind == QStringLiteral("agent") ? QStringLiteral("New agent") : QStringLiteral("New swarm")) : title.trimmed();
    Map document = StudioDocument::blank(name);
    if (kind == QStringLiteral("agent")) {
        const StudioCommands::Result added = StudioCommands::apply(document, cmd(QStringLiteral("agent.add"), {{QStringLiteral("name"), name}}));
        if (added.ok) {
            document = added.document;
        }
    }
    return createDraftFrom(document, kind);
}

QString StudioStore::createDraftFrom(const QVariantMap &document, const QString &kind)
{
    closeDraft();
    const QString id = CoreValues::newId();
    const QString draftKind = kind == QStringLiteral("agent") ? kind : QStringLiteral("swarm");
    write([id, document, draftKind](CoreDatabase &database) {
        StudioRepository::createDraft(database, document, draftKind, id);
        StudioRepository::markOpened(database, id);
        return QVariant(StudioRepository::drafts(database));
    }, [this](const QVariant &value) {
        m_drafts = value.toList();
        emit draftsChanged();
    });
    loadDraft({
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), draftKind},
        {QStringLiteral("document"), document},
        {QStringLiteral("revision"), 1},
        {QStringLiteral("savedVersion"), 0},
        {QStringLiteral("savedHash"), QString()},
    });
    LiveEvents::marker(QStringLiteral("studio"), QStringLiteral("draft.created"), {{QStringLiteral("kind"), draftKind}});
    return id;
}

bool StudioStore::openDraft(const QString &draftId)
{
    if (draftId.isEmpty()) {
        return false;
    }
    if (draftId == m_draftId) {
        return true;
    }
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !core->ready()) {
        return false;
    }
    closeDraft();
    // Read now, on the UI thread's own connection: CoreRuntime::read delivers
    // its result later, after this function has returned.
    bool opened = false;
    try {
        if (const auto draft = StudioRepository::draft(core->reader(), draftId)) {
            loadDraft(*draft);
            opened = true;
        }
    } catch (const std::exception &) {
        opened = false;
    }
    if (!opened) {
        setError(QStringLiteral("That Studio draft couldn't be opened."));
        return false;
    }
    write([draftId](CoreDatabase &database) {
        StudioRepository::markOpened(database, draftId);
        return QVariant(StudioRepository::drafts(database));
    }, [this](const QVariant &value) {
        m_drafts = value.toList();
        emit draftsChanged();
    });
    return true;
}

void StudioStore::loadDraft(const QVariantMap &draft)
{
    const bool another = m_draftId != draft.value(QStringLiteral("id")).toString();
    m_draftId = draft.value(QStringLiteral("id")).toString();
    m_kind = draft.value(QStringLiteral("kind")).toString();
    m_revision = draft.value(QStringLiteral("revision")).toInt();
    m_savedVersion = draft.value(QStringLiteral("savedVersion")).toInt();
    m_savedHash = draft.value(QStringLiteral("savedHash")).toString();
    const Map history = draft.value(QStringLiteral("history")).toMap();
    m_undo = history.value(QStringLiteral("undo")).toList();
    m_redo = history.value(QStringLiteral("redo")).toList();
    m_selection.clear();
    m_contextOverridden = false;
    m_contextOverride.clear();
    // Spending is allowed for one swarm at a time, never carried to another.
    if (another && m_spendingAllowed) {
        revokeSpending();
    }
    m_talkTarget.clear();
    m_talkUid.clear();
    m_conversationId.clear();
    m_talkMessages.clear();
    m_conversationCache.clear();
    m_yamlError.clear();
    m_lastChange.clear();
    m_tool = QStringLiteral("select");
    // Every member has an identity before anything can be said to it; a
    // draft from before identities gets them now, and keeps them (persist).
    const Map stored = draft.value(QStringLiteral("document")).toMap();
    const Map identified = StudioCommands::withIdentities(stored);
    setDocument(identified, true);
    if (identified != stored) {
        persistSoon();
    }
    refreshVersions();
    refreshRuns();
    emit draftChanged();
    emit savedChanged();
    emit selectionChanged();
    emit contextRefsChanged();
    emit historyChanged();
    emit yamlErrorChanged();
    emit talkChanged();
    emit talkMessagesChanged();
    emit toolChanged();
    emit lastChangeChanged();
}

void StudioStore::closeDraft()
{
    if (!isOpen()) {
        return;
    }
    if (m_persistTimer.isActive()) {
        m_persistTimer.stop();
        persist();
    }
    m_draftId.clear();
    m_document.clear();
    m_validation = {};
    m_nodes.sync({});
    m_edges.sync({});
    m_selection.clear();
    m_undo.clear();
    m_redo.clear();
    m_yaml.clear();
    m_versions.clear();
    m_runs.clear();
    m_talkTarget.clear();
    m_talkUid.clear();
    m_talkMessages.clear();
    m_conversationCache.clear();
    m_selectedAgent.clear();
    m_selectedRelationship.clear();
    emit draftChanged();
    emit documentChanged();
    emit selectionChanged();
    emit selectedChanged();
    emit contextRefsChanged();
    emit historyChanged();
    emit versionsChanged();
    emit runsChanged();
    emit talkChanged();
    emit talkMessagesChanged();
    refreshDrafts();
}

void StudioStore::archiveDraft(const QString &draftId)
{
    if (draftId == m_draftId) {
        closeDraft();
    }
    write([draftId](CoreDatabase &database) {
        StudioRepository::archiveDraft(database, draftId);
        return QVariant(StudioRepository::drafts(database));
    }, [this](const QVariant &value) {
        m_drafts = value.toList();
        emit draftsChanged();
    });
}

// --- The document -----------------------------------------------------------

void StudioStore::refreshBoundAgents()
{
    if (isOpen()) {
        setDocument(m_document, false);
    }
}

void StudioStore::setDocument(const QVariantMap &document, bool definitionChanged, bool persistNow)
{
    const Map oldPresentation = m_document.value(QStringLiteral("presentation")).toMap();
    m_document = document;
    if (definitionChanged) {
        m_validation = StudioDocument::validate(m_document);
        m_yaml = StudioDocument::toYaml(m_document);
        m_definitionHash = StudioDocument::definitionHash(m_document);
    }
    if (persistNow) {
        if (m_persistTimer.isActive()) {
            m_persistTimer.stop();
        }
        persist();
    }
    if (definitionChanged) {
        // YAML taken at an earlier revision no longer matches the definition.
        // Definition changes are written at once (commit), so this is the
        // revision a view reads when it hears of the change.
        m_definitionRevision = m_revision;
    }
    const Map graph = StudioDocument::graph(m_document, m_validation);
    List nodes = graph.value(QStringLiteral("nodes")).toList();
    // A member bound to a saved Agent shows that Agent's role and model:
    // the document doesn't hold them (they belong to the Agent).
    if (CoreRuntime *core = CoreRuntime::active()) {
        for (QVariant &item : nodes) {
            Map node = item.toMap();
            const QString agentId = node.value(QStringLiteral("agentId")).toString();
            if (agentId.isEmpty()) {
                continue;
            }
            try {
                // What it will run (AgentVersions::resolve, as runs use): the
                // version it is locked to, else the saved Agent.
                const Map member = StudioDocument::member(m_document, node.value(QStringLiteral("id")).toString());
                if (const auto resolved = AgentVersions::resolve(core->reader(), agentId, member.value(QStringLiteral("agentVersion")))) {
                    const Map definition = resolved->value(QStringLiteral("definition")).toMap();
                    const Map generation = definition.value(QStringLiteral("generation")).toMap();
                    node.insert(QStringLiteral("role"), definition.value(QStringLiteral("role")));
                    node.insert(QStringLiteral("provider"), generation.value(QStringLiteral("provider")));
                    node.insert(QStringLiteral("model"), generation.value(QStringLiteral("model")));
                    node.insert(QStringLiteral("runsVersion"), resolved->value(QStringLiteral("version")));
                    node.insert(QStringLiteral("latestVersion"), resolved->value(QStringLiteral("latestVersion")));
                    node.insert(QStringLiteral("versionPinned"), resolved->value(QStringLiteral("pinned")));
                } else {
                    node.insert(QStringLiteral("runsVersion"), 0);
                    node.insert(QStringLiteral("versionMissing"), true);
                }
                item = node;
            } catch (const std::exception &) {
            }
        }
    }
    m_nodes.sync(nodes);
    m_edges.sync(graph.value(QStringLiteral("edges")).toList());

    double left = -kBreathingRoom;
    double right = kBreathingRoom;
    double top = -kBreathingRoom;
    double bottom = kBreathingRoom;
    for (const QVariant &item : nodes) {
        const Map node = item.toMap();
        left = qMin(left, node.value(QStringLiteral("x")).toDouble() - kBreathingRoom);
        right = qMax(right, node.value(QStringLiteral("x")).toDouble() + kBreathingRoom);
        top = qMin(top, node.value(QStringLiteral("y")).toDouble() - kBreathingRoom);
        bottom = qMax(bottom, node.value(QStringLiteral("y")).toDouble() + kBreathingRoom);
    }
    m_bounds = Map{{QStringLiteral("x"), left}, {QStringLiteral("y"), top}, {QStringLiteral("width"), right - left}, {QStringLiteral("height"), bottom - top}};

    pruneSelection();
    refreshSelected();
    emit documentChanged();
    const Map presentation = m_document.value(QStringLiteral("presentation")).toMap();
    if (presentation.value(QStringLiteral("camera")) != oldPresentation.value(QStringLiteral("camera"))
        || presentation.value(QStringLiteral("snap")) != oldPresentation.value(QStringLiteral("snap"))) {
        emit viewChanged();
    }
    emit savedChanged();
}

QVariantMap StudioStore::historyForStorage() const
{
    return {{QStringLiteral("undo"), m_undo}, {QStringLiteral("redo"), m_redo}};
}

void StudioStore::persist()
{
    m_persistQueued = false;
    if (!isOpen()) {
        return;
    }
    const QString id = m_draftId;
    const int expected = m_revision;
    const Map document = m_document;
    const Map history = historyForStorage();
    ++m_revision;
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    core->write([id, expected, document, history](CoreDatabase &database) {
        return QVariant(StudioRepository::writeDraft(database, id, expected, document, history).value(QStringLiteral("revision")));
    }, this, [this, id](const CoreResult &result) {
        if (result.ok || id != m_draftId) {
            return;
        }
        // Something else wrote this draft (another window of the profile).
        // What is stored wins; reload it rather than overwrite it.
        setError(QStringLiteral("This draft was changed somewhere else, so it was reloaded. Your last edit here was not saved."));
        const QString draftId = m_draftId;
        m_draftId.clear();
        openDraft(draftId);
    }, "studio.write");
}

void StudioStore::persistSoon()
{
    m_persistTimer.start();
}

QVariantMap StudioStore::commit(const QVariantMap &document, const QString &summary, const QStringList &touchedRefs, bool undoable, const QString &origin)
{
    const bool definitionChanged = StudioDocument::definitionHash(document) != m_definitionHash;
    if (undoable) {
        m_undo.append(Map{{QStringLiteral("document"), m_document}, {QStringLiteral("summary"), summary}});
        while (m_undo.size() > kUndoLimit) {
            m_undo.removeFirst();
        }
        m_redo.clear();
    }
    // A definition change is written at once, so its revision has moved
    // before any view hears of it; layout-only changes wait for the timer.
    setDocument(document, definitionChanged, undoable || definitionChanged);
    if (undoable) {
        m_lastChange = Map{{QStringLiteral("summary"), summary}, {QStringLiteral("origin"), origin}, {QStringLiteral("at"), nowIso()}};
        emit lastChangeChanged();
        emit historyChanged();
        emit touched(touchedRefs, origin);
        LiveEvents::marker(QStringLiteral("studio"), QStringLiteral("edit"), {{QStringLiteral("origin"), origin}, {QStringLiteral("definition"), definitionChanged}});
    } else if (!definitionChanged) {
        persistSoon();
    }
    if (!m_yamlError.isEmpty() && definitionChanged) {
        m_yamlError.clear();
        emit yamlErrorChanged();
    }
    Map out = reply(true);
    out.insert(QStringLiteral("summary"), summary);
    out.insert(QStringLiteral("touched"), touchedRefs);
    out.insert(QStringLiteral("revision"), m_revision);
    return out;
}

QString StudioStore::renamedReference(const QString &reference, const QString &from, const QString &to) const
{
    QString out = reference;
    static const QString boundary = QStringLiteral("(?=$|[.:>-])");
    out.replace(QRegularExpression(QStringLiteral("@%1%2").arg(QRegularExpression::escape(from), boundary)), QStringLiteral("@") + to);
    out.replace(QRegularExpression(QStringLiteral("->%1(?=$|:)").arg(QRegularExpression::escape(from))), QStringLiteral("->") + to);
    return out;
}

QVariantMap StudioStore::apply(const QVariantMap &command)
{
    return applyAll({command}, QStringLiteral("person"));
}

QVariantMap StudioStore::applyAll(const QVariantList &commands, const QString &origin, int expectedRevision)
{
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    if (expectedRevision >= 0 && expectedRevision != m_revision) {
        Map stale = reply(false, QStringLiteral("STALE_DRAFT"),
                          QStringLiteral("The draft changed since it was read (now revision %1, the edit was made against %2). Read it again and repeat the edit.").arg(m_revision).arg(expectedRevision));
        stale.insert(QStringLiteral("revision"), m_revision);
        return stale;
    }
    if (commands.isEmpty()) {
        return reply(false, QStringLiteral("INVALID_COMMAND"), QStringLiteral("Nothing to change."));
    }
    // The conversation says who is in a team and who gives work to whom;
    // where they stand follows from that. It never places them itself.
    const bool assistant = origin == QStringLiteral("assistant");
    bool reshaped = false;
    Map document = m_document;
    QStringList summaries;
    QStringList touchedRefs;
    bool undoable = false;
    QList<QPair<QString, QString>> renames;
    int index = 0;
    for (const QVariant &item : commands) {
        Map command = item.toMap();
        if (assistant) {
            command.remove(QStringLiteral("x"));
            command.remove(QStringLiteral("y"));
        }
        const StudioCommands::Result result = StudioCommands::apply(document, command);
        if (!result.ok) {
            if (result.code == QStringLiteral("NO_CHANGE") && commands.size() == 1) {
                Map same = reply(true);
                same.insert(QStringLiteral("summary"), QString());
                same.insert(QStringLiteral("unchanged"), true);
                same.insert(QStringLiteral("revision"), m_revision);
                return same;
            }
            if (result.code == QStringLiteral("NO_CHANGE")) {
                ++index;
                continue;
            }
            Map failed = reply(false, result.code, result.message);
            failed.insert(QStringLiteral("commandIndex"), index);
            failed.insert(QStringLiteral("revision"), m_revision);
            return failed;
        }
        document = result.document;
        const QString op = command.value(QStringLiteral("op")).toString();
        undoable = undoable || op != QStringLiteral("layout.view");
        reshaped = reshaped || op == QStringLiteral("agent.add") || op == QStringLiteral("agent.remove") || op.startsWith(QStringLiteral("connection.")) || op == QStringLiteral("document.replace")
            || (op == QStringLiteral("agent.set") && command.value(QStringLiteral("field")).toString() == QStringLiteral("coordinator"));
        if (!result.summary.isEmpty()) {
            summaries.append(result.summary);
        }
        for (const QString &reference : result.touched) {
            if (!touchedRefs.contains(reference)) {
                touchedRefs.append(reference);
            }
        }
        if (op == QStringLiteral("agent.rename")) {
            renames.append({command.value(QStringLiteral("id")).toString(), command.value(QStringLiteral("newId")).toString()});
        }
        ++index;
    }
    if (assistant && reshaped) {
        const StudioCommands::Result tidy = StudioCommands::apply(document, {{QStringLiteral("op"), QStringLiteral("layout.arrange")}});
        if (tidy.ok) {
            document = tidy.document;
        }
    }
    if (summaries.isEmpty() && document == m_document) {
        Map same = reply(true);
        same.insert(QStringLiteral("unchanged"), true);
        same.insert(QStringLiteral("revision"), m_revision);
        return same;
    }
    // A renamed agent keeps its selection, its conversation and its place
    // as the one being talked to.
    for (const auto &rename : renames) {
        for (QString &reference : m_selection) {
            reference = renamedReference(reference, rename.first, rename.second);
        }
        for (QString &reference : m_contextOverride) {
            reference = renamedReference(reference, rename.first, rename.second);
        }
        if (m_talkTarget == rename.first) {
            m_talkTarget = rename.second;
        }
        const QString draftId = m_draftId;
        const QString from = rename.first;
        const QString to = rename.second;
        write([draftId, from, to](CoreDatabase &database) {
            StudioRepository::renameConversationMember(database, draftId, from, to);
            return QVariant();
        });
    }
    const QString summary = summaries.size() <= 2 ? summaries.join(QStringLiteral(", then ")) : QStringLiteral("%1 and %2 more changes").arg(summaries.first()).arg(summaries.size() - 1);
    const Map out = commit(document, summary, touchedRefs, undoable, origin);
    if (!renames.isEmpty()) {
        emit selectionChanged();
        emit contextRefsChanged();
        emit talkChanged();
    }
    return out;
}

QVariantMap StudioStore::applyYaml(const QString &text, int baseRevision)
{
    if (baseRevision >= 0 && baseRevision < m_definitionRevision) {
        Map stale = reply(false, QStringLiteral("STALE_YAML"),
                          QStringLiteral("The draft changed while you were editing the YAML. Nothing was applied."));
        stale.insert(QStringLiteral("revision"), m_revision);
        return stale;
    }
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    StudioYaml::Error error;
    const auto document = StudioDocument::fromYaml(text, m_document, &error);
    if (!document) {
        m_yamlError = Map{{QStringLiteral("line"), error.line}, {QStringLiteral("column"), error.column}, {QStringLiteral("message"), error.message}};
        emit yamlErrorChanged();
        Map failed = reply(false, QStringLiteral("INVALID_YAML"), error.message);
        failed.insert(QStringLiteral("line"), error.line);
        failed.insert(QStringLiteral("column"), error.column);
        return failed;
    }
    if (!m_yamlError.isEmpty()) {
        m_yamlError.clear();
        emit yamlErrorChanged();
    }
    return applyAll({cmd(QStringLiteral("document.replace"), {{QStringLiteral("document"), *document}})}, QStringLiteral("yaml"));
}

void StudioStore::undo()
{
    if (m_undo.isEmpty()) {
        return;
    }
    const Map step = m_undo.takeLast().toMap();
    m_redo.append(Map{{QStringLiteral("document"), m_document}, {QStringLiteral("summary"), step.value(QStringLiteral("summary"))}});
    const Map document = step.value(QStringLiteral("document")).toMap();
    setDocument(document, StudioDocument::definitionHash(document) != m_definitionHash, true);
    m_lastChange = Map{{QStringLiteral("summary"), QStringLiteral("Undid: %1").arg(step.value(QStringLiteral("summary")).toString())}, {QStringLiteral("origin"), QStringLiteral("person")}, {QStringLiteral("at"), nowIso()}};
    emit lastChangeChanged();
    emit historyChanged();
}

void StudioStore::redo()
{
    if (m_redo.isEmpty()) {
        return;
    }
    const Map step = m_redo.takeLast().toMap();
    m_undo.append(Map{{QStringLiteral("document"), m_document}, {QStringLiteral("summary"), step.value(QStringLiteral("summary"))}});
    const Map document = step.value(QStringLiteral("document")).toMap();
    setDocument(document, StudioDocument::definitionHash(document) != m_definitionHash, true);
    m_lastChange = Map{{QStringLiteral("summary"), QStringLiteral("Redid: %1").arg(step.value(QStringLiteral("summary")).toString())}, {QStringLiteral("origin"), QStringLiteral("person")}, {QStringLiteral("at"), nowIso()}};
    emit lastChangeChanged();
    emit historyChanged();
}

// --- Versions and files -----------------------------------------------------

void StudioStore::refreshVersions()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !isOpen()) {
        return;
    }
    const QString id = m_draftId;
    core->read([id](CoreDatabase &database) { return QVariant(StudioRepository::versions(database, id)); }, this, [this, id](const CoreResult &result) {
        if (id != m_draftId) {
            return;
        }
        m_versions = result.ok ? result.value.toList() : List();
        emit versionsChanged();
    }, "studio.versions");
}

QVariantMap StudioStore::saveVersion(const QString &label)
{
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    if (m_persistTimer.isActive()) {
        m_persistTimer.stop();
        persist();
    }
    if (m_savedVersion > 0 && !dirty()) {
        Map same = reply(true);
        same.insert(QStringLiteral("version"), m_savedVersion);
        same.insert(QStringLiteral("created"), false);
        return same;
    }
    const QString id = m_draftId;
    const int expected = m_revision;
    const int next = m_savedVersion + 1;
    // Shown at once; the write follows the edits already queued.
    m_savedVersion = m_versions.isEmpty() ? 1 : qMax(next, m_versions.first().toMap().value(QStringLiteral("version")).toInt() + 1);
    m_savedHash = m_definitionHash;
    emit savedChanged();
    write([id, expected, label](CoreDatabase &database) {
        StudioRepository::saveVersion(database, id, expected, label);
        return QVariant(StudioRepository::versions(database, id));
    }, [this, id](const QVariant &value) {
        if (id != m_draftId) {
            return;
        }
        m_versions = value.toList();
        if (!m_versions.isEmpty()) {
            m_savedVersion = m_versions.first().toMap().value(QStringLiteral("version")).toInt();
        }
        emit versionsChanged();
        emit savedChanged();
        refreshDrafts();
    });
    LiveEvents::marker(QStringLiteral("studio"), QStringLiteral("version.saved"), {{QStringLiteral("version"), m_savedVersion}, {QStringLiteral("executable"), m_validation.executable}});
    Map out = reply(true);
    out.insert(QStringLiteral("version"), m_savedVersion);
    out.insert(QStringLiteral("created"), true);
    out.insert(QStringLiteral("executable"), m_validation.executable);
    return out;
}

QVariantMap StudioStore::restoreVersion(int version)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    Map found;
    const QString id = m_draftId;
    // Read now, on the UI thread's own connection: CoreRuntime::read delivers
    // its result later, after this function has returned.
    try {
        if (const auto saved = StudioRepository::version(core->reader(), id, version)) {
            found = *saved;
        }
    } catch (const std::exception &) {
        found.clear();
    }
    if (found.isEmpty()) {
        return reply(false, QStringLiteral("NOT_FOUND"), QStringLiteral("There is no version %1.").arg(version));
    }
    Map out = applyAll({cmd(QStringLiteral("document.replace"), {{QStringLiteral("document"), found.value(QStringLiteral("document"))}})}, QStringLiteral("person"));
    if (out.value(QStringLiteral("ok")).toBool() && !m_undo.isEmpty() && !out.value(QStringLiteral("unchanged")).toBool()) {
        Map step = m_undo.last().toMap();
        step.insert(QStringLiteral("summary"), QStringLiteral("Restored version %1").arg(version));
        m_undo.last() = step;
        m_lastChange.insert(QStringLiteral("summary"), step.value(QStringLiteral("summary")));
        emit lastChangeChanged();
        emit historyChanged();
    }
    return out;
}

QVariantList StudioStore::changesSince(int version) const
{
    CoreRuntime *core = CoreRuntime::active();
    const int wanted = version > 0 ? version : m_savedVersion;
    if (!core || !isOpen() || wanted <= 0) {
        return {};
    }
    List changes;
    const QString id = m_draftId;
    const Map current = m_document;
    try {
        if (const auto saved = StudioRepository::version(core->reader(), id, wanted)) {
            changes = StudioDocument::diff(saved->value(QStringLiteral("document")).toMap(), current);
        }
    } catch (const std::exception &) {
        changes.clear();
    }
    return changes;
}

QVariantMap StudioStore::suggestedExportFile(const QString &format) const
{
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9 _-]"));
    QString name = title().remove(unsafe).trimmed();
    if (name.isEmpty()) {
        name = QStringLiteral("Swarm");
    }
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suffix = format == QStringLiteral("harness") ? QStringLiteral(".harness.json") : QStringLiteral(".studio.yaml");
    return {
        {QStringLiteral("folder"), QUrl::fromLocalFile(folder).toString()},
        {QStringLiteral("file"), QUrl::fromLocalFile(QDir(folder).filePath(name + suffix)).toString()},
    };
}

QVariantMap StudioStore::exportTo(const QString &fileUrl, const QString &format)
{
    if (!isOpen()) {
        return reply(false, QStringLiteral("NO_DRAFT"), QStringLiteral("No Studio draft is open."));
    }
    const QString path = localPath(fileUrl);
    const auto writeFile = [](const QString &target, const QByteArray &bytes) {
        QFile file(target);
        return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
    };
    if (format == QStringLiteral("harness")) {
        if (!m_validation.executable) {
            return reply(false, QStringLiteral("NOT_EXECUTABLE"), QStringLiteral("Only a draft that can run exports as a harness file. Export the Studio YAML instead, or fix what the Studio flags first."));
        }
        const QByteArray json = QJsonDocument(QJsonObject::fromVariantMap(m_document.value(QStringLiteral("harness")).toMap())).toJson(QJsonDocument::Indented);
        const QDir folder = QFileInfo(path).dir();
        if (!writeFile(path, json) || !folder.mkpath(QStringLiteral("personalities"))) {
            return reply(false, QStringLiteral("WRITE_FAILED"), QStringLiteral("Couldn't write %1.").arg(QDir::toNativeSeparators(path)));
        }
        const QHash<QString, QString> files = StudioDocument::personalityFiles(m_document);
        for (auto file = files.constBegin(); file != files.constEnd(); ++file) {
            if (!writeFile(folder.filePath(QStringLiteral("personalities/%1.md").arg(file.key())), file.value().toUtf8())) {
                return reply(false, QStringLiteral("WRITE_FAILED"), QStringLiteral("Couldn't write the personality files beside %1.").arg(QDir::toNativeSeparators(path)));
            }
        }
    } else if (!writeFile(path, StudioDocument::toYaml(m_document, true).toUtf8())) {
        return reply(false, QStringLiteral("WRITE_FAILED"), QStringLiteral("Couldn't write %1.").arg(QDir::toNativeSeparators(path)));
    }
    Map out = reply(true);
    out.insert(QStringLiteral("path"), path);
    return out;
}

QVariantMap StudioStore::importFrom(const QString &fileUrl)
{
    const QString path = localPath(fileUrl);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return reply(false, QStringLiteral("READ_FAILED"), QStringLiteral("Couldn't read %1.").arg(QDir::toNativeSeparators(path)));
    }
    const QByteArray bytes = file.readAll();
    const QString name = QFileInfo(path).completeBaseName();
    std::optional<Map> document;
    QString problem;
    const QJsonDocument json = QJsonDocument::fromJson(bytes);
    if (json.isObject()) {
        const Map object = json.object().toVariantMap();
        if (object.value(QStringLiteral("contract")).toString() == StudioDocument::contractName) {
            StudioYaml::Error error;
            document = StudioDocument::fromYaml(StudioYaml::write(object, {}), StudioDocument::blank(name), &error);
            problem = error.message;
        } else {
            // A harness file: its personalities sit beside it, or in the
            // shared agents/personalities next to agents/harnesses.
            const QDir folder = QFileInfo(path).dir();
            QString personalities = folder.filePath(QStringLiteral("personalities"));
            if (!QFileInfo(personalities).isDir()) {
                personalities = QDir(folder.filePath(QStringLiteral(".."))).filePath(QStringLiteral("personalities"));
            }
            document = StudioDocument::fromHarnessFile(object, personalities, &problem);
        }
    } else {
        StudioYaml::Error error;
        document = StudioDocument::fromYaml(QString::fromUtf8(bytes), StudioDocument::blank(name), &error);
        problem = error.line > 0 ? QStringLiteral("Line %1: %2").arg(error.line).arg(error.message) : error.message;
    }
    if (!document) {
        return reply(false, QStringLiteral("INVALID_FILE"), problem.isEmpty() ? QStringLiteral("That file isn't a Studio document or a harness.") : problem);
    }
    const QString id = createDraft(name);
    const Map replaced = applyAll({cmd(QStringLiteral("document.replace"), {{QStringLiteral("document"), *document}})}, QStringLiteral("import"));
    if (!replaced.value(QStringLiteral("ok")).toBool()) {
        archiveDraft(id);
        return replaced;
    }
    m_undo.clear();
    emit historyChanged();
    Map out = reply(true);
    out.insert(QStringLiteral("draftId"), id);
    return out;
}

// --- Selection --------------------------------------------------------------

void StudioStore::pruneSelection()
{
    const auto exists = [this](const QString &reference) {
        const auto target = StudioDocument::parseTarget(reference);
        if (!target) {
            return false;
        }
        if (target->kind == QStringLiteral("relationship")) {
            return !StudioDocument::connectionIdFor(m_document, *target).isEmpty();
        }
        return target->kind == QStringLiteral("swarm") || !StudioDocument::member(m_document, target->member).isEmpty();
    };
    QStringList kept;
    for (const QString &reference : std::as_const(m_selection)) {
        if (exists(reference)) {
            kept.append(reference);
        }
    }
    QStringList keptContext;
    for (const QString &reference : std::as_const(m_contextOverride)) {
        if (exists(reference)) {
            keptContext.append(reference);
        }
    }
    const bool contextChanged = keptContext != m_contextOverride;
    m_contextOverride = keptContext;
    if (kept != m_selection) {
        m_selection = kept;
        emit selectionChanged();
        emit contextRefsChanged();
    } else if (contextChanged) {
        emit contextRefsChanged();
    }
    // The conversation follows the identity, whatever handle it has now:
    // a rename, undo, redo, YAML or batch replacement that gives the handle
    // to another member, or removes the identity, never shows one member's
    // conversation as another's.
    if (!m_talkTarget.isEmpty() && StudioCommands::identityOf(m_document, m_talkTarget) != m_talkUid) {
        QString handle;
        for (const QVariant &item : m_document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("members")).toList()) {
            const QString id = item.toMap().value(QStringLiteral("id")).toString();
            if (!m_talkUid.isEmpty() && StudioCommands::identityOf(m_document, id) == m_talkUid) {
                handle = id;
            }
        }
        m_talkTarget = handle;
        if (handle.isEmpty()) {
            m_talkUid.clear();
            m_conversationId.clear();
            m_talkMessages.clear();
        }
        emit talkChanged();
        emit talkMessagesChanged();
    }
}

void StudioStore::refreshSelected()
{
    Map agentNow;
    Map relationshipNow;
    const QString reference = primary();
    const auto target = StudioDocument::parseTarget(reference);
    if (target && (target->kind == QStringLiteral("agent") || target->kind == QStringLiteral("field"))) {
        agentNow = agent(target->member);
    } else if (target && target->kind == QStringLiteral("relationship")) {
        relationshipNow = m_edges.byId(StudioDocument::connectionIdFor(m_document, *target));
        if (!relationshipNow.isEmpty()) {
            relationshipNow.insert(QStringLiteral("fromName"), m_nodes.byId(relationshipNow.value(QStringLiteral("from")).toString()).value(QStringLiteral("name")));
            relationshipNow.insert(QStringLiteral("toName"), m_nodes.byId(relationshipNow.value(QStringLiteral("to")).toString()).value(QStringLiteral("name")));
        }
    }
    if (agentNow != m_selectedAgent || relationshipNow != m_selectedRelationship) {
        m_selectedAgent = agentNow;
        m_selectedRelationship = relationshipNow;
        emit selectedChanged();
    }
}

void StudioStore::select(const QString &reference, bool additive)
{
    selectMany(reference.isEmpty() ? QStringList() : QStringList{reference}, additive);
}

void StudioStore::selectMany(const QStringList &references, bool additive)
{
    QStringList next = additive ? m_selection : QStringList();
    for (const QString &reference : references) {
        if (!StudioDocument::parseTarget(reference)) {
            continue;
        }
        if (additive && next.contains(reference) && references.size() == 1) {
            next.removeAll(reference);
        } else if (!next.contains(reference)) {
            next.append(reference);
        }
    }
    if (next == m_selection && !m_contextOverridden) {
        return;
    }
    m_selection = next;
    m_contextOverridden = false;
    m_contextOverride.clear();
    pruneSelection();
    refreshSelected();
    emit selectionChanged();
    emit contextRefsChanged();
}

void StudioStore::clearSelection()
{
    selectMany({}, false);
}

bool StudioStore::isSelected(const QString &reference) const
{
    return m_selection.contains(reference);
}

void StudioStore::focusField(const QString &reference)
{
    if (!StudioDocument::parseTarget(reference)) {
        return;
    }
    m_contextOverridden = true;
    m_contextOverride = QStringList{reference};
    emit contextRefsChanged();
}

void StudioStore::removeContextRef(const QString &reference)
{
    QStringList current;
    for (const QVariant &item : contextRefs()) {
        current.append(item.toMap().value(QStringLiteral("reference")).toString());
    }
    current.removeAll(reference);
    m_contextOverridden = true;
    m_contextOverride = current;
    emit contextRefsChanged();
}

QVariantList StudioStore::contextRefs() const
{
    List out;
    const QStringList references = m_contextOverridden ? m_contextOverride : m_selection;
    for (const QString &reference : references) {
        out.append(Map{{QStringLiteral("reference"), reference}, {QStringLiteral("label"), StudioDocument::targetLabel(m_document, reference)}});
    }
    return out;
}

QString StudioStore::labelFor(const QString &reference) const
{
    return StudioDocument::targetLabel(m_document, reference);
}

// --- Reading ----------------------------------------------------------------

QVariantMap StudioStore::agent(const QString &memberId) const
{
    Map out = m_nodes.byId(memberId);
    if (out.isEmpty()) {
        return out;
    }
    const Map member = StudioDocument::member(m_document, memberId);
    const Map engine = member.value(QStringLiteral("engine")).toMap();
    out.insert(QStringLiteral("engine"), engine);
    out.insert(QStringLiteral("budgetMicros"), member.value(QStringLiteral("budgetMicros")));
    out.insert(QStringLiteral("maxAttempts"), member.value(QStringLiteral("maxAttempts")));
    const Map asset = StudioDocument::memberPersonality(m_document, memberId);
    out.insert(QStringLiteral("personality"), asset.value(QStringLiteral("text")).toString());
    out.insert(QStringLiteral("instructions"), asset.value(QStringLiteral("instructions")).toString());
    out.insert(QStringLiteral("extensions"), asset.value(QStringLiteral("extensions")).toMap());
    out.insert(QStringLiteral("agentId"), member.value(QStringLiteral("agentId")));
    out.insert(QStringLiteral("reference"), QStringLiteral("@") + memberId);
    List incoming;
    List outgoing;
    for (int row = 0; row < m_edges.count(); ++row) {
        const Map edge = m_edges.get(row);
        if (edge.value(QStringLiteral("from")).toString() == memberId) {
            outgoing.append(edge);
        } else if (edge.value(QStringLiteral("to")).toString() == memberId) {
            incoming.append(edge);
        }
    }
    out.insert(QStringLiteral("incoming"), incoming);
    out.insert(QStringLiteral("outgoing"), outgoing);
    return out;
}

QString StudioStore::fieldText(const QString &memberId, const QString &field) const
{
    return StudioDocument::fieldText(m_document, memberId, field);
}

QVariantList StudioStore::variants(const QString &memberId, const QString &field) const
{
    return StudioDocument::variantsOf(m_document, memberId, field);
}

QVariantList StudioStore::compareTexts(const QString &before, const QString &after) const
{
    const QStringList a = before.split(QLatin1Char('\n'));
    const QStringList b = after.split(QLatin1Char('\n'));
    const int n = int(qMin<qsizetype>(a.size(), 600));
    const int m = int(qMin<qsizetype>(b.size(), 600));
    QList<QList<int>> table(n + 1, QList<int>(m + 1, 0));
    for (int i = n - 1; i >= 0; --i) {
        for (int j = m - 1; j >= 0; --j) {
            table[i][j] = a.at(i) == b.at(j) ? table[i + 1][j + 1] + 1 : qMax(table[i + 1][j], table[i][j + 1]);
        }
    }
    List out;
    const auto line = [&out](const char *kind, const QString &text) {
        out.append(Map{{QStringLiteral("kind"), QString::fromLatin1(kind)}, {QStringLiteral("text"), text}});
    };
    int i = 0;
    int j = 0;
    while (i < n && j < m) {
        if (a.at(i) == b.at(j)) {
            line("same", a.at(i));
            ++i;
            ++j;
        } else if (table[i + 1][j] >= table[i][j + 1]) {
            line("removed", a.at(i++));
        } else {
            line("added", b.at(j++));
        }
    }
    while (i < n) {
        line("removed", a.at(i++));
    }
    while (j < m) {
        line("added", b.at(j++));
    }
    return out;
}

QVariantList StudioStore::permissionCatalog() const
{
    return AgentPolicy::permissionCatalog();
}

QVariantList StudioStore::libraryScopes() const
{
    List out;
    const Map scopes = m_document.value(QStringLiteral("harness")).toMap().value(QStringLiteral("libraries")).toMap();
    for (auto scope = scopes.constBegin(); scope != scopes.constEnd(); ++scope) {
        out.append(Map{{QStringLiteral("id"), scope.key()}, {QStringLiteral("description"), scope.value().toMap().value(QStringLiteral("description")).toString()}});
    }
    return out;
}

QVariantList StudioStore::commandCatalog() const
{
    return StudioCommands::catalog();
}

QVariantList StudioStore::issuesFor(const QString &reference) const
{
    List out;
    const QString member = referenceOfMember(reference);
    for (const QVariant &item : m_validation.issues) {
        const QString target = item.toMap().value(QStringLiteral("target")).toString();
        if (target == reference || (!member.isEmpty() && referenceOfMember(target) == member && reference == QStringLiteral("@") + member)) {
            out.append(item);
        }
    }
    return out;
}
