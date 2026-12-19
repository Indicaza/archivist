#include "capability_store.h"

#include "Core/Domains/Capabilities/capability_registry.h"

CapabilityStore::CapabilityStore(QObject *parent)
    : QObject(parent)
{
}

QVariantList CapabilityStore::capabilities() const
{
    QVariantList out;
    for (const Capabilities::Capability &capability : Capabilities::shared().capabilities) {
        out.append(Capabilities::toVariant(capability));
    }
    return out;
}

QStringList CapabilityStore::stateIds() const
{
    return Capabilities::shared().stateIds();
}

QVariantMap CapabilityStore::states() const
{
    return m_states;
}

QVariantMap CapabilityStore::action(const QString &actionId) const
{
    const Capabilities::Registry registry = Capabilities::shared();
    const Capabilities::Action *action = registry.action(actionId);
    return action ? Capabilities::toVariant(*action) : QVariantMap{};
}

bool CapabilityStore::holds(const QString &stateId) const
{
    return m_states.value(stateId).toBool();
}

QString CapabilityStore::unmetReason(const QString &stateId) const
{
    if (holds(stateId)) {
        return {};
    }
    const Capabilities::Registry registry = Capabilities::shared();
    const Capabilities::State *state = registry.state(stateId);
    return state ? state->unmet : QString();
}

void CapabilityStore::reportState(const QVariantMap &states)
{
    QVariantMap known;
    QHash<QString, bool> snapshot;
    for (const QString &id : Capabilities::shared().stateIds()) {
        const bool value = states.value(id).toBool();
        known.insert(id, value);
        snapshot.insert(id, value);
    }
    Capabilities::LiveState::report(snapshot);
    if (known != m_states) {
        m_states = known;
        emit statesChanged();
    }
}
