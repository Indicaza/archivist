#include "tutorial_store.h"

#include "Core/Domains/Tutorials/lesson_composer.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <QSettings>

namespace
{
const QString completedKey = QStringLiteral("tutorials/completed");
const QString resumeLessonKey = QStringLiteral("tutorials/resumeLesson");
const QString resumeStepKey = QStringLiteral("tutorials/resumeStep");
const QString savedLessonsKey = QStringLiteral("tutorials/savedLessons");
} // namespace

TutorialStore::TutorialStore(const Tutorials::Catalog *catalog, QSettings *settings, QObject *parent)
    : QObject(parent)
    , m_catalog(catalog ? catalog : &Tutorials::builtIn())
    , m_settings(settings)
{
    // Lessons the person saved from chat come back with the profile.
    const QJsonArray saved = QJsonDocument::fromJson(value(savedLessonsKey).toByteArray()).array();
    for (const QJsonValue &item : saved) {
        const Tutorials::Lesson lesson = Tutorials::lessonFromJson(item.toObject());
        if (!lesson.id.isEmpty() && !m_catalog->lesson(lesson.id)) {
            Tutorials::Composed::add(lesson, true);
        }
    }
}

const Tutorials::Lesson *TutorialStore::lessonById(const QString &lessonId) const
{
    if (const Tutorials::Lesson *lesson = m_catalog->lesson(lessonId)) {
        return lesson;
    }
    // A composed lesson: a copy, kept so the pointer stays valid.
    const std::optional<Tutorials::Lesson> composed = Tutorials::Composed::find(lessonId);
    if (!composed) {
        return nullptr;
    }
    auto &slot = m_composed[lessonId];
    slot = *composed;
    return &slot;
}

Tutorials::Catalog TutorialStore::catalogWithSaved() const
{
    Tutorials::Catalog catalog = *m_catalog;
    catalog.lessons.append(Tutorials::Composed::saved());
    return catalog;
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
        if (lessonById(id) && !out.contains(id)) {
            out.append(id);
        }
    }
    return out;
}

QString TutorialStore::resumeLessonId() const
{
    const QString id = value(resumeLessonKey).toString();
    return lessonById(id) ? id : QString();
}

QString TutorialStore::resumeLessonTitle() const
{
    const Tutorials::Lesson *lesson = lessonById(resumeLessonId());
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
    const Tutorials::Lesson *lesson = lessonById(m_lessonId);
    return lesson ? lesson->title : QString();
}

int TutorialStore::stepIndex() const
{
    return m_stepIndex;
}

int TutorialStore::stepCount() const
{
    const Tutorials::Lesson *lesson = lessonById(m_lessonId);
    return lesson ? int(lesson->steps.size()) : 0;
}

QVariantMap TutorialStore::step() const
{
    const Tutorials::Lesson *lesson = lessonById(m_lessonId);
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
    for (const Tutorials::Lesson &lesson : Tutorials::search(catalogWithSaved(), query)) {
        QVariantMap row = Tutorials::toVariant(lesson);
        row.insert(QStringLiteral("completed"), done.contains(lesson.id));
        row.insert(QStringLiteral("saved"), !m_catalog->lesson(lesson.id));
        out.append(row);
    }
    return out;
}

QVariantMap TutorialStore::lesson(const QString &lessonId) const
{
    const Tutorials::Lesson *lesson = lessonById(lessonId);
    if (!lesson) {
        return {};
    }
    QVariantMap row = Tutorials::toVariant(*lesson);
    row.insert(QStringLiteral("completed"), completed().contains(lessonId));
    row.insert(QStringLiteral("saved"), Tutorials::Composed::isSaved(lessonId) && !m_catalog->lesson(lessonId));
    row.insert(QStringLiteral("temporary"), isTemporary(lessonId));
    return row;
}

QVariantList TutorialStore::steps(const QString &lessonId) const
{
    QVariantList out;
    if (const Tutorials::Lesson *lesson = lessonById(lessonId)) {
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
    const Tutorials::Lesson *lesson = lessonById(lessonId);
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
        reportSession();
    }
    return true;
}

bool TutorialStore::resume()
{
    const QString id = resumeLessonId();
    const Tutorials::Lesson *lesson = lessonById(id);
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
    m_stepStatus = QStringLiteral("waiting");
    m_stepReason.clear();
    emit lessonChanged();
    reportSession();
}

