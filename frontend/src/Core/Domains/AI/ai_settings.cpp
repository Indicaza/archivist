#include "ai_settings.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/credential_check.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Domains/Models/model_retirements.h"
#include "Core/Support/secret_store.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QTimer>
#include <QUrl>

AISettings::AISettings(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
}

AISettings::~AISettings() = default;

void AISettings::setDatabasePath(const QString &databasePath)
{
    m_databasePath = databasePath;
    reload();

    // A saved key that can't be unlocked (its vault key file is gone, or the
    // row was changed) is reported once, so the person knows to enter it
    // again instead of finding AI silently disconnected.
    QString problem;
    if (m_keySource.isEmpty() && !databasePath.isEmpty()
        && SecretStore::readProviderKey(databasePath, AIProvider::openAIKeyAccount, &problem).isEmpty() && !problem.isEmpty()) {
        setMessages({}, problem);
    }
}

void AISettings::reload()
{
    m_keySource = AIProvider::openAIKeySource(m_databasePath);
    refreshConnectionFingerprint();
    ++m_modelRevision;
    emit changed();
    emit modelsChanged();
}

bool AISettings::openAIKeyConfigured() const
{
    return !m_keySource.isEmpty();
}

QString AISettings::openAIKeySource() const
{
    return m_keySource;
}

QVariantList AISettings::openAIKeySources() const
{
    static const QHash<QString, QString> labels{
        {QStringLiteral("environment"), QStringLiteral("OPENAI_API_KEY in the environment")},
        {QStringLiteral("app"), QStringLiteral("Saved in Archivist")},
        {QStringLiteral("session"), QStringLiteral("This session only")},
    };
    QVariantList result;
    bool found = false;

    for (const AIProvider::KeySource &source : AIProvider::openAIKeySources(m_databasePath)) {
        const bool active = source.present && !found;
        found = found || source.present;
        const bool session = source.id == QLatin1String("app") && sessionOnlyKey();
        result.append(QVariantMap{
            {QStringLiteral("id"), source.id},
            {QStringLiteral("label"), labels.value(session ? QStringLiteral("session") : source.id)},
            {QStringLiteral("present"), source.present},
            {QStringLiteral("active"), active},
            {QStringLiteral("location"), source.location},
        });
    }

    return result;
}

QString AISettings::envFilePath() const
{
    return m_databasePath.isEmpty() ? QString() : AIProvider::envFilePath(m_databasePath);
}

QString AISettings::keyLocation() const
{
    return SecretStore::providerKeyLocationName();
}

bool AISettings::persistentStorageAvailable() const
{
    // The encrypted vault needs no keyring, so it is there on every
    // platform. A failed save still offers the session-only key.
    return true;
}

bool AISettings::sessionOnlyKey() const
{
    return SecretStore::hasSessionSecret(AIProvider::openAIKeyAccount);
}

QString AISettings::openAIHost() const
{
    const QUrl url = AIProvider::openAIBaseUrl(m_databasePath);
    return url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port()) : url.host();
}

bool AISettings::openAIHostIsCustom() const
{
    return !CredentialCheck::isOfficialOpenAIUrl(AIProvider::openAIBaseUrl(m_databasePath));
}

QString AISettings::localBaseUrl() const
{
    return AIProvider::localBaseUrl();
}

QString AISettings::defaultLocalBaseUrl() const
{
    return AIProvider::defaultLocalBaseUrl;
}

QVariantList AISettings::providers() const
{
    return {
        QVariantMap{{QStringLiteral("id"), AIProvider::openAIProvider}, {QStringLiteral("label"), QStringLiteral("OpenAI")}},
        QVariantMap{{QStringLiteral("id"), AIProvider::localProvider}, {QStringLiteral("label"), QStringLiteral("Local model server")}},
    };
}

bool AISettings::busy() const
{
    return m_busy;
}

QString AISettings::statusMessage() const
{
    return m_statusMessage;
}

QString AISettings::errorMessage() const
{
    return m_errorMessage;
}

int AISettings::modelRevision() const
{
    return m_modelRevision;
}

QString AISettings::connectionState() const
{
    return m_connectionState;
}

