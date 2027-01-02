#include "App/Services/ui_lab.h"

#include "Core/Domains/Chats/chat_repository.h"
#include "Core/Domains/Collections/collection_repository.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Support/app_profile.h"
#include "Core/core_runtime.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QMutexLocker>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QtEnvironmentVariables>

namespace
{
QObject *findUnder(QQuickItem *item, const QString &objectName)
{
    if (!item) {
        return nullptr;
    }
    if (item->objectName() == objectName) {
        return item;
    }
    const QList<QQuickItem *> children = item->childItems();
    for (QQuickItem *child : children) {
        if (QObject *found = findUnder(child, objectName)) {
            return found;
        }
    }
    return nullptr;
}

// The first shown item with this objectName (and, when `property` is set,
// that property equal to `value`). Hidden subtrees are skipped.
QObject *findShownUnder(QQuickItem *item, const QString &objectName, const QByteArray &property, const QVariant &value)
{
    if (!item || !item->isVisible()) {
        return nullptr;
    }
    if (item->objectName() == objectName && item->width() > 0 && item->height() > 0
        && (property.isEmpty() || item->property(property.constData()) == value)) {
        return item;
    }
    const QList<QQuickItem *> children = item->childItems();
    for (QQuickItem *child : children) {
        if (QObject *found = findShownUnder(child, objectName, property, value)) {
            return found;
        }
    }
    return nullptr;
}

QVariantMap check(const QString &name, const QString &path)
{
    return {
        {QStringLiteral("name"), name},
        {QStringLiteral("path"), path},
        {QStringLiteral("insideProfile"), AppProfile::contains(path)},
    };
}
} // namespace

UiLab::UiLab(QObject *parent)
    : QObject(parent)
{
    m_clock.start();
    m_probe.setTimerType(Qt::PreciseTimer);
    m_probe.setInterval(kProbeMs);
    connect(&m_probe, &QTimer::timeout, this, &UiLab::probe);
}

UiLab::~UiLab()
{
    if (m_sinkInstalled) {
        LiveEvents::setSink(nullptr);
    }
}

bool UiLab::requested()
{
    return !qEnvironmentVariable("ARCHIVIST_UI_LAB_SCENARIO").trimmed().isEmpty();
}

bool UiLab::load(const QString &databasePath, QString *error)
{
    m_databasePath = databasePath;
    m_outputPath = qEnvironmentVariable("ARCHIVIST_UI_LAB_OUTPUT").trimmed();

    if (!AppProfile::active()) {
        *error = QStringLiteral("ARCHIVIST_PROFILE_DIR is not set; the UI Lab only runs in a disposable profile.");
        return false;
    }
    if (m_outputPath.isEmpty()) {
        *error = QStringLiteral("ARCHIVIST_UI_LAB_OUTPUT is not set.");
        return false;
    }
    const QVariantMap report = isolation();
    if (!report.value(QStringLiteral("ok")).toBool()) {
        *error = QStringLiteral("Storage is not isolated in the test profile: ")
            + QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(report)).toJson(QJsonDocument::Compact));
        return false;
    }

    QFile file(qEnvironmentVariable("ARCHIVIST_UI_LAB_SCENARIO"));
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Cannot read the scenario: ") + file.errorString();
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!document.isObject()) {
        *error = QStringLiteral("The scenario is not a JSON object: ") + parseError.errorString();
        return false;
    }
    m_scenario = document.object().toVariantMap();

    // From here on, what the app reports through LiveEvents is collected
    // (startup included). The live recorder refuses to start meanwhile.
    if (!LiveEvents::recording()) {
        LiveEvents::setSink(this);
        m_sinkInstalled = true;
    }
    m_lastProbeNs = LiveEvents::nowNs();
    m_probe.start();
    return true;
}

double UiLab::nowMs() const
{
    return LiveEvents::nowNs() / 1e6;
}

void UiLab::setAction(int index)
{
    m_action.store(index, std::memory_order_relaxed);
}

