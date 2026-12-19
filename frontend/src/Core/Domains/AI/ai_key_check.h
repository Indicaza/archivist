#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class AISettings;
class OpenAIKeyCheck;

// One surface's key check: Settings, the Agent editor and onboarding each
// own one (AISettings::createKeyCheck), so a key typed in one never shows up,
// is checked or is saved from another.
//
// A candidate key lives only in this object's memory until a check accepts
// it and the person saves it. Every check is bound to the exact OpenAI URL it
// was sent to: if OPENAI_BASE_URL or the .env changes before the person
// confirms, retries or saves, the result no longer counts and the key must be
// checked again. Destroying the object, or cancel(), drops the key and any
// answer still on its way.
class AIKeyCheck final : public QObject
{
    Q_OBJECT
    // "" (idle), "confirm-destination", "checking", "destination-changed",
    // "storage-failed", or a CredentialCheck outcome id ("accepted",
    // "invalid-key", "restricted", "rate-limited", "offline", "unavailable").
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    // True while an accepted candidate waits for save().
    Q_PROPERTY(bool candidateReady READ candidateReady NOTIFY changed)
    // The exact URL waiting for the person's go-ahead (state
    // "confirm-destination"), for display. Empty otherwise.
    Q_PROPERTY(QString pendingDestination READ pendingDestination NOTIFY changed)
    // Whether the check in progress or the candidate is the key in use.
    Q_PROPERTY(bool activeKey READ activeKey NOTIFY changed)

public:
    explicit AIKeyCheck(AISettings *settings, QObject *parent = nullptr);
    ~AIKeyCheck() override;

    [[nodiscard]] QString state() const;
    [[nodiscard]] QString message() const;
    [[nodiscard]] bool candidateReady() const;
    [[nodiscard]] QString pendingDestination() const;
    [[nodiscard]] bool activeKey() const;

    // Checks `key` in memory against the OpenAI URL in use now. A custom URL
    // is checked only when `confirmedDestination` is exactly that URL;
    // otherwise the state becomes "confirm-destination". Starting a check
    // cancels the one before.
    Q_INVOKABLE void testCandidateKey(const QString &key, const QString &confirmedDestination = {});
    // Checks the key in use, wherever it comes from, without changing it,
    // and records the result as the connection status.
    Q_INVOKABLE void testActiveKey(const QString &confirmedDestination = {});
    // The person trusts pendingDestination: run the waiting check there. If
    // the URL changed meanwhile, asks again for the new one.
    Q_INVOKABLE void confirmDestination();
    // Runs the last check again against the URL in use now.
    Q_INVOKABLE void retry();
    // Drops the check in flight and any candidate. Nothing is saved.
    Q_INVOKABLE void cancel();
    // Stores the accepted candidate, but only if the URL in use is still the
    // one that accepted it. Returns false, keeping the previous key, when
    // there is no accepted candidate, the URL changed or storage fails.
    Q_INVOKABLE bool save();
    // Uses the accepted candidate until Archivist quits, writing it nowhere,
    // under the same rule: only if the URL in use is the one that accepted it.
    Q_INVOKABLE bool useForSession();

signals:
    void changed();
    // A candidate was saved; the panel can clear its field.
    void saved();

private:
    void start(const QString &key, bool candidate, const QString &confirmedDestination);
    void drop();
    void setState(const QString &state, const QString &message);
    // False (with the state explaining why) when save or session use must
    // not go ahead.
    bool readyToAdopt();
    void forgetCandidate();

    QPointer<AISettings> m_settings;
    QString m_state;
    QString m_message;
    // The candidate key, in memory only, until it is saved or dropped.
    QString m_candidate;
    bool m_candidateAccepted = false;
    bool m_checkingActive = false;
    bool m_lastWasCandidate = true;
    // The URL the check was (or will be) sent to, as a full string.
    QUrl m_destination;
    // Fingerprint of the active key's setup when its check started.
    QByteArray m_activeFingerprint;
    // Bumped by every new check or cancel, so a late answer is ignored.
    quint64 m_generation = 0;
    QPointer<OpenAIKeyCheck> m_check;
};