QString AISettings::connectionMessage() const
{
    return m_connectionMessage;
}

QString AISettings::lastCheckedAt() const
{
    return m_lastCheckedAt;
}

bool AISettings::savedKeyPresent() const
{
    for (const AIProvider::KeySource &source : AIProvider::openAIKeySources(m_databasePath)) {
        if (source.id == QLatin1String("app")) {
            return source.present;
        }
    }
    return false;
}

AIKeyCheck *AISettings::createKeyCheck(QObject *owner)
{
    // Parented to its panel, so it (and any key in it) goes with the panel.
    return new AIKeyCheck(this, owner ? owner : this);
}

QUrl AISettings::openAIBaseUrl() const
{
    return AIProvider::openAIBaseUrl(m_databasePath);
}

QString AISettings::activeOpenAIKey() const
{
    return AIProvider::openAIConfig(m_databasePath).apiKey;
}

QByteArray AISettings::connectionFingerprint() const
{
    const AIProvider::OpenAIConfig config = AIProvider::openAIConfig(m_databasePath);

    if (config.apiKey.isEmpty()) {
        return {};
    }

    // Kept in memory only; a hash so the key itself isn't copied around.
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(AIProvider::openAIKeySource(m_databasePath).toUtf8());
    hash.addData(QByteArrayView("\n"));
    hash.addData(config.baseUrl.toString().toUtf8());
    hash.addData(QByteArrayView("\n"));
    hash.addData(config.apiKey.toUtf8());
    return hash.result();
}

QString AISettings::hostOf(const QUrl &url)
{
    return url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port()) : url.host();
}

QNetworkAccessManager *AISettings::network() const
{
    return m_network;
}

void AISettings::trustDestination(const QUrl &url)
{
    m_trustedDestinations.insert(url.toString());
}

bool AISettings::isTrustedDestination(const QUrl &url) const
{
    return url.isValid() && m_trustedDestinations.contains(url.toString());
}

void AISettings::refreshConnectionFingerprint()
{
    const QByteArray fingerprint = connectionFingerprint();

    if (fingerprint == m_connectionFingerprint && !(fingerprint.isEmpty() && m_connectionState != QLatin1String("none"))) {
        return;
    }

    // The key, its source or its destination changed: whatever was known
    // about the old setup says nothing about this one.
    m_connectionFingerprint = fingerprint;
    m_lastCheckedAt.clear();
    m_checksInFlight = 0;
    setConnection(fingerprint.isEmpty() ? QStringLiteral("none") : QStringLiteral("configured"),
                  fingerprint.isEmpty() ? QString() : QStringLiteral("Not checked yet."));
}

void AISettings::beginConnectionCheck(const QByteArray &fingerprint)
{
    refreshConnectionFingerprint();

    if (fingerprint != m_connectionFingerprint) {
        return;
    }

    if (m_checksInFlight++ == 0) {
        m_connectionBeforeCheck = m_connectionState;
    }

    setConnection(QStringLiteral("checking"), QStringLiteral("Checking…"));
}

void AISettings::finishConnectionCheck(const QByteArray &fingerprint, CredentialCheck::Outcome outcome, const QString &message)
{
    refreshConnectionFingerprint();

    if (fingerprint != m_connectionFingerprint) {
        return; // an answer about a setup that is no longer in use
    }

    m_checksInFlight = qMax(0, m_checksInFlight - 1);
    QString state;

    switch (outcome) {
    case CredentialCheck::Outcome::Accepted:
        state = QStringLiteral("connected");
        m_lastCheckedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        break;
    case CredentialCheck::Outcome::InvalidKey:
        state = QStringLiteral("invalid");
        break;
    case CredentialCheck::Outcome::AccessRestricted:
    case CredentialCheck::Outcome::RateLimited:
        state = QStringLiteral("restricted");
        break;
    case CredentialCheck::Outcome::Offline:
    case CredentialCheck::Outcome::ProviderUnavailable:
        state = QStringLiteral("unreachable");
        break;
    }

    if (state != QLatin1String("connected")) {
        m_lastCheckedAt.clear();
    }

    setConnection(state, message);
}