void UiLab::probe()
{
    const qint64 now = LiveEvents::nowNs();
    const double lateMs = (now - m_lastProbeNs) / 1e6 - kProbeMs;
    m_lastProbeNs = now;
    if (lateMs < kStallMs) {
        return;
    }
    QMutexLocker lock(&m_eventsMutex);
    if (m_stalls.size() >= kMaxStalls) {
        ++m_dropped;
        return;
    }
    // The stall ended now and began about lateMs earlier.
    m_stalls.append({
        {QStringLiteral("atMs"), now / 1e6 - lateMs},
        {QStringLiteral("lateMs"), lateMs},
        {QStringLiteral("action"), m_action.load(std::memory_order_relaxed)},
    });
}

void UiLab::addEvent(LiveEvents::Event event)
{
    const int action = m_action.load(std::memory_order_relaxed);
    QMutexLocker lock(&m_eventsMutex);
    if (m_events.size() >= kMaxEvents) {
        ++m_dropped;
        return;
    }
    m_events.append({std::move(event), action});
}

bool UiLab::openSpan(LiveEvents::Event event)
{
    const int action = m_action.load(std::memory_order_relaxed);
    QMutexLocker lock(&m_eventsMutex);
    if (m_events.size() + m_open.size() >= kMaxEvents) {
        ++m_dropped;
        return false;
    }
    const quint64 id = event.id;
    m_open.insert(id, {std::move(event), action});
    return true;
}

void UiLab::closeSpan(quint64 id, qint64 endNs, int ok, const QVariantMap &fields)
{
    QMutexLocker lock(&m_eventsMutex);
    auto it = m_open.find(id);
    if (it == m_open.end()) {
        return;
    }
    Recorded recorded = it.value();
    m_open.erase(it);
    recorded.event.endNs = endNs;
    recorded.event.ok = ok;
    for (auto field = fields.constBegin(); field != fields.constEnd() && recorded.event.fields.size() < LiveEvents::kMaxFields; ++field) {
        recorded.event.fields.insert(field.key(), field.value());
    }
    m_events.append(std::move(recorded));
}

QVariantMap UiLab::operations() const
{
    QMutexLocker lock(&m_eventsMutex);
    QVariantList list;
    list.reserve(m_events.size());
    auto toMap = [](const Recorded &recorded) {
        const LiveEvents::Event &event = recorded.event;
        QVariantMap entry{
            {QStringLiteral("kind"), event.kind},
            {QStringLiteral("category"), event.category},
            {QStringLiteral("name"), event.name},
            {QStringLiteral("startMs"), event.startNs / 1e6},
            {QStringLiteral("action"), recorded.action},
        };
        entry.insert(QStringLiteral("endMs"), event.endNs >= 0 ? QVariant(event.endNs / 1e6) : QVariant());
        entry.insert(QStringLiteral("ok"), event.ok < 0 ? QVariant() : QVariant(event.ok == 1));
        if (!event.fields.isEmpty()) {
            entry.insert(QStringLiteral("fields"), event.fields);
        }
        if (event.id) {
            entry.insert(QStringLiteral("id"), event.id);
        }
        if (event.parent) {
            entry.insert(QStringLiteral("parent"), event.parent);
        }
        if (!event.thread.isEmpty()) {
            entry.insert(QStringLiteral("thread"), event.thread);
        }
        return entry;
    };
    for (const Recorded &recorded : m_events) {
        list.append(toMap(recorded));
    }
    QVariantList open;
    for (const Recorded &recorded : m_open) {
        open.append(toMap(recorded));
    }
    QVariantList stalls;
    for (const QVariantMap &stall : m_stalls) {
        stalls.append(stall);
    }
    return {
        {QStringLiteral("clock"), QStringLiteral("LiveEvents::nowNs (monotonic, ms since the process first read it)")},
        {QStringLiteral("collecting"), m_sinkInstalled},
        {QStringLiteral("probeMs"), kProbeMs},
        {QStringLiteral("stallMs"), kStallMs},
        {QStringLiteral("operations"), list},
        {QStringLiteral("open"), open},
        {QStringLiteral("stalls"), stalls},
        {QStringLiteral("dropped"), m_dropped},
    };
}

