#include "hat_store.h"

#include "Core/core_runtime.h"
#include "Core/Domains/AI/ai_runtime.h"
#include "Core/Domains/UserIntelligence/user_hats.h"
#include "Core/Domains/UserIntelligence/user_observations.h"

namespace
{
const QString unavailable = QStringLiteral("Archivist's database isn't available.");
}

HatStore::HatStore(QObject *parent)
    : QObject(parent)
{
}

QVariantMap HatStore::activeHat() const
{
    return hatById(m_activeHatId);
}

bool HatStore::learningEnabled() const
{
    return m_profile.value(QStringLiteral("settings")).toMap().value(QStringLiteral("learningEnabled")).toBool();
}

QVariantMap HatStore::hatById(const QString &hatId) const
{
    for (const QVariantList *list : {&m_hats, &m_archivedHats}) {
        for (const QVariant &value : *list) {
            if (value.toMap().value(QStringLiteral("id")).toString() == hatId) {
                return value.toMap();
            }
        }
    }
    return {};
}

QStringList HatStore::iconChoices() const
{
    // "" draws the Hat's initial. The rest are AppIcon names.
    return {
        QString(),                 QStringLiteral("code"),    QStringLiteral("edit"),     QStringLiteral("library"),
        QStringLiteral("search"),  QStringLiteral("chat"),    QStringLiteral("graph"),    QStringLiteral("terminal"),
        QStringLiteral("agent"),   QStringLiteral("home"),    QStringLiteral("magnet"),   QStringLiteral("collection"),
    };
}

QStringList HatStore::colorChoices() const
{
    return {
        QStringLiteral("#8b7cf6"), QStringLiteral("#5b8def"), QStringLiteral("#2fa58f"), QStringLiteral("#d9a33b"),
        QStringLiteral("#e0705b"), QStringLiteral("#c862a8"), QStringLiteral("#7a8794"),
    };
}

QVariantMap HatStore::limits() const
{
    return {
        {QStringLiteral("name"), UserHats::nameLimit},
        {QStringLiteral("description"), UserHats::descriptionLimit},
        {QStringLiteral("text"), UserHats::textLimit},
        {QStringLiteral("observation"), UserObservations::contentLimit},
    };
}

void HatStore::refresh()
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        setError(unavailable);
        return;
    }
    // Small tables: read directly on the UI thread so the menu is never empty.
    try {
        CoreDatabase &database = core->reader();
        m_hats = UserHats::hats(database, false);
        m_archivedHats = UserHats::hats(database, true);
        m_profile = UserHats::profile(database);
        m_activeHatId = m_profile.value(QStringLiteral("activeHatId")).toString();
        if (!m_observationsHatId.isEmpty()) {
            m_observations = UserObservations::observations(database, m_observationsHatId, true);
        }
        int pending = 0;
        for (const QVariant &value : UserObservations::observations(database, m_activeHatId, false)) {
            pending += value.toMap().value(QStringLiteral("status")).toString() == QStringLiteral("suggested") ? 1 : 0;
        }
        m_pendingSuggestions = pending;
    } catch (const std::exception &error) {
        setError(QString::fromUtf8(error.what()));
        return;
    }
    emit hatsChanged();
    emit profileChanged();
    emit observationsChanged();
}

void HatStore::mutate(Job job, std::function<void(const QVariant &)> done, const char *operation)
{
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        setError(unavailable);
        return;
    }
    clearError();
    m_busy = true;
    emit busyChanged();
    core->write(std::move(job), this, [this, done = std::move(done)](const CoreResult &result) {
        m_busy = false;
        emit busyChanged();
        if (!result.ok) {
            setError(result.errorMessage);
            refresh();
            return;
        }
        refresh();
        if (done) {
            done(result.value);
        }
    }, operation);
}

void HatStore::createHat(const QVariantMap &input)
{
    mutate([input](CoreDatabase &database) { return QVariant(UserHats::createHat(database, input)); },
           [this](const QVariant &hat) { emit hatCreated(hat.toMap()); }, "hat-create");
}

void HatStore::updateHat(const QString &hatId, const QVariantMap &input)
{
    mutate([hatId, input](CoreDatabase &database) { return QVariant(UserHats::updateHat(database, hatId, input)); },
           [this](const QVariant &hat) { emit hatSaved(hat.toMap()); }, "hat-update");
}

void HatStore::duplicateHat(const QString &hatId)
{
    mutate([hatId](CoreDatabase &database) { return QVariant(UserHats::duplicateHat(database, hatId)); },
           [this](const QVariant &hat) { emit hatCreated(hat.toMap()); }, "hat-duplicate");
}

void HatStore::archiveHat(const QString &hatId)
{
    mutate([hatId](CoreDatabase &database) { return QVariant(UserHats::archiveHat(database, hatId)); }, {}, "hat-archive");
}

void HatStore::restoreHat(const QString &hatId)
{
    mutate([hatId](CoreDatabase &database) { return QVariant(UserHats::restoreHat(database, hatId)); }, {}, "hat-restore");
}

