#pragma once

#include "Core/Domains/AI/ai_key_check.h"
#include "Core/Domains/AI/credential_check.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QUrl>
#include <QVariantMap>

class QNetworkAccessManager;
class QTimer;
class OpenAIModelList;

// Backs the AI Providers settings (QML singleton "AISettings"), shared by
// Settings, Home and the Agent editor: where the OpenAI key comes from, the
// local model server address, the model lists discovered from each
// provider, and checking a key before it is kept.
//
// Checking a new key is per surface (AIKeyCheck, from createKeyCheck): a
// new or replacement key is only ever held in that object's memory until a
// check accepts it and the person saves. Cancelling, a failed check, a
// timeout, a storage error, a changed destination or a late answer leave the
// key in use untouched.
class AISettings final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool openAIKeyConfigured READ openAIKeyConfigured NOTIFY changed)
    // "environment", "env-file", "app" or "" (no key).
    Q_PROPERTY(QString openAIKeySource READ openAIKeySource NOTIFY changed)
    // [{id, label, present, active, location}] in precedence order: the
    // environment, the .env file beside the database, then app storage.
    // Never includes a key.
    Q_PROPERTY(QVariantList openAIKeySources READ openAIKeySources NOTIFY changed)
    Q_PROPERTY(QString envFilePath READ envFilePath NOTIFY changed)
    Q_PROPERTY(QString keyLocation READ keyLocation CONSTANT)
    // False when no protected store can keep a key (Linux without a
    // keyring): keys can then be used for this session only.
    Q_PROPERTY(bool persistentStorageAvailable READ persistentStorageAvailable NOTIFY changed)
    // True when the key in use was given for this session only.
    Q_PROPERTY(bool sessionOnlyKey READ sessionOnlyKey NOTIFY changed)
    // Where OpenAI requests go, and whether that is a custom destination
    // (OPENAI_BASE_URL) that needs confirming before a key is sent there.
    Q_PROPERTY(QString openAIHost READ openAIHost NOTIFY changed)
    Q_PROPERTY(bool openAIHostIsCustom READ openAIHostIsCustom NOTIFY changed)
    Q_PROPERTY(QString localBaseUrl READ localBaseUrl NOTIFY changed)
    Q_PROPERTY(QString defaultLocalBaseUrl READ defaultLocalBaseUrl CONSTANT)
    Q_PROPERTY(QVariantList providers READ providers CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY messageChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY messageChanged)
    // Bumped whenever a model list changes, so QML bindings re-read models().
    Q_PROPERTY(int modelRevision READ modelRevision NOTIFY modelsChanged)

    // The key in use, as last checked: "none" (no key), "configured" (a key
    // is set up but hasn't been checked since it or its destination last
    // changed), "checking", "connected", "invalid", "restricted" (the key
    // is real but blocked: permissions, quota or rate limit) or
    // "unreachable". Only a passing check makes it "connected".
    Q_PROPERTY(QString connectionState READ connectionState NOTIFY connectionChanged)
    Q_PROPERTY(QString connectionMessage READ connectionMessage NOTIFY connectionChanged)
    // When the key in use last passed a check (ISO 8601, UTC), or "".
    Q_PROPERTY(QString lastCheckedAt READ lastCheckedAt NOTIFY connectionChanged)
    // A key is saved in Archivist's own storage, in use or not. It can be
    // removed even while the environment or a .env file overrides it.
    Q_PROPERTY(bool savedKeyPresent READ savedKeyPresent NOTIFY changed)