void UiLab::attachWindow(QObject *window)
{
    auto *quickWindow = qobject_cast<QQuickWindow *>(window);
    if (!quickWindow || m_window == quickWindow) {
        return;
    }
    m_window = quickWindow;
    connect(quickWindow, &QQuickWindow::frameSwapped, this, [this]() {
        const double now = nowMs();
        QMutexLocker lock(&m_framesMutex);
        if (m_frames.isEmpty()) {
            LiveEvents::marker(QStringLiteral("startup"), QStringLiteral("first-frame"));
        }
        m_frames.append(now);
    }, Qt::DirectConnection);
}

QVariantMap UiLab::frames(double fromMs, double toMs) const
{
    QMutexLocker lock(&m_framesMutex);
    int count = 0;
    double first = -1;
    double last = -1;
    double previous = -1;
    double maxInterval = 0;
    for (double frame : m_frames) {
        if (frame <= fromMs || frame > toMs) {
            continue;
        }
        if (count == 0) {
            first = frame - fromMs;
        } else {
            maxInterval = qMax(maxInterval, frame - previous);
        }
        previous = frame;
        last = frame - fromMs;
        ++count;
    }
    QVariantMap result{{QStringLiteral("count"), count}};
    result.insert(QStringLiteral("firstMs"), count ? QVariant(first) : QVariant());
    result.insert(QStringLiteral("lastMs"), count ? QVariant(last) : QVariant());
    result.insert(QStringLiteral("maxIntervalMs"), count > 1 ? QVariant(maxInterval) : QVariant());
    return result;
}

double UiLab::lastFrameMs() const
{
    QMutexLocker lock(&m_framesMutex);
    return m_frames.isEmpty() ? -1 : m_frames.last();
}

bool UiLab::profileFileExists(const QString &name) const
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9._-]+$"));
    if (!AppProfile::active() || !plain.match(name).hasMatch() || name.startsWith(QLatin1Char('.'))) {
        return false;
    }
    return QFileInfo::exists(QDir(AppProfile::directory()).filePath(name));
}

QVariantMap UiLab::isolation() const
{
    const QVariantList checks{
        check(QStringLiteral("database"), m_databasePath),
        check(QStringLiteral("settings"), QSettings().fileName()),
        check(QStringLiteral("appData"), AppProfile::dataLocation()),
        check(QStringLiteral("cache"), AppProfile::cacheLocation()),
        check(QStringLiteral("qmlCache"), qEnvironmentVariable("QML_DISK_CACHE_PATH")),
        check(QStringLiteral("pipelineCache"), qEnvironmentVariable("QSG_RHI_PIPELINE_CACHE_SAVE")),
    };
    bool ok = AppProfile::active();
    for (const QVariant &entry : checks) {
        ok = ok && entry.toMap().value(QStringLiteral("insideProfile")).toBool();
    }
    return {
        {QStringLiteral("ok"), ok},
        {QStringLiteral("profileDir"), AppProfile::directory()},
        {QStringLiteral("checks"), checks},
    };
}

