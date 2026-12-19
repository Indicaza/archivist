#include "onboarding_store.h"

#include "Core/Domains/Onboarding/onboarding.h"

#include <QSettings>

namespace
{
const QString statusKey = QStringLiteral("onboarding/status");
const QString interestsKey = QStringLiteral("onboarding/interests");
const QString viewKey = QStringLiteral("onboarding/startingView");
const QString pendingKey = QStringLiteral("onboarding/pendingLayoutPreset");
}

OnboardingStore::OnboardingStore(QSettings *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
}

QVariant OnboardingStore::value(const QString &key) const
{
    if (m_settings) {
        return m_settings->value(key);
    }
    return QSettings().value(key);
}

void OnboardingStore::setValue(const QString &key, const QVariant &value)
{
    if (m_settings) {
        value.isValid() ? m_settings->setValue(key, value) : m_settings->remove(key);
        m_settings->sync();
    } else {
        QSettings settings;
        value.isValid() ? settings.setValue(key, value) : settings.remove(key);
    }
}

QString OnboardingStore::status() const
{
    const QString stored = value(statusKey).toString();
    return stored == QLatin1String("completed") || stored == QLatin1String("dismissed") ? stored : QString();
}

bool OnboardingStore::finished() const
{
    return !status().isEmpty();
}

QStringList OnboardingStore::interests() const
{
    return Onboarding::normalizedInterests(value(interestsKey).toStringList());
}

QString OnboardingStore::startingView() const
{
    const QString stored = value(viewKey).toString();
    return Onboarding::isStartingView(stored) ? stored : QString();
}

QString OnboardingStore::suggestedStartingView() const
{
    return Onboarding::suggestedStartingView(interests());
}

QString OnboardingStore::pendingLayoutPreset() const
{
    return value(pendingKey).toString();
}

QVariantList OnboardingStore::interestOptions() const
{
    return Onboarding::interestOptions();
}

QVariantList OnboardingStore::startingViews() const
{
    return Onboarding::startingViews();
}

void OnboardingStore::setInterests(const QStringList &interests)
{
    setValue(interestsKey, Onboarding::normalizedInterests(interests));
    emit changed();
}

QString OnboardingStore::chooseStartingView(const QString &viewId, bool applyLater)
{
    if (!Onboarding::isStartingView(viewId)) {
        return {};
    }

    const QString preset = Onboarding::layoutPresetFor(viewId);
    setValue(viewKey, viewId);
    setValue(pendingKey, applyLater && !preset.isEmpty() ? QVariant(preset) : QVariant());
    emit changed();
    return preset;
}

QString OnboardingStore::takePendingLayoutPreset()
{
    const QString preset = pendingLayoutPreset();

    if (!preset.isEmpty()) {
        setValue(pendingKey, QVariant());
        emit changed();
    }

    return preset;
}

void OnboardingStore::complete()
{
    setValue(statusKey, QStringLiteral("completed"));
    emit changed();
}

void OnboardingStore::dismiss()
{
    setValue(statusKey, QStringLiteral("dismissed"));
    emit changed();
}

void OnboardingStore::restart()
{
    setValue(statusKey, QVariant());
    emit changed();
    emit setupRequested();
}