void AISettings::abandonConnectionCheck(const QByteArray &fingerprint)
{
    if (fingerprint != m_connectionFingerprint || m_checksInFlight == 0) {
        return;
    }

    if (--m_checksInFlight == 0 && m_connectionState == QLatin1String("checking")) {
        setConnection(m_connectionBeforeCheck, m_connectionBeforeCheck == QLatin1String("configured") ? QStringLiteral("Not checked yet.")
                                                                                                    : m_connectionMessage);
    }
}

bool AISettings::adoptCheckedKey(const QString &key, const QUrl &destination, QString *error)
{
    if (!storeKey(key, error)) {
        return false;
    }

    reload();
    const bool inUse = m_keySource == QLatin1String("app");

    // The saved key is the one in use and was just accepted by the URL in
    // use: that is a real, current check.
    if (inUse && openAIBaseUrl() == destination) {
        finishConnectionCheck(connectionFingerprint(), CredentialCheck::Outcome::Accepted, QStringLiteral("Key accepted."));
    }

    setMessages(QStringLiteral("Saved to the %1.%2").arg(keyLocation(), shadowNotice()), {});

    // A shadowed key changes nothing in use, so the notice above stays.
    if (inUse) {
        refreshModels(AIProvider::openAIProvider);
    }

    return true;
}

void AISettings::adoptCheckedKeyForSession(const QString &key, const QUrl &destination)
{
    SecretStore::setSessionSecret(AIProvider::openAIKeyAccount, key);
    reload();
    const bool inUse = m_keySource == QLatin1String("app");

    if (inUse && openAIBaseUrl() == destination) {
        finishConnectionCheck(connectionFingerprint(), CredentialCheck::Outcome::Accepted, QStringLiteral("Key accepted."));
    }

    setMessages(QStringLiteral("Using this key until Archivist quits. It isn't saved anywhere.%1").arg(shadowNotice()), {});

    if (inUse) {
        refreshModels(AIProvider::openAIProvider);
    }
}

bool AISettings::storeKey(const QString &key, QString *error)
{
    if (!SecretStore::writeProviderKey(m_databasePath, AIProvider::openAIKeyAccount, key, error)) {
        return false;
    }

    // Only once the new copy reads back is the older plain copy removed.
    if (SecretStore::readProviderKey(m_databasePath, AIProvider::openAIKeyAccount) != key) {
        if (error) {
            *error = QStringLiteral("The saved key could not be read back.");
        }
        return false;
    }

    QSettings().remove(QStringLiteral("ai/openaiApiKey"));
    return true;
}

QString AISettings::shadowNotice() const
{
    // Only a disposable test profile reads OPENAI_API_KEY (see
    // AIProvider::openAIConfig).
    if (m_keySource == QLatin1String("environment")) {
        return QStringLiteral(" OPENAI_API_KEY in the environment still takes precedence, so the saved key isn't in use. "
                              "Unset it and restart Archivist to use the saved key.");
    }

    return {};
}

QString AISettings::cachePath() const
{
    return ModelCatalogCache::cachePathForDatabase(m_databasePath);
}

QVariantList AISettings::models(const QString &provider) const
{
    QVariantList result;

    if (m_databasePath.isEmpty()) {
        return result;
    }

    for (const QVariant &value : ModelCatalogCache::models(cachePath(), provider)) {
        const QVariantMap definition = value.toMap();
        result.append(QVariantMap{
            {QStringLiteral("modelId"), definition.value(QStringLiteral("modelId"))},
            {QStringLiteral("displayName"), definition.value(QStringLiteral("displayName"), definition.value(QStringLiteral("modelId")))},
            {QStringLiteral("status"), definition.value(QStringLiteral("status"))},
        });
    }

    return result;
}

QVariantMap AISettings::health(const QString &provider) const
{
    return m_databasePath.isEmpty() ? QVariantMap() : ModelCatalogCache::health(cachePath(), provider);
}

