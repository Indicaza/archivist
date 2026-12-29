#include "forge_store.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QUrl>

using namespace Forge;

ForgeStore::ForgeStore(Home home, QObject *parent)
    : QObject(parent)
    , m_home(std::move(home))
{
    m_actor.kind = QStringLiteral("human");
    m_actor.name = qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME", QStringLiteral("person")));
    m_home.ensure();
    m_pool.setMaxThreadCount(4);
    m_debounce.setSingleShot(true);
    connect(&m_debounce, &QTimer::timeout, this, &ForgeStore::refresh);
    // The home changes under the window (workers, the command line, agents):
    // watch the folders that matter and poll gently as a fallback, faster
    // while something runs.
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { scheduleRefresh(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { scheduleRefresh(); });
    connect(&m_poll, &QTimer::timeout, this, &ForgeStore::refresh);
    m_poll.start(3000);
    watchHome();
    refresh();
    loadSettings();
}

ForgeStore::~ForgeStore()
{
    ++m_generation;
    m_pool.waitForDone(5000);
}

void ForgeStore::watchHome()
{
    const QStringList folders = {m_home.installationsDir(), m_home.approvalsDir(), m_home.operationsDir(), m_home.path(QStringLiteral("registry"))};
    for (const QString &folder : folders) {
        if (QFileInfo(folder).isDir() && !m_watcher.directories().contains(folder)) {
            m_watcher.addPath(folder);
        }
    }
}

void ForgeStore::run(Call call, std::function<void(const QJsonObject &)> done)
{
    const Home home = m_home;
    const Actor actor = m_actor;
    const quint64 generation = m_generation;
    QPointer<ForgeStore> self(this);
    m_pool.start([home, actor, call = std::move(call), done = std::move(done), self, generation] {
        Service service(home, actor);
        const QJsonObject response = call(service);
        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, done, response, generation] {
                if (self && self->m_generation == generation) {
                    done(response);
                }
            },
            Qt::QueuedConnection);
    });
}

void ForgeStore::act(const QString &action, Call call)
{
    run(std::move(call), [this, action](const QJsonObject &response) {
        emit actionFinished(action, response.toVariantMap());
        refresh();
        loadSelected();
    });
}

void ForgeStore::scheduleRefresh(int delayMs)
{
    m_debounce.start(delayMs);
}

void ForgeStore::refresh()
{
    if (m_statusInFlight) {
        m_statusAgain = true;
        return;
    }
    m_statusInFlight = true;
    run([](Service &s) { return s.status(); },
        [this](const QJsonObject &response) {
            m_statusInFlight = false;
            if (response.value(QStringLiteral("ok")).toBool()) {
                const QVariantMap next = response.value(QStringLiteral("result")).toObject().toVariantMap();
                const bool wasRunning = !activeOperations().isEmpty();
                if (next != m_status) {
                    m_status = next;
                    emit statusChanged();
                }
                const bool running = !activeOperations().isEmpty();
                m_poll.setInterval(running ? 1000 : 3000);
                watchHome();
                // Keep a selection that still exists; otherwise choose
                // Stable, then the newest installation.
                bool exists = false;
                for (const QVariant &v : installations()) {
                    exists = exists || v.toMap().value(QStringLiteral("id")).toString() == m_selectedId;
                }
                if (!exists) {
                    const QString stableId = stable().value(QStringLiteral("id")).toString();
                    const QVariantList all = installations();
                    select(!stableId.isEmpty() ? stableId : all.isEmpty() ? QString() : all.last().toMap().value(QStringLiteral("id")).toString());
                } else if (running || wasRunning) {
                    loadSelected();
                }
                if (!m_operationId.isEmpty()) {
                    loadOperation();
                }
            }
            if (m_statusAgain) {
                m_statusAgain = false;
                scheduleRefresh(50);
            }
        });
}

void ForgeStore::select(const QString &id)
{
    if (id == m_selectedId && !m_selected.isEmpty()) {
        return;
    }
    m_selectedId = id;
    m_selected.clear();
    m_comparison.clear();
    emit selectionChanged();
    emit comparisonChanged();
    loadSelected();
}

void ForgeStore::loadSelected()
{
    if (m_selectedId.isEmpty()) {
        return;
    }
    const QString id = m_selectedId;
    run([id](Service &s) { return s.installation(id); },
        [this, id](const QJsonObject &response) {
            if (id != m_selectedId) {
                return;
            }
            const QVariantMap next = response.value(QStringLiteral("ok")).toBool() ? response.value(QStringLiteral("result")).toObject().toVariantMap() : QVariantMap();
            if (next != m_selected) {
                m_selected = next;
                emit selectionChanged();
            }
        });
}