QString UiLab::fixtureMessage(quint32 seed, int index)
{
    // A small deterministic generator (no std:: distributions, whose output
    // differs between standard libraries).
    quint32 state = seed * 2654435761u + static_cast<quint32>(index) * 40503u + 1u;
    auto next = [&state]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    static const QStringList words{
        QStringLiteral("archive"), QStringLiteral("layout"), QStringLiteral("render"), QStringLiteral("panel"),
        QStringLiteral("signal"), QStringLiteral("model"), QStringLiteral("thread"), QStringLiteral("index"),
        QStringLiteral("frame"), QStringLiteral("cache"), QStringLiteral("library"), QStringLiteral("delegate"),
        QStringLiteral("binding"), QStringLiteral("workspace"), QStringLiteral("query"), QStringLiteral("token"),
    };
    auto sentence = [&](int length) {
        QStringList parts;
        for (int i = 0; i < length; ++i) {
            parts.append(words.at(static_cast<int>(next() % words.size())));
        }
        QString text = parts.join(QLatin1Char(' '));
        text[0] = text[0].toUpper();
        return text + QLatin1Char('.');
    };
    QStringList blocks;
    const bool assistant = index % 2 == 1;
    if (!assistant) {
        blocks.append(sentence(8 + static_cast<int>(next() % 20)));
        return blocks.join(QStringLiteral("\n\n"));
    }
    switch (index % 10) {
    case 1: // a long paragraph
        for (int i = 0; i < 12; ++i) {
            blocks.append(sentence(14 + static_cast<int>(next() % 10)));
        }
        return blocks.join(QLatin1Char(' '));
    case 3: { // Markdown: heading, list, emphasis
        blocks.append(QStringLiteral("## ") + sentence(4));
        QStringList list;
        for (int i = 0; i < 8; ++i) {
            list.append(QStringLiteral("- **") + words.at(i * 2) + QStringLiteral("**: ") + sentence(10));
        }
        blocks.append(list.join(QLatin1Char('\n')));
        blocks.append(sentence(20));
        return blocks.join(QStringLiteral("\n\n"));
    }
    case 5: { // a code block
        blocks.append(sentence(12));
        QStringList code{QStringLiteral("```cpp")};
        for (int i = 0; i < 24; ++i) {
            code.append(QStringLiteral("    auto %1_%2 = load(%3, %4);").arg(words.at(static_cast<int>(next() % words.size()))).arg(i).arg(next() % 1000).arg(next() % 100));
        }
        code.append(QStringLiteral("```"));
        blocks.append(code.join(QLatin1Char('\n')));
        return blocks.join(QStringLiteral("\n\n"));
    }
    default:
        blocks.append(sentence(20 + static_cast<int>(next() % 30)));
        blocks.append(sentence(20 + static_cast<int>(next() % 30)));
        return blocks.join(QStringLiteral("\n\n"));
    }
}

