#include "tutorial_store.h"

#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QSettings>

namespace
{
const QString completedKey = QStringLiteral("tutorials/completed");
const QString resumeLessonKey = QStringLiteral("tutorials/resumeLesson");
const QString resumeStepKey = QStringLiteral("tutorials/resumeStep");
} // namespace

TutorialStore::TutorialStore(const Tutorials::Catalog *catalog, QSettings *settings, QObject *parent)
    : QObject(parent)
    , m_catalog(catalog ? catalog : &Tutorials::builtIn())
    , m_settings(settings)
{
}

QVariant TutorialStore::value(const QString &key) const
{
    if (m_settings) {
        return m_settings->value(key);
    }
    return QSettings().value(key);
}

void TutorialStore::setValue(const QString &key, const QVariant &value)
{
    if (m_settings) {
        value.isValid() ? m_settings->setValue(key, value) : m_settings->remove(key);
        m_settings->sync();
    } else {
        QSettings settings;
        value.isValid() ? settings.setValue(key, value) : settings.remove(key);
    }
}

QVariantList TutorialStore::lessons() const
{
    return search(QString());
}

QStringList TutorialStore::catalogErrors() const
{
    return m_catalog->errors;
}

QString TutorialStore::tourLessonId() const
{
    for (const Tutorials::Lesson &lesson : m_catalog->lessons) {
        if (lesson.kind == QLatin1String("tour")) {
            return lesson.id;
        }
    }
    return {};
}

QStringList TutorialStore::completed() const
{
    QStringList out;
    for (const QString &id : value(completedKey).toStringList()) {
        if (m_catalog->lesson(id) && !out.contains(id)) {
            out.append(id);
        }
    }
    return out;
}

QString TutorialStore::resumeLessonId() const
{
    const QString id = value(resumeLessonKey).toString();
    return m_catalog->lesson(id) ? id : QString();
}

QString TutorialStore::resumeLessonTitle() const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(resumeLessonId());
    return lesson ? lesson->title : QString();
}

bool TutorialStore::active() const
{
    return !m_lessonId.isEmpty();
}

QString TutorialStore::lessonId() const
{
    return m_lessonId;
}

QString TutorialStore::lessonTitle() const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(m_lessonId);
    return lesson ? lesson->title : QString();
}

int TutorialStore::stepIndex() const
{
    return m_stepIndex;
}

int TutorialStore::stepCount() const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(m_lessonId);
    return lesson ? int(lesson->steps.size()) : 0;
}

QVariantMap TutorialStore::step() const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(m_lessonId);
    if (!lesson || m_stepIndex < 0 || m_stepIndex >= lesson->steps.size()) {
        return {};
    }
    return Tutorials::toVariant(lesson->steps.at(m_stepIndex));
}

bool TutorialStore::enteredForward() const
{
    return m_enteredForward;
}

int TutorialStore::targetRevision() const
{
    return m_targetRevision;
}

QVariantMap TutorialStore::flags() const
{
    return m_flags;
}

QVariantList TutorialStore::search(const QString &query) const
{
    const QStringList done = completed();
    QVariantList out;
    for (const Tutorials::Lesson &lesson : Tutorials::search(*m_catalog, query)) {
        QVariantMap row = Tutorials::toVariant(lesson);
        row.insert(QStringLiteral("completed"), done.contains(lesson.id));
        out.append(row);
    }
    return out;
}

QVariantMap TutorialStore::lesson(const QString &lessonId) const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(lessonId);
    if (!lesson) {
        return {};
    }
    QVariantMap row = Tutorials::toVariant(*lesson);
    row.insert(QStringLiteral("completed"), completed().contains(lessonId));
    return row;
}

QVariantList TutorialStore::steps(const QString &lessonId) const
{
    QVariantList out;
    if (const Tutorials::Lesson *lesson = m_catalog->lesson(lessonId)) {
        for (const Tutorials::Step &step : lesson->steps) {
            out.append(Tutorials::toVariant(step));
        }
    }
    return out;
}

bool TutorialStore::start(const QString &lessonId)
{
    return startIn(lessonId, QStringLiteral("guide"));
}

QString TutorialStore::mode() const
{
    return m_mode;
}

bool TutorialStore::modeAllowed(const QString &lessonId, const QString &mode) const
{
    const Tutorials::Lesson *lesson = m_catalog->lesson(lessonId);
    if (!lesson || lesson->steps.isEmpty() || !Tutorials::modes().contains(mode)) {
        return false;
    }
    return mode == QLatin1String("guide") || Tutorials::demonstrable(*lesson);
}