void ForgeStore::loadComparison(const QString &candidate, const QString &baseline)
{
    run([candidate, baseline](Service &s) { return s.compare(candidate, baseline); },
        [this, candidate](const QJsonObject &response) {
            if (candidate != m_selectedId) {
                return;
            }
            m_comparison = response.toVariantMap();
            emit comparisonChanged();
        });
}

void ForgeStore::selectOperation(const QString &id)
{
    if (id == m_operationId) {
        return;
    }
    m_operationId = id;
    m_operation.clear();
    m_log.clear();
    emit operationChanged();
    loadOperation();
}

void ForgeStore::loadOperation()
{
    if (m_operationId.isEmpty()) {
        return;
    }
    const QString id = m_operationId;
    run(
        [id](Service &s) {
            QJsonObject both = s.operation(id);
            both.insert(QStringLiteral("log"), s.operationLog(id, 48 * 1024).value(QStringLiteral("result")).toObject().value(QStringLiteral("tail")));
            return both;
        },
        [this, id](const QJsonObject &response) {
            if (id != m_operationId) {
                return;
            }
            const QVariantMap op = response.value(QStringLiteral("result")).toObject().toVariantMap();
            const QString log = response.value(QStringLiteral("log")).toString();
            if (op != m_operation || log != m_log) {
                m_operation = op;
                m_log = log;
                emit operationChanged();
            }
        });
}

void ForgeStore::loadSources(const QString &filter)
{
    m_sourcesLoading = true;
    emit sourcesChanged();
    run([filter](Service &s) { return s.sources(filter); },
        [this](const QJsonObject &response) {
            m_sourcesLoading = false;
            m_sources = response.value(QStringLiteral("result")).toObject().value(QStringLiteral("sources")).toArray().toVariantList();
            if (!response.value(QStringLiteral("ok")).toBool()) {
                emit actionFinished(QStringLiteral("sources"), response.toVariantMap());
            }
            emit sourcesChanged();
        });
}

void ForgeStore::fetchSources()
{
    m_sourcesLoading = true;
    emit sourcesChanged();
    run([](Service &s) {
            const QJsonObject fetched = s.fetchSources();
            return fetched.value(QStringLiteral("ok")).toBool() ? s.sources() : fetched;
        },
        [this](const QJsonObject &response) {
            m_sourcesLoading = false;
            if (response.value(QStringLiteral("ok")).toBool()) {
                m_sources = response.value(QStringLiteral("result")).toObject().value(QStringLiteral("sources")).toArray().toVariantList();
            }
            emit actionFinished(QStringLiteral("fetch"), response.toVariantMap());
            emit sourcesChanged();
        });
}

void ForgeStore::resolve(const QString &spec)
{
    m_resolved = QVariantMap{{QStringLiteral("loading"), true}, {QStringLiteral("spec"), spec}};
    emit sourcesChanged();
    run([spec](Service &s) { return s.resolveSource(spec); },
        [this, spec](const QJsonObject &response) {
            if (m_resolved.value(QStringLiteral("spec")).toString() != spec) {
                return;
            }
            m_resolved = response.toVariantMap();
            m_resolved.insert(QStringLiteral("spec"), spec);
            emit sourcesChanged();
        });
}

void ForgeStore::loadStorage()
{
    m_storageLoading = true;
    emit storageChanged();
    run(
        [](Service &s) {
            return QJsonObject{{QStringLiteral("storage"), s.storage(true)}, {QStringLiteral("plan"), s.cleanupPlan()}};
        },
        [this](const QJsonObject &response) {
            m_storageLoading = false;
            m_storage = response.value(QStringLiteral("storage")).toObject().value(QStringLiteral("result")).toObject().toVariantMap();
            m_cleanupPlan = response.value(QStringLiteral("plan")).toObject().value(QStringLiteral("result")).toObject().toVariantMap();
            emit storageChanged();
        });
}

void ForgeStore::loadSettings()
{
    run([](Service &s) { return s.settings(); },
        [this](const QJsonObject &response) {
            m_settings = response.value(QStringLiteral("result")).toObject().toVariantMap();
            emit settingsChanged();
        });
}

void ForgeStore::build(const QString &spec, const QString &channel, const QString &label, bool verifyAfter)
{
    act(QStringLiteral("build"), [=](Service &s) { return s.build(spec, channel, label, verifyAfter); });
}

void ForgeStore::verify(const QString &id, bool lab)
{
    act(QStringLiteral("verify"), [=](Service &s) { return s.verify(id, lab); });
}

void ForgeStore::launch(const QString &id)
{
    act(QStringLiteral("launch"), [=](Service &s) { return s.launch(id); });
}

void ForgeStore::stop(const QString &id)
{
    act(QStringLiteral("stop"), [=](Service &s) { return s.stop(id); });
}