bool AISettings::saveOpenAIKey(const QString &key)
{
    const QString trimmed = key.trimmed();

    if (trimmed.isEmpty()) {
        setMessages({}, QStringLiteral("Paste an OpenAI API key first."));
        return false;
    }

    QString error;

    if (!storeKey(trimmed, &error)) {
        setMessages({}, QStringLiteral("Could not save the key to the %1: %2").arg(keyLocation(), error));
        return false;
    }

    reload();
    setMessages(QStringLiteral("Saved to the %1.%2").arg(keyLocation(), shadowNotice()), {});

    if (m_keySource == QLatin1String("app")) {
        refreshModels(AIProvider::openAIProvider);
    }
    return true;
}

bool AISettings::removeOpenAIKey()
{
    const bool hadSavedKey = savedKeyPresent();
    QString removeError;
    const bool removedFromVault = SecretStore::removeProviderKey(m_databasePath, AIProvider::openAIKeyAccount, &removeError);
    QSettings().remove(QStringLiteral("ai/openaiApiKey"));
    reload();

    // Check it is really gone rather than trusting the call.
    if (!removedFromVault || savedKeyPresent()) {
        setMessages({}, removeError.isEmpty()
                            ? QStringLiteral("Archivist couldn't remove the key saved in the %1. Nothing changed. Try again.").arg(keyLocation())
                            : removeError);
        return false;
    }

    const QString removed = hadSavedKey ? QStringLiteral("Removed the key saved in Archivist.") : QStringLiteral("No key was saved in Archivist.");

    if (m_keySource == QStringLiteral("environment")) {
        setMessages(removed + QStringLiteral(" OPENAI_API_KEY from the environment is still set, so that key stays in use."),
                    {});
    } else {
        setMessages(QStringLiteral("Removed the key from the %1. Archivist has no OpenAI key now.").arg(keyLocation()), {});
    }

    return true;
}

void AISettings::setLocalBaseUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    const QUrl parsed(trimmed);

    if (!trimmed.isEmpty() && (!parsed.isValid() || !parsed.scheme().startsWith(QStringLiteral("http")) || parsed.host().isEmpty())) {
        setMessages({}, QStringLiteral("Use an address like %1.").arg(AIProvider::defaultLocalBaseUrl));
        return;
    }

    AIProvider::setLocalBaseUrl(trimmed);
    emit changed();
    refreshModels(AIProvider::localProvider);
}

void AISettings::refreshModels(const QString &provider)
{
    startRefresh(provider, false);
}

void AISettings::refreshModelsIfStale(const QString &provider, int maxAgeSeconds)
{
    // Never interrupts a load, least of all one the person asked for.
    if (!AIProvider::isKnownProvider(provider) || m_databasePath.isEmpty() || m_request) {
        return;
    }

    const QDateTime checkedAt = QDateTime::fromString(
        ModelCatalogCache::health(cachePath(), provider).value(QStringLiteral("checkedAt")).toString(), Qt::ISODateWithMs);

    if (checkedAt.isValid() && checkedAt.secsTo(QDateTime::currentDateTimeUtc()) < maxAgeSeconds) {
        return;
    }

    startRefresh(provider, true);
}

void AISettings::startAutomaticRefresh(int intervalMs)
{
    if (!m_refreshTimer) {
        m_refreshTimer = new QTimer(this);
        connect(m_refreshTimer, &QTimer::timeout, this, [this, intervalMs] {
            refreshKnownProviders(intervalMs / 1000 - 60);
        });
    }

    m_refreshTimer->start(intervalMs);
    // After the event loop starts, so startup isn't held up by the network.
    QTimer::singleShot(0, this, [this] { refreshKnownProviders(0); });
}

void AISettings::refreshKnownProviders(int maxAgeSeconds)
{
    if (!m_request) {
        refreshModelsIfStale(AIProvider::openAIProvider, maxAgeSeconds);
    }

    // A local server is asked only once the person has used one, and only
    // after OpenAI's answer, since one load runs at a time.
    if (!ModelCatalogCache::health(cachePath(), AIProvider::localProvider).isEmpty()) {
        if (m_request) {
            QPointer<OpenAIModelList> pending = m_request;
            connect(pending, &QObject::destroyed, this, [this, maxAgeSeconds] {
                QTimer::singleShot(0, this, [this, maxAgeSeconds] {
                    refreshModelsIfStale(AIProvider::localProvider, maxAgeSeconds);
                });
            });
        } else {
            refreshModelsIfStale(AIProvider::localProvider, maxAgeSeconds);
        }
    }
}

