#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// The capability registry for QML (singleton "Capabilities"), and where the
// app reports its live state.
//
// CapabilityState.qml evaluates every registered state from the stores
// that own it and reports the results here; they go to
// Capabilities::LiveState so the AI's tools, on their own thread, read the
// same answer the lesson overlay does.
class CapabilityStore final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList capabilities READ capabilities NOTIFY registryChanged)
    Q_PROPERTY(QStringList stateIds READ stateIds NOTIFY registryChanged)
    Q_PROPERTY(QVariantMap states READ states NOTIFY statesChanged)

public:
    explicit CapabilityStore(QObject *parent = nullptr);

    [[nodiscard]] QVariantList capabilities() const;
    [[nodiscard]] QStringList stateIds() const;
    [[nodiscard]] QVariantMap states() const;

    // An action by id, as Capabilities::toVariant gives it; {} if unknown.
    [[nodiscard]] Q_INVOKABLE QVariantMap action(const QString &actionId) const;
    // Whether a state holds, as last reported. Unknown states don't.
    [[nodiscard]] Q_INVOKABLE bool holds(const QString &stateId) const;
    // Why it doesn't hold, for a person; "" when it does.
    [[nodiscard]] Q_INVOKABLE QString unmetReason(const QString &stateId) const;
    // {stateId: bool} for every registered state. Unknown ids are dropped.
    Q_INVOKABLE void reportState(const QVariantMap &states);

signals:
    void registryChanged();
    void statesChanged();

private:
    QVariantMap m_states;
};