bool UiLab::seedChats(const QVariantMap &spec)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core || !AppProfile::active() || !AppProfile::contains(core->databasePath())) {
        m_seed = {{QStringLiteral("state"), QStringLiteral("failed")}, {QStringLiteral("error"), QStringLiteral("no test-profile database")}};
        return false;
    }
    m_seed = {{QStringLiteral("state"), QStringLiteral("running")}};
    const QString libraryRoot = QDir(AppProfile::directory()).filePath(QStringLiteral("ui-lab-library"));
    QDir().mkpath(libraryRoot);
    const quint32 seed = spec.value(QStringLiteral("seed"), 1).toUInt();
    const QVariantList chats = spec.value(QStringLiteral("chats")).toList();
    // Optional: a Collection holding the UI Lab Library, as most people
    // have one selected (chat scroll positions are kept per Collection).
    const QString collectionName = spec.value(QStringLiteral("collection")).toString().trimmed();
    // A synthetic Library for retrieval: small deterministic notes, written
    // here and indexed (scan) once the conversations exist.
    const int files = qBound(0, spec.value(QStringLiteral("files")).toInt(), 2000);
    for (int index = 0; index < files; ++index) {
        QFile file(QDir(libraryRoot).filePath(QStringLiteral("note-%1.md").arg(index, 4, 10, QLatin1Char('0'))));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QString body = QStringLiteral("# Note %1\n\n").arg(index);
            for (int paragraph = 0; paragraph < 4; ++paragraph) {
                body += fixtureMessage(seed + 101, index * 4 + paragraph) + QStringLiteral("\n\n");
            }
            file.write(body.toUtf8());
        }
    }
    core->write(
        [libraryRoot, seed, chats, collectionName](CoreDatabase &database) {
            LiveEvents::Scope live(QStringLiteral("ui-lab"), QStringLiteral("seed-chats"));
            const QVariantMap library = LibraryRepository::createLibrary(database, {
                {QStringLiteral("rootPath"), libraryRoot},
                {QStringLiteral("name"), QStringLiteral("UI Lab")},
            });
            const QString libraryId = library.value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            QVariantMap ids;
            int total = 0;
            for (const QVariant &entry : chats) {
                const QVariantMap chat = entry.toMap();
                const QVariantMap created = ChatRepository::createChat(database, {
                    {QStringLiteral("libraryId"), libraryId},
                    {QStringLiteral("title"), chat.value(QStringLiteral("title")).toString()},
                });
                const QString chatId = created.value(QStringLiteral("id")).toString();
                const int count = qBound(0, chat.value(QStringLiteral("messages")).toInt(), 5000);
                for (int index = 0; index < count; ++index) {
                    ChatRepository::insertMessage(database, chatId, index % 2 ? QStringLiteral("assistant") : QStringLiteral("user"),
                                                  fixtureMessage(seed, index), QStringLiteral("complete"));
                }
                total += count;
                ids.insert(chat.value(QStringLiteral("key")).toString(), chatId);
            }
            // Nothing selected, so the scenario chooses what opens first.
            ChatRepository::selectChat(database, QString());
            QVariantMap seeded{{QStringLiteral("chats"), ids}, {QStringLiteral("messages"), total}, {QStringLiteral("libraryId"), libraryId}};
            if (!collectionName.isEmpty()) {
                const QVariantMap collection = CollectionRepository::createCollection(database, {
                    {QStringLiteral("name"), collectionName},
                    {QStringLiteral("libraryIds"), QStringList{libraryId}},
                });
                seeded.insert(QStringLiteral("collectionId"), collection.value(QStringLiteral("id")).toString());
            }
            return QVariant(seeded);
        },
        this,
        [this, files](const CoreResult &result) {
            if (!result.ok) {
                m_seed = {{QStringLiteral("state"), QStringLiteral("failed")}, {QStringLiteral("error"), result.errorMessage}};
                return;
            }
            QVariantMap seeded = result.value.toMap();
            if (files == 0) {
                seeded.insert(QStringLiteral("state"), QStringLiteral("done"));
                m_seed = seeded;
                return;
            }
            // Indexing opens its own transactions, so it can't run inside
            // the write above.
            CoreRuntime *core = CoreRuntime::active();
            const QString libraryId = seeded.value(QStringLiteral("libraryId")).toString();
            if (!core || libraryId.isEmpty()) {
                m_seed = {{QStringLiteral("state"), QStringLiteral("failed")}, {QStringLiteral("error"), QStringLiteral("no library to index")}};
                return;
            }
            core->run(
                [libraryId](CoreDatabase &database) {
                    LiveEvents::Scope live(QStringLiteral("ui-lab"), QStringLiteral("index-library"));
                    return QVariant(LibraryFiles::scan(database, libraryId));
                },
                this,
                [this, seeded, files](const CoreResult &scanned) mutable {
                    if (!scanned.ok) {
                        m_seed = {{QStringLiteral("state"), QStringLiteral("failed")}, {QStringLiteral("error"), scanned.errorMessage}};
                        return;
                    }
                    seeded.insert(QStringLiteral("files"), files);
                    seeded.insert(QStringLiteral("state"), QStringLiteral("done"));
                    m_seed = seeded;
                },
                "ui-lab.index-library");
        },
        "ui-lab.seed-chats");
    return true;
}