public:
    explicit AISettings(QObject *parent = nullptr);
    ~AISettings() override;

    void setDatabasePath(const QString &databasePath);

    [[nodiscard]] bool openAIKeyConfigured() const;
    [[nodiscard]] QString openAIKeySource() const;
    [[nodiscard]] QVariantList openAIKeySources() const;
    [[nodiscard]] QString envFilePath() const;
    [[nodiscard]] QString keyLocation() const;
    [[nodiscard]] bool persistentStorageAvailable() const;
    [[nodiscard]] bool sessionOnlyKey() const;
    [[nodiscard]] QString openAIHost() const;
    [[nodiscard]] bool openAIHostIsCustom() const;
    [[nodiscard]] QString localBaseUrl() const;
    [[nodiscard]] QString defaultLocalBaseUrl() const;
    [[nodiscard]] QVariantList providers() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] QString statusMessage() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] int modelRevision() const;
    [[nodiscard]] QString connectionState() const;
    [[nodiscard]] QString connectionMessage() const;
    [[nodiscard]] QString lastCheckedAt() const;
    [[nodiscard]] bool savedKeyPresent() const;

    // [{modelId, displayName, status}] for the provider, newest discovery.
    Q_INVOKABLE QVariantList models(const QString &provider) const;
    // {status: "connected"|"unavailable", message, checkedAt} or empty.
    Q_INVOKABLE QVariantMap health(const QString &provider) const;

    // A key check owned by `owner` (a panel): its candidate, progress and
    // confirmations are its own, and it is destroyed with the owner.
    Q_INVOKABLE AIKeyCheck *createKeyCheck(QObject *owner);

    // For AIKeyCheck. The OpenAI URL in use now, the key in use (never
    // exposed to QML), and a fingerprint of the two plus the key's source.
    [[nodiscard]] QUrl openAIBaseUrl() const;
    [[nodiscard]] QString activeOpenAIKey() const;
    [[nodiscard]] QByteArray connectionFingerprint() const;
    [[nodiscard]] static QString hostOf(const QUrl &url);
    [[nodiscard]] QNetworkAccessManager *network() const;
    // Custom destinations the person confirmed in this run. Model discovery
    // sends a key only to these, or to the official API.
    void trustDestination(const QUrl &url);
    [[nodiscard]] bool isTrustedDestination(const QUrl &url) const;
    // The connection status follows a check of the active key only while
    // `fingerprint` still describes the setup in use.
    void beginConnectionCheck(const QByteArray &fingerprint);
    void finishConnectionCheck(const QByteArray &fingerprint, CredentialCheck::Outcome outcome, const QString &message);
    void abandonConnectionCheck(const QByteArray &fingerprint);
    // Stores a key that `destination` accepted. Returns false and sets
    // `error` when storage fails; nothing changes then.
    bool adoptCheckedKey(const QString &key, const QUrl &destination, QString *error);
    // Uses a key that `destination` accepted until Archivist quits, without
    // writing it anywhere: the choice when protected storage is missing or
    // failed.
    void adoptCheckedKeyForSession(const QString &key, const QUrl &destination);

    // Stores a key without checking it. Settings uses check-then-save; this
    // remains for scripted setups and tests.
    bool saveOpenAIKey(const QString &key);
    // Removes the key saved in Archivist (not the environment's or the
    // .env's), checks it is gone, and says which source, if any, remains in
    // use. Returns false when the saved key could not be removed.
    Q_INVOKABLE bool removeOpenAIKey();
    Q_INVOKABLE void setLocalBaseUrl(const QString &url);
    // Re-reads the key source and asks the provider for its models.
    Q_INVOKABLE void refreshModels(const QString &provider);
    // The same, quietly (no status or error line), and only when nothing is
    // loading and the last answer is older than `maxAgeSeconds`. For
    // surfaces that show models, such as the Agent editor when it opens.
    Q_INVOKABLE void refreshModelsIfStale(const QString &provider, int maxAgeSeconds = 300);
    // Keeps the model lists current: a quiet refresh now, then every
    // `intervalMs`. The app calls this once at startup.
    void startAutomaticRefresh(int intervalMs);
    // {retired, replacement, retiredOn, message} when the provider has shut
    // `model` down; empty otherwise. See ModelRetirements.
    Q_INVOKABLE QVariantMap modelRetirement(const QString &provider, const QString &model) const;
    Q_INVOKABLE void reload();

signals:
    void changed();
    void busyChanged();
    void messageChanged();
    void modelsChanged();
    void connectionChanged();

private:
    void setMessages(const QString &status, const QString &error);
    void startRefresh(const QString &provider, bool quiet);
    void refreshKnownProviders(int maxAgeSeconds);
    void setBusy(bool busy);
    void setConnection(const QString &state, const QString &message);
    void refreshConnectionFingerprint();
    bool storeKey(const QString &key, QString *error);
    [[nodiscard]] QString cachePath() const;
    [[nodiscard]] QString shadowNotice() const;

    QString m_databasePath;
    QString m_keySource;
    QString m_statusMessage;
    QString m_errorMessage;
    QString m_connectionState = QStringLiteral("none");
    QString m_connectionMessage;
    QString m_connectionBeforeCheck;
    QString m_lastCheckedAt;
    // What the connection status describes; when the setup in use no longer
    // matches it, the status goes back to "configured".
    QByteArray m_connectionFingerprint;
    int m_checksInFlight = 0;
    QSet<QString> m_trustedDestinations;
    int m_modelRevision = 0;
    bool m_busy = false;
    QNetworkAccessManager *m_network = nullptr;
    QPointer<OpenAIModelList> m_request;
    QTimer *m_refreshTimer = nullptr;
};