void TutorialStore::reportStepStatus(const QString &status, const QString &reason)
{
    if (!active() || (status == m_stepStatus && reason == m_stepReason)) {
        return;
    }
    m_stepStatus = status;
    m_stepReason = reason;
    reportSession();
}

void TutorialStore::reportSession()
{
    const Tutorials::Lesson *lesson = active() ? lessonById(m_lessonId) : nullptr;
    if (!lesson || m_stepIndex < 0 || m_stepIndex >= lesson->steps.size()) {
        Tutorials::Session::report({
            {QStringLiteral("status"), QStringLiteral("idle")},
            {QStringLiteral("lastLessonId"), m_lastLessonId},
            {QStringLiteral("lastOutcome"), m_lastOutcome},
        });
        return;
    }
    const Tutorials::Step &step = lesson->steps.at(m_stepIndex);
    Tutorials::Session::report({
        {QStringLiteral("status"), QStringLiteral("active")},
        {QStringLiteral("lessonId"), m_lessonId},
        {QStringLiteral("lessonTitle"), lesson->title},
        {QStringLiteral("mode"), m_mode},
        {QStringLiteral("currentStep"), m_stepIndex + 1},
        {QStringLiteral("totalSteps"), int(lesson->steps.size())},
        {QStringLiteral("stepTitle"), step.title},
        {QStringLiteral("instruction"), step.body},
        {QStringLiteral("waitingFor"), step.doneWhen == QLatin1String("always") ? QStringLiteral("next") : step.doneWhen},
        {QStringLiteral("stepStatus"), m_stepStatus},
        {QStringLiteral("blocked"), m_stepStatus == QLatin1String("control-missing") || m_stepStatus == QLatin1String("failed")},
        {QStringLiteral("reason"), m_stepReason},
        {QStringLiteral("otherWay"), step.fallback},
        {QStringLiteral("temporary"), isTemporary(m_lessonId)},
    });
}

bool TutorialStore::isTemporary(const QString &lessonId) const
{
    return !m_catalog->lesson(lessonId) && Tutorials::Composed::find(lessonId) && !Tutorials::Composed::isSaved(lessonId);
}

bool TutorialStore::lessonTemporary() const
{
    return active() && isTemporary(m_lessonId);
}

bool TutorialStore::saveLesson(const QString &lessonId)
{
    if (!isTemporary(lessonId) || !Tutorials::Composed::markSaved(lessonId, true)) {
        return false;
    }
    writeSavedLessons();
    emit lessonChanged();
    emit progressChanged();
    reportSession();
    return true;
}

bool TutorialStore::forgetLesson(const QString &lessonId)
{
    if (m_catalog->lesson(lessonId) || !Tutorials::Composed::isSaved(lessonId)) {
        return false;
    }
    if (m_lessonId == lessonId) {
        stop();
    }
    Tutorials::Composed::remove(lessonId);
    m_composed.erase(lessonId);
    writeSavedLessons();
    emit progressChanged();
    return true;
}

void TutorialStore::writeSavedLessons()
{
    QJsonArray saved;
    for (const Tutorials::Lesson &lesson : Tutorials::Composed::saved()) {
        saved.append(Tutorials::lessonToJson(lesson));
    }
    setValue(savedLessonsKey, saved.isEmpty() ? QVariant() : QVariant(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
}

bool TutorialStore::startToExecute(const QString &lessonId)
{
    if (!modeAllowed(lessonId, QStringLiteral("execute")) || !startIn(lessonId, QStringLiteral("guide"))) {
        return false;
    }
    // The overlay shows what will change; only its Do it starts anything.
    emit executeConfirmationRequested();
    return true;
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
    m_pendingOutcome = QStringLiteral("finished");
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
    m_pendingOutcome = QStringLiteral("paused");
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
    m_lastLessonId = m_lessonId;
    m_lastOutcome = m_pendingOutcome.isEmpty() ? QStringLiteral("exited") : m_pendingOutcome;
    m_pendingOutcome.clear();
    m_lessonId.clear();
    m_stepIndex = -1;
    m_enteredForward = true;
    emit lessonChanged();
    if (m_mode != QLatin1String("guide")) {
        m_mode = QStringLiteral("guide");
        emit modeChanged();
    }
    reportSession();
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