void ForgeStore::cancel(const QString &operationId)
{
    act(QStringLiteral("cancel"), [=](Service &s) { return s.cancel(operationId); });
}

void ForgeStore::promote(const QString &id, bool stopStable, bool launchAfter, const QString &reason)
{
    act(QStringLiteral("promote"), [=](Service &s) { return s.promote(id, stopStable, launchAfter, reason); });
}

void ForgeStore::rollback(const QString &id, bool stopStable, bool launchAfter, const QString &reason)
{
    act(QStringLiteral("rollback"), [=](Service &s) { return s.rollback(id, stopStable, launchAfter, reason); });
}

void ForgeStore::recover(const QString &operationId)
{
    act(QStringLiteral("recover"), [=](Service &s) { return s.recover(operationId); });
}

void ForgeStore::importDevelopmentData(const QString &database, bool replace)
{
    act(QStringLiteral("import"), [=](Service &s) { return s.importDevelopmentData(database, replace); });
}

void ForgeStore::decide(const QString &approvalId, bool approve)
{
    act(QStringLiteral("decide"), [=](Service &s) { return s.decide(approvalId, approve, true); });
}

void ForgeStore::cleanup(const QStringList &items)
{
    run([items](Service &s) { return s.cleanup(QJsonArray::fromStringList(items)); },
        [this](const QJsonObject &response) {
            emit actionFinished(QStringLiteral("cleanup"), response.toVariantMap());
            refresh();
            loadStorage();
        });
}

void ForgeStore::remove(const QString &id)
{
    act(QStringLiteral("remove"), [=](Service &s) { return s.remove(id); });
}

void ForgeStore::setPinned(const QString &id, bool pinned)
{
    act(QStringLiteral("pin"), [=](Service &s) { return s.setPinned(id, pinned); });
}

void ForgeStore::updateSettings(const QVariantMap &changes)
{
    run([changes](Service &s) { return s.updateSettings(QJsonObject::fromVariantMap(changes)); },
        [this](const QJsonObject &response) {
            if (response.value(QStringLiteral("ok")).toBool()) {
                m_settings = response.value(QStringLiteral("result")).toObject().toVariantMap();
                emit settingsChanged();
            }
            emit actionFinished(QStringLiteral("settings"), response.toVariantMap());
            refresh();
        });
}

QString ForgeStore::diagnosticsText(const QString &id)
{
    // Small and local: safe to answer directly.
    Service service(m_home, m_actor);
    return service.diagnostics(id).value(QStringLiteral("result")).toObject().value(QStringLiteral("text")).toString();
}

void ForgeStore::copyText(const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
}

void ForgeStore::revealPath(const QString &path)
{
    const QFileInfo info(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? info.absoluteFilePath() : info.absolutePath()));
}

QString ForgeStore::formatBytes(double bytes) const
{
    if (bytes < 0) {
        return QStringLiteral("—");
    }
    const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int unit = 0;
    while (bytes >= 1024 && unit < 4) {
        bytes /= 1024;
        ++unit;
    }
    return unit == 0 ? QStringLiteral("%1 B").arg(qint64(bytes)) : QStringLiteral("%1 %2").arg(bytes, 0, 'f', bytes < 10 ? 1 : 0).arg(QLatin1String(units[unit]));
}

QString ForgeStore::formatDuration(double ms) const
{
    if (ms < 0) {
        return QStringLiteral("—");
    }
    if (ms < 1000) {
        return QStringLiteral("%1 ms").arg(qint64(ms));
    }
    const qint64 seconds = qint64(ms / 1000);
    if (seconds < 60) {
        return QStringLiteral("%1 s").arg(ms / 1000.0, 0, 'f', seconds < 10 ? 1 : 0);
    }
    if (seconds < 3600) {
        return QStringLiteral("%1 min %2 s").arg(seconds / 60).arg(seconds % 60);
    }
    return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg((seconds % 3600) / 60);
}

QString ForgeStore::relativeTime(const QString &iso) const
{
    const QDateTime then = QDateTime::fromString(iso, Qt::ISODateWithMs).isValid() ? QDateTime::fromString(iso, Qt::ISODateWithMs)
                                                                                    : QDateTime::fromString(iso, Qt::ISODate);
    if (!then.isValid()) {
        return {};
    }
    const qint64 s = then.secsTo(QDateTime::currentDateTimeUtc());
    if (s < 45) {
        return QStringLiteral("just now");
    }
    if (s < 3600) {
        return QStringLiteral("%1 min ago").arg(qMax<qint64>(1, s / 60));
    }
    if (s < 86400) {
        return QStringLiteral("%1 h ago").arg(s / 3600);
    }
    if (s < 7 * 86400) {
        return QStringLiteral("%1 d ago").arg(s / 86400);
    }
    return then.toLocalTime().toString(QStringLiteral("d MMM yyyy"));
}