void HatStore::deleteHat(const QString &hatId)
{
    mutate([hatId](CoreDatabase &database) {
        UserHats::deleteHat(database, hatId);
        return QVariant(hatId);
    }, [this](const QVariant &id) { emit hatDeleted(id.toString()); }, "hat-delete");
}

void HatStore::setActiveHat(const QString &hatId)
{
    if (hatId == m_activeHatId) {
        return;
    }
    mutate([hatId](CoreDatabase &database) { return QVariant(UserHats::setActiveHat(database, hatId)); },
           [this](const QVariant &hat) { emit hatSwitched(hat.toMap()); }, "hat-switch");
}

void HatStore::updateProfile(const QVariantMap &input)
{
    mutate([input](CoreDatabase &database) { return QVariant(UserHats::updateProfile(database, input)); }, {}, "profile-update");
}

void HatStore::setLearningEnabled(bool enabled)
{
    updateProfile({{QStringLiteral("settings"), QVariantMap{{QStringLiteral("learningEnabled"), enabled}}}});
}

void HatStore::loadObservations(const QString &hatId)
{
    m_observationsHatId = hatId;
    CoreRuntime *core = CoreRuntime::active();
    if (!core) {
        return;
    }
    try {
        m_observations = UserObservations::observations(core->reader(), hatId, true);
    } catch (const std::exception &error) {
        setError(QString::fromUtf8(error.what()));
    }
    emit observationsChanged();
}

void HatStore::setObservationStatus(const QString &id, const QString &status)
{
    mutate([id, status](CoreDatabase &database) {
        return QVariant(UserObservations::updateObservation(database, id, {{QStringLiteral("status"), status}}));
    }, {}, "observation-status");
}

void HatStore::editObservation(const QString &id, const QString &content)
{
    mutate([id, content](CoreDatabase &database) {
        return QVariant(UserObservations::updateObservation(database, id, {{QStringLiteral("content"), content}}));
    }, {}, "observation-edit");
}

void HatStore::setObservationScope(const QString &id, const QString &scope, const QString &hatId)
{
    mutate([id, scope, hatId](CoreDatabase &database) {
        return QVariant(UserObservations::updateObservation(database, id, {{QStringLiteral("scope"), scope}, {QStringLiteral("hatId"), hatId}}));
    }, {}, "observation-scope");
}

void HatStore::addObservation(const QString &hatId, const QString &category, const QString &content)
{
    mutate([hatId, category, content](CoreDatabase &database) {
        return QVariant(UserObservations::addObservation(database, {
            {QStringLiteral("hatId"), hatId},
            {QStringLiteral("category"), category},
            {QStringLiteral("content"), content},
        }));
    }, {}, "observation-add");
}

void HatStore::deleteObservation(const QString &id)
{
    mutate([id](CoreDatabase &database) {
        UserObservations::deleteObservation(database, id);
        return QVariant(true);
    }, {}, "observation-delete");
}

void HatStore::clearLearned(const QString &hatId)
{
    mutate([hatId](CoreDatabase &database) { return QVariant(UserObservations::clearLearned(database, hatId)); }, {}, "observation-clear");
}

void HatStore::learnNow(const QString &hatId)
{
    AIRuntime *runtime = AIRuntime::active();
    if (!runtime || !runtime->ready()) {
        setLearningStatus(QStringLiteral("The AI runtime isn't running."));
        return;
    }
    setLearningStatus(QStringLiteral("learning"));
    runtime->learnNow(hatId, this, [this](const CoreResult &result) {
        if (!result.ok) {
            setLearningStatus(result.errorMessage);
            return;
        }
        const QVariantMap value = result.value.toMap();
        if (value.value(QStringLiteral("started")).toBool()) {
            return; // learningEvent reports the outcome
        }
        const QString reason = value.value(QStringLiteral("reason")).toString();
        setLearningStatus(reason == QStringLiteral("nothing-new") ? QStringLiteral("Nothing new to learn from yet.")
                          : reason == QStringLiteral("disabled")  ? QStringLiteral("Learning is off.")
                          : reason == QStringLiteral("running")   ? QStringLiteral("learning")
                          : reason == QStringLiteral("provider-not-allowed")
                              ? QStringLiteral("The conversation's agent isn't allowed to use its paid model.")
                              : QStringLiteral("Nothing to learn right now."));
    });
}

void HatStore::handleLearningEvent(const QVariantMap &event)
{
    const QString error = event.value(QStringLiteral("error")).toString();
    const int written = event.value(QStringLiteral("written")).toInt();
    refresh();
    setLearningStatus(!error.isEmpty() ? QStringLiteral("Couldn't learn this time: %1").arg(error)
                      : written == 0   ? QStringLiteral("Nothing new stood out.")
                      : written == 1   ? QStringLiteral("1 new suggestion to review.")
                                       : QStringLiteral("%1 new suggestions to review.").arg(written));
}

void HatStore::clearError()
{
    setError({});
}

void HatStore::setError(const QString &message)
{
    if (m_errorMessage != message) {
        m_errorMessage = message;
        emit errorMessageChanged();
    }
}

void HatStore::setLearningStatus(const QString &status)
{
    if (m_learningStatus != status) {
        m_learningStatus = status;
        emit learningStatusChanged();
    }
}
