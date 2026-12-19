#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class QSettings;

namespace Tutorials
{
struct Catalog;
}

// Runs one lesson at a time (QML singleton "Tutorials") and remembers
// progress per profile: finished lessons and where a paused lesson stopped,
// in QSettings under tutorials/.
//
// QML controls register as targets (TutorialTarget.qml) so the overlay can
// find them by id. The store keeps only object pointers; it never reads a
// target's properties, so a highlighted field's text can't reach tutorial
// state. Flags are named booleans that surfaces without a singleton of
// their own report (the Settings dialog is open, its AI page is showing).
class TutorialStore final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList lessons READ lessons CONSTANT)
    Q_PROPERTY(QStringList catalogErrors READ catalogErrors CONSTANT)
    Q_PROPERTY(QString tourLessonId READ tourLessonId CONSTANT)
    Q_PROPERTY(QStringList completed READ completed NOTIFY progressChanged)
    Q_PROPERTY(QString resumeLessonId READ resumeLessonId NOTIFY progressChanged)
    Q_PROPERTY(QString resumeLessonTitle READ resumeLessonTitle NOTIFY progressChanged)
    Q_PROPERTY(bool active READ active NOTIFY lessonChanged)
    Q_PROPERTY(QString lessonId READ lessonId NOTIFY lessonChanged)
    Q_PROPERTY(QString lessonTitle READ lessonTitle NOTIFY lessonChanged)
    Q_PROPERTY(int stepIndex READ stepIndex NOTIFY lessonChanged)
    Q_PROPERTY(int stepCount READ stepCount NOTIFY lessonChanged)
    Q_PROPERTY(QVariantMap step READ step NOTIFY lessonChanged)
    // The step was reached with Next (or by starting), not Back. Only then
    // does the overlay skip a step whose condition already holds.
    Q_PROPERTY(bool enteredForward READ enteredForward NOTIFY lessonChanged)
    Q_PROPERTY(int targetRevision READ targetRevision NOTIFY targetsChanged)
    Q_PROPERTY(QVariantMap flags READ flags NOTIFY flagsChanged)

public:
    // catalog: the lessons to offer; null uses Tutorials::builtIn(). Not
    // owned. settings: where progress is kept; null uses the app's
    // QSettings. Not owned.
    explicit TutorialStore(const Tutorials::Catalog *catalog = nullptr, QSettings *settings = nullptr, QObject *parent = nullptr);

    [[nodiscard]] QVariantList lessons() const;
    [[nodiscard]] QStringList catalogErrors() const;
    [[nodiscard]] QString tourLessonId() const;
    [[nodiscard]] QStringList completed() const;
    [[nodiscard]] QString resumeLessonId() const;
    [[nodiscard]] QString resumeLessonTitle() const;
    [[nodiscard]] bool active() const;
    [[nodiscard]] QString lessonId() const;
    [[nodiscard]] QString lessonTitle() const;
    [[nodiscard]] int stepIndex() const;
    [[nodiscard]] int stepCount() const;
    [[nodiscard]] QVariantMap step() const;
    [[nodiscard]] bool enteredForward() const;
    [[nodiscard]] int targetRevision() const;
    [[nodiscard]] QVariantMap flags() const;

    // Lessons matching the query (see Tutorials::search), each with
    // `completed`.
    [[nodiscard]] Q_INVOKABLE QVariantList search(const QString &query) const;
    [[nodiscard]] Q_INVOKABLE QVariantMap lesson(const QString &lessonId) const;

    // Starts a lesson at its first step, replacing any lesson running.
    // Returns false for an unknown id.
    Q_INVOKABLE bool start(const QString &lessonId);
    // Picks up the paused lesson where it stopped.
    Q_INVOKABLE bool resume();
    // Next step; past the last step the lesson is finished and recorded.
    Q_INVOKABLE void next();
    Q_INVOKABLE void back();
    // Stops and remembers the step, for Help > Resume.
    Q_INVOKABLE void pause();
    // Stops without recording anything.
    Q_INVOKABLE void exit();
    Q_INVOKABLE void resetProgress();

    Q_INVOKABLE void registerTarget(const QString &targetId, QObject *item);
    Q_INVOKABLE void unregisterTarget(const QString &targetId, QObject *item);
    // Live objects registered under the id, oldest first.
    [[nodiscard]] Q_INVOKABLE QVariantList targets(const QString &targetId) const;
    [[nodiscard]] Q_INVOKABLE QStringList targetIds() const;

    Q_INVOKABLE void setFlag(const QString &name, bool value);
    [[nodiscard]] Q_INVOKABLE bool flag(const QString &name) const;

signals:
    void lessonChanged();
    void progressChanged();
    void targetsChanged();
    void flagsChanged();
    void lessonFinished(const QString &lessonId);

private:
    void goTo(int index, bool forward);
    void stop();
    [[nodiscard]] QVariant value(const QString &key) const;
    void setValue(const QString &key, const QVariant &value);

    const Tutorials::Catalog *m_catalog = nullptr;
    QSettings *m_settings = nullptr;
    QString m_lessonId;
    int m_stepIndex = -1;
    bool m_enteredForward = true;
    QHash<QString, QList<QPointer<QObject>>> m_targets;
    int m_targetRevision = 0;
    QVariantMap m_flags;
};