QVariantMap AISettings::modelRetirement(const QString &provider, const QString &model) const
{
    return ModelRetirements::toVariant(provider, model);
}

void AISettings::startRefresh(const QString &provider, bool quiet)
{
    if (!AIProvider::isKnownProvider(provider) || m_databasePath.isEmpty()) {
        return;
    }

    if (m_request) {
        m_request->abort();
        m_request->deleteLater();
    }

    m_keySource = AIProvider::openAIKeySource(m_databasePath);
    refreshConnectionFingerprint();
    emit changed();
    const AIProvider::OpenAIConfig config = AIProvider::configFor(provider, m_databasePath);
    // A quiet refresh never replaces what Settings is showing.
    const auto say = [this, quiet](const QString &status, const QString &error) {
        if (!quiet) {
            setMessages(status, error);
        }
    };

    if (provider == AIProvider::openAIProvider && config.apiKey.isEmpty()) {
        say({}, QStringLiteral("Add an OpenAI API key to load OpenAI models."));
        return;
    }

    // Listing models sends the key, so it goes only where a key check could:
    // the official API, or a custom address the person confirmed.
    if (provider == AIProvider::openAIProvider) {
        if (CredentialCheck::isInsecureRemoteUrl(config.baseUrl)) {
            say({}, QStringLiteral("OPENAI_BASE_URL points to %1 without https, so Archivist won't send a key there.").arg(hostOf(config.baseUrl)));
            return;
        }

        if (!CredentialCheck::isOfficialOpenAIUrl(config.baseUrl) && !isTrustedDestination(config.baseUrl)) {
            say({}, QStringLiteral("Test the key with %1 first; Archivist sends it to a custom address only after you confirm it.")
                        .arg(hostOf(config.baseUrl)));
            return;
        }
    }

    const QString path = cachePath();
    const bool local = provider == AIProvider::localProvider;
    auto *request = new OpenAIModelList(m_network, config, this);
    m_request = request;
    setBusy(true);
    say(QStringLiteral("Loading models..."), {});

    connect(request, &OpenAIModelList::finished, this, [this, request, provider, path, local, say](const QVariantList &models) {
        request->deleteLater();
        if (m_request == request) {
            m_request = nullptr;
        }
        ModelCatalogCache::applyDiscovery(path, provider, models);
        ++m_modelRevision;
        emit modelsChanged();
        setBusy(false);
        const int count = ModelCatalogCache::models(path, provider).size();

        if (local && count == 0) {
            say({}, QStringLiteral("The server is running but has no models. Pull one first, for example: ollama pull llama3.2"));
        } else {
            say(count == 1 ? QStringLiteral("1 model available.") : QStringLiteral("%1 models available.").arg(count), {});
        }
    });
    connect(request, &OpenAIModelList::failed, this, [this, request, provider, path, local, say](const QString &message) {
        request->deleteLater();
        if (m_request == request) {
            m_request = nullptr;
        }
        ModelCatalogCache::recordDiscoveryFailure(path, provider, message);
        ++m_modelRevision;
        emit modelsChanged();
        setBusy(false);

        if (local) {
            say({}, QStringLiteral("No model server answered at %1. Start Ollama or LM Studio, or change the address.").arg(AIProvider::localBaseUrl()));
        } else {
            say({}, message);
        }
    });
    request->start();
}

void AISettings::setMessages(const QString &status, const QString &error)
{
    if (m_statusMessage == status && m_errorMessage == error) {
        return;
    }

    m_statusMessage = status;
    m_errorMessage = error;
    emit messageChanged();
}

void AISettings::setConnection(const QString &state, const QString &message)
{
    if (m_connectionState == state && m_connectionMessage == message) {
        emit connectionChanged(); // lastCheckedAt may still have changed
        return;
    }

    m_connectionState = state;
    m_connectionMessage = message;
    emit connectionChanged();
}

void AISettings::setBusy(bool busy)
{
    if (m_busy != busy) {
        m_busy = busy;
        emit busyChanged();
    }
}