bool TutorialStore::startIn(const QString &lessonId, const QString &mode)
{
    if (!modeAllowed(lessonId, mode)) {
        return false;
    }
    // A lesson already running ends first, so whatever it was doing (a
    // demonstration's practice arrangement) is wound up before this starts.
    stop();
    m_lessonId = lessonId;
    if (m_mode != mode) {
        m_mode = mode;
        emit modeChanged();
    }
    goTo(0, true);
    return true;
}

bool TutorialStore::setMode(const QString &mode)
{
    if (!active() || !modeAllowed(m_lessonId, mode)) {
        return false;
    }
    if (m_mode != mode) {
        m_mode = mode;
        emit modeChanged();
    }
    return true;
}

bool TutorialStore::resume()
{
    const QString id = resumeLessonId();
    const Tutorials::Lesson *lesson = m_catalog->lesson(id);
    if (!lesson || lesson->steps.isEmpty()) {
        return false;
    }
    const int saved = qBound(0, value(resumeStepKey).toInt(), int(lesson->steps.size()) - 1);
    // A paused lesson always resumes in Guide.
    stop();
    m_lessonId = id;
    setValue(resumeLessonKey, {});
    setValue(resumeStepKey, {});
    goTo(saved, true);
    emit progressChanged();
    return true;
}

void TutorialStore::goTo(int index, bool forward)
{
    m_stepIndex = index;
    m_enteredForward = forward;
    emit lessonChanged();
}

void TutorialStore::next()
{
    if (!active()) {
        return;
    }
    if (m_stepIndex + 1 < stepCount()) {
        goTo(m_stepIndex + 1, true);
        return;
    }
    const QString finished = m_lessonId;
    QStringList done = completed();
    if (!done.contains(finished)) {
        done.append(finished);
        setValue(completedKey, done);
    }
    if (resumeLessonId() == finished) {
        setValue(resumeLessonKey, {});
        setValue(resumeStepKey, {});
    }
    emit progressChanged();
    stop();
    emit lessonFinished(finished);
}

void TutorialStore::back()
{
    if (active() && m_stepIndex > 0) {
        goTo(m_stepIndex - 1, false);
    }
}

void TutorialStore::pause()
{
    if (!active()) {
        return;
    }
    setValue(resumeLessonKey, m_lessonId);
    setValue(resumeStepKey, m_stepIndex);
    emit progressChanged();
    stop();
}

void TutorialStore::exit()
{
    stop();
}

void TutorialStore::stop()
{
    if (!active()) {
        return;
    }
    m_lessonId.clear();
    m_stepIndex = -1;
    m_enteredForward = true;
    emit lessonChanged();
    if (m_mode != QLatin1String("guide")) {
        m_mode = QStringLiteral("guide");
        emit modeChanged();
    }
}

void TutorialStore::resetProgress()
{
    setValue(completedKey, {});
    setValue(resumeLessonKey, {});
    setValue(resumeStepKey, {});
    emit progressChanged();
}

void TutorialStore::registerTarget(const QString &targetId, QObject *item)
{
    if (targetId.isEmpty() || !item) {
        return;
    }
    QList<QPointer<QObject>> &list = m_targets[targetId];
    list.removeIf([](const QPointer<QObject> &entry) { return entry.isNull(); });
    for (const QPointer<QObject> &entry : list) {
        if (entry == item) {
            return;
        }
    }
    list.append(item);
    ++m_targetRevision;
    emit targetsChanged();
}

void TutorialStore::unregisterTarget(const QString &targetId, QObject *item)
{
    auto found = m_targets.find(targetId);
    if (found == m_targets.end()) {
        return;
    }
    found->removeIf([item](const QPointer<QObject> &entry) { return entry.isNull() || entry == item; });
    if (found->isEmpty()) {
        m_targets.erase(found);
    }
    ++m_targetRevision;
    emit targetsChanged();
}

QVariantList TutorialStore::targets(const QString &targetId) const
{
    QVariantList out;
    for (const QPointer<QObject> &entry : m_targets.value(targetId)) {
        if (entry) {
            out.append(QVariant::fromValue(entry.data()));
        }
    }
    return out;
}

QStringList TutorialStore::targetIds() const
{
    QStringList out;
    for (auto it = m_targets.cbegin(); it != m_targets.cend(); ++it) {
        if (!targets(it.key()).isEmpty()) {
            out.append(it.key());
        }
    }
    out.sort();
    return out;
}

void TutorialStore::setFlag(const QString &name, bool value)
{
    if (name.isEmpty() || m_flags.value(name).toBool() == value) {
        return;
    }
    if (value) {
        m_flags.insert(name, true);
    } else {
        m_flags.remove(name);
    }
    emit flagsChanged();
}

bool TutorialStore::flag(const QString &name) const
{
    return m_flags.value(name).toBool();
}
