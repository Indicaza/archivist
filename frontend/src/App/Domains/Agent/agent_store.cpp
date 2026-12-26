#include "agent_store.h"

#include "Core/Domains/Agents/agent_policy.h"
#include "Core/Domains/Agents/agent_portable.h"
#include "Core/Domains/Agents/agent_repository.h"
#include "Core/Domains/Agents/agent_versions.h"
#include "Core/Domains/Orchestration/agent_tasks.h"
#include "Core/Domains/Orchestration/task_lifecycle.h"
#include "Core/Domains/Skills/skill_registry.h"
#include "Core/Support/app_profile.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <optional>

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
{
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

QVariantList AgentStore::skillCatalog() const
{
    QVariantList result;
    for (const SkillPackage::Package &package : SkillRegistry::discover({})) {
        result.append(QVariantMap{
            {QStringLiteral("name"), package.name},
            {QStringLiteral("description"), package.description},
            {QStringLiteral("source"), package.source},
            {QStringLiteral("trusted"), package.trusted()},
            {QStringLiteral("version"), package.version()},
            {QStringLiteral("hash"), package.hash},
            {QStringLiteral("valid"), package.valid()},
            {QStringLiteral("problems"), package.problems},
        });
    }
    return result;
}

QVariantMap AgentStore::importSkill(const QString &folderUrl)
{
    const QUrl url(folderUrl);
    QString path = url.isLocalFile() ? url.toLocalFile() : folderUrl;
    if (QFileInfo(path).isFile()) {
        path = QFileInfo(path).absolutePath();
    }
    QString error;
    const SkillPackage::Package package = SkillRegistry::import(path, false, &error);
    if (!error.isEmpty()) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("name"), package.name}};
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
            clearAvatar(agentId);
            emit agentDeleted(agentId, value.toInt());
        }
    );
}

namespace
{
constexpr int kAvatarPixels = 256;

QString avatarFolder()
{
    return QDir(AppProfile::dataLocation()).filePath(QStringLiteral("agent-avatars"));
}

bool isAgentId(const QString &agentId)
{
    static const QRegularExpression uuid(QStringLiteral("^[0-9a-fA-F-]{36}$"));
    return uuid.match(agentId).hasMatch();
}

// The chosen image as a circular portrait: centre-cropped to a square,
// scaled, outside the circle transparent. nullopt with a reason.
std::optional<QImage> circularPortrait(const QString &path, QString *reason)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (size.isValid() && (size.width() > 12000 || size.height() > 12000)) {
        *reason = QStringLiteral("That image is too large.");
        return std::nullopt;
    }
    const QImage source = reader.read();
    if (source.isNull()) {
        *reason = QStringLiteral("That file isn't an image Archivist can read.");
        return std::nullopt;
    }
    const int side = std::min(source.width(), source.height());
    const QImage square = source.copy((source.width() - side) / 2, (source.height() - side) / 2, side, side)
                              .scaled(kAvatarPixels, kAvatarPixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage out(kAvatarPixels, kAvatarPixels, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath circle;
    circle.addEllipse(QRectF(0, 0, kAvatarPixels, kAvatarPixels));
    painter.setClipPath(circle);
    painter.drawImage(0, 0, square);
    painter.end();
    return out;
}
}

QString AgentStore::avatarUrl(const QString &agentId) const
{
    if (!isAgentId(agentId)) {
        return {};
    }
    const QString path = QDir(avatarFolder()).filePath(agentId + QStringLiteral(".png"));
    if (!QFileInfo::exists(path)) {
        return {};
    }
    // The revision makes a changed image reload instead of the cached one.
    return QUrl::fromLocalFile(path).toString() + QStringLiteral("?v=%1").arg(m_avatarRevision);
}

QVariantMap AgentStore::setAvatar(const QString &agentId, const QString &fileUrl)
{
    if (!isAgentId(agentId)) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), QStringLiteral("Save the Agent first.")}};
    }
    QString reason;
    const auto portrait = circularPortrait(localPath(fileUrl), &reason);
    if (!portrait) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), reason}};
    }
    QDir().mkpath(avatarFolder());
    const QString path = QDir(avatarFolder()).filePath(agentId + QStringLiteral(".png"));
    if (!portrait->save(path, "PNG")) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), QStringLiteral("The image couldn't be saved.")}};
    }
    m_avatarRevision += 1;
    emit avatarsChanged();
    return {{QStringLiteral("ok"), true}, {QStringLiteral("url"), avatarUrl(agentId)}};
}

void AgentStore::clearAvatar(const QString &agentId)
{
    if (isAgentId(agentId) && QFile::remove(QDir(avatarFolder()).filePath(agentId + QStringLiteral(".png")))) {
        m_avatarRevision += 1;
        emit avatarsChanged();
    }
}

QVariantMap AgentStore::previewAvatar(const QString &fileUrl)
{
    QString reason;
    const auto portrait = circularPortrait(localPath(fileUrl), &reason);
    if (!portrait) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), reason}};
    }
    static QTemporaryDir previews;
    const QString path = previews.filePath(QStringLiteral("preview-%1.png").arg(++m_avatarRevision));
    if (!previews.isValid() || !portrait->save(path, "PNG")) {
        return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), QStringLiteral("The image couldn't be prepared.")}};
    }
    return {{QStringLiteral("ok"), true}, {QStringLiteral("url"), QUrl::fromLocalFile(path).toString()}, {QStringLiteral("source"), fileUrl}};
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
