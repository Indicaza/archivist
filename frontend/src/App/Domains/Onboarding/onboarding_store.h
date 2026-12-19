#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

class QSettings;

// The welcome flow's memory, per profile (QML singleton "Onboarding"): did
// the person finish or dismiss setup, what they said they'd do, and which
// starting view they picked. Kept in QSettings, so a test profile has its
// own and nothing depends on how many projects exist.
//
// Nothing here changes the workspace by itself. A starting view chosen
// before any project is open waits in pendingLayoutPreset until the shell
// applies it to the first project, once.
class OnboardingStore final : public QObject
{
    Q_OBJECT
    // "" (not yet), "completed" or "dismissed".
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool finished READ finished NOTIFY changed)
    Q_PROPERTY(QStringList interests READ interests NOTIFY changed)
    Q_PROPERTY(QString startingView READ startingView NOTIFY changed)
    Q_PROPERTY(QString suggestedStartingView READ suggestedStartingView NOTIFY changed)
    Q_PROPERTY(QString pendingLayoutPreset READ pendingLayoutPreset NOTIFY changed)
    Q_PROPERTY(QVariantList interestOptions READ interestOptions CONSTANT)
    Q_PROPERTY(QVariantList startingViews READ startingViews CONSTANT)

public:
    // settings: where to keep state; null uses the app's QSettings. Not owned.
    explicit OnboardingStore(QSettings *settings = nullptr, QObject *parent = nullptr);

    [[nodiscard]] QString status() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] QStringList interests() const;
    [[nodiscard]] QString startingView() const;
    [[nodiscard]] QString suggestedStartingView() const;
    [[nodiscard]] QString pendingLayoutPreset() const;
    [[nodiscard]] QVariantList interestOptions() const;
    [[nodiscard]] QVariantList startingViews() const;

    Q_INVOKABLE void setInterests(const QStringList &interests);
    // Remembers the view. With `applyLater`, its layout waits for the first
    // project (see pendingLayoutPreset). Returns the layout preset id, or "".
    Q_INVOKABLE QString chooseStartingView(const QString &viewId, bool applyLater);
    // The pending layout preset, cleared so it is applied only once.
    Q_INVOKABLE QString takePendingLayoutPreset();
    Q_INVOKABLE void complete();
    Q_INVOKABLE void dismiss();
    // Shows setup again (Help > Set up my workspace). Answers are kept as
    // defaults.
    Q_INVOKABLE void restart();

signals:
    void changed();
    // restart() was called: Home opens the welcome flow.
    void setupRequested();

private:
    void setValue(const QString &key, const QVariant &value);
    [[nodiscard]] QVariant value(const QString &key) const;

    QSettings *m_settings = nullptr;
};
