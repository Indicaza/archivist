#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class QNetworkAccessManager;
class OpenAIKeyCheck;
class OpenAIModelList;

// Backs the AI Providers settings (QML singleton "AISettings"), shared by
// Settings, Home and the Agent editor: where the OpenAI key comes from, the
// local model server address, the model lists discovered from each
// provider, and checking a key before it is kept.
//
// A new or replacement key is only ever held in memory until a check
// accepts it and the person presses Save. Cancelling, a failed check, a
// timeout, a storage error or a late answer leave the key in use untouched.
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

    // The key check: "" (none), "confirm-destination", "checking", or a
    // CredentialCheck outcome id ("accepted", "invalid-key", ...).
    Q_PROPERTY(QString checkState READ checkState NOTIFY checkChanged)
    Q_PROPERTY(QString checkMessage READ checkMessage NOTIFY checkChanged)
    // True while an accepted candidate waits for Save.
    Q_PROPERTY(bool candidateReady READ candidateReady NOTIFY checkChanged)
    // When the key in use was last checked (ISO 8601, UTC), or "".
    Q_PROPERTY(QString lastCheckedAt READ lastCheckedAt NOTIFY checkChanged)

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
    [[nodiscard]] QString checkState() const;
    [[nodiscard]] QString checkMessage() const;
    [[nodiscard]] bool candidateReady() const;
    [[nodiscard]] QString lastCheckedAt() const;

    // [{modelId, displayName, status}] for the provider, newest discovery.
    Q_INVOKABLE QVariantList models(const QString &provider) const;
    // {status: "connected"|"unavailable", message, checkedAt} or empty.
    Q_INVOKABLE QVariantMap health(const QString &provider) const;

    // Checks `key` in memory against the OpenAI destination in use. A custom
    // destination asks first (checkState "confirm-destination") unless
    // `destinationConfirmed`. Starting a check cancels the one before.
    Q_INVOKABLE void testCandidateKey(const QString &key, bool destinationConfirmed = false);
    // Checks the key in use, wherever it comes from, without changing it.
    Q_INVOKABLE void testActiveKey(bool destinationConfirmed = false);
    // Drops the check in flight and any candidate. Nothing is saved.
    Q_INVOKABLE void cancelCheck();
    // Stores the accepted candidate. Returns false, keeping the previous key,
    // when there is no accepted candidate or storage fails.
    Q_INVOKABLE bool saveCandidateKey();
    // Uses the accepted candidate until Archivist quits, without writing it
    // anywhere: the choice when protected storage is missing or failed.
    Q_INVOKABLE bool useCandidateForSession();

    // Stores a key without checking it. Settings uses check-then-save; this
    // remains for scripted setups and tests.
    bool saveOpenAIKey(const QString &key);
    Q_INVOKABLE void removeOpenAIKey();
    Q_INVOKABLE void setLocalBaseUrl(const QString &url);
    // Re-reads the key source and asks the provider for its models.
    Q_INVOKABLE void refreshModels(const QString &provider);
    Q_INVOKABLE void reload();

signals:
    void changed();
    void busyChanged();
    void messageChanged();
    void modelsChanged();
    void checkChanged();

private:
    void setMessages(const QString &status, const QString &error);
    void setBusy(bool busy);
    void setCheck(const QString &state, const QString &message);
    void startCheck(const QString &key, bool candidate, bool destinationConfirmed);
    void dropCheck();
    bool storeKey(const QString &key, QString *error);
    [[nodiscard]] QString cachePath() const;
    [[nodiscard]] QString shadowNotice() const;

    QString m_databasePath;
    QString m_keySource;
    QString m_statusMessage;
    QString m_errorMessage;
    QString m_checkState;
    QString m_checkMessage;
    QString m_lastCheckedAt;
    // The candidate key, in memory only, until it is saved or dropped.
    QString m_candidate;
    bool m_candidateAccepted = false;
    int m_modelRevision = 0;
    // Bumped by every new check or cancel, so a late answer is ignored.
    quint64 m_checkGeneration = 0;
    bool m_busy = false;
    QNetworkAccessManager *m_network = nullptr;
    QPointer<OpenAIModelList> m_request;
    QPointer<OpenAIKeyCheck> m_check;
};