namespace
{
bool isAnimation(const QObject *object)
{
    for (const QMetaObject *type = object->metaObject(); type; type = type->superClass()) {
        if (qstrcmp(type->className(), "QQuickAbstractAnimation") == 0) {
            return true;
        }
    }
    return false;
}

QQuickItem *owningItem(QObject *object)
{
    for (QObject *parent = object->parent(); parent; parent = parent->parent()) {
        if (auto *item = qobject_cast<QQuickItem *>(parent)) {
            return item;
        }
    }
    return nullptr;
}

void collectAnimations(QObject *object, QSet<QObject *> &seen, QVariantList &found)
{
    if (!object || seen.contains(object)) {
        return;
    }
    seen.insert(object);

    // An animation inside a running group is driven by the group: report
    // only the outermost one.
    if (isAnimation(object)) {
        if (object->property("running").toBool()) {
            const QQmlContext *context = QQmlEngine::contextForObject(object);
            const QQuickItem *item = owningItem(object);
            found.append(QVariantMap{
                {QStringLiteral("type"), QString::fromLatin1(object->metaObject()->className()).section(QLatin1Char('_'), 0, 0)},
                {QStringLiteral("file"), context ? context->baseUrl().fileName() : QString()},
                {QStringLiteral("property"), object->property("property").toString()},
                {QStringLiteral("itemVisible"), item ? item->isVisible() : false},
            });
        }
        return;
    }

    for (QObject *child : object->children()) {
        collectAnimations(child, seen, found);
    }
    if (auto *item = qobject_cast<QQuickItem *>(object)) {
        for (QQuickItem *child : item->childItems()) {
            collectAnimations(child, seen, found);
        }
    }
}
} // namespace

QVariantList UiLab::runningAnimations() const
{
    QVariantList found;
    if (m_window) {
        QSet<QObject *> seen;
        collectAnimations(m_window->contentItem(), seen, found);
    }
    return found;
}

QObject *UiLab::findItem(const QString &objectName) const
{
    return m_window ? findUnder(m_window->contentItem(), objectName) : nullptr;
}

QObject *UiLab::findShownItem(const QString &objectName, const QString &property, const QVariant &value) const
{
    return m_window ? findShownUnder(m_window->contentItem(), objectName, property.toUtf8(), value) : nullptr;
}

bool UiLab::mouse(const QString &type, double sceneX, double sceneY)
{
    if (!m_window) {
        return false;
    }
    QEvent::Type eventType = QEvent::MouseMove;
    Qt::MouseButton button = Qt::NoButton;
    if (type == QLatin1String("press")) {
        eventType = QEvent::MouseButtonPress;
        button = Qt::LeftButton;
        m_buttonDown = true;
    } else if (type == QLatin1String("release")) {
        eventType = QEvent::MouseButtonRelease;
        button = Qt::LeftButton;
        m_buttonDown = false;
    } else if (type != QLatin1String("move")) {
        return false;
    }
    const QPointF scene(sceneX, sceneY);
    const QPointF global = m_window->mapToGlobal(scene);
    QMouseEvent event(eventType, scene, scene, global, button,
                      m_buttonDown ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    event.setTimestamp(static_cast<quint64>(m_clock.elapsed()));
    QCoreApplication::sendEvent(m_window, &event);
    return event.isAccepted();
}

bool UiLab::wheelBurst(double sceneX, double sceneY, int angleDelta, int count, int intervalMs)
{
    if (!m_window || count <= 0) {
        return false;
    }
    const QPointF scene(sceneX, sceneY);
    const QPointer<QQuickWindow> window = m_window;
    for (int n = 0; n < count; ++n) {
        QTimer::singleShot(std::max(0, intervalMs) * n, this, [this, window, scene, angleDelta]() {
            if (!window) {
                return;
            }
            QWheelEvent event(scene, window->mapToGlobal(scene), QPoint(), QPoint(0, angleDelta), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            event.setTimestamp(static_cast<quint64>(m_clock.elapsed()));
            QCoreApplication::sendEvent(window, &event);
        });
    }
    return true;
}

bool UiLab::writeResult(const QVariantMap &result)
{
    QSaveFile file(m_outputPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(QJsonObject::fromVariantMap(result)).toJson(QJsonDocument::Indented));
    return file.commit();
}

void UiLab::log(const QString &message) const
{
    qInfo().noquote() << "[UiLab]" << message;
}

void UiLab::finish(int exitCode)
{
    QTimer::singleShot(0, qApp, [exitCode]() { QCoreApplication::exit(exitCode); });
}
