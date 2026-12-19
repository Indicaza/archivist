#include "ai_settings.h"

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/credential_check.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Support/secret_store.h"

#include <QDateTime>
#include <QHash>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QUrl>

AISettings::AISettings(QObject *parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
{
}

AISettings::~AISettings()
{
    dropCheck();
    m_candidate.clear();
}

void AISettings::setDatabasePath(const QString &databasePath)
{
    m_databasePath = databasePath;
    reload();
}

void AISettings::reload()
{
    m_keySource = AIProvider::openAIKeySource(m_databasePath);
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
        {QStringLiteral("env-file"), QStringLiteral(".env file")},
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
    return SecretStore::locationName();
}

bool AISettings::persistentStorageAvailable() const
{
    return SecretStore::persistentAvailable();
}

bool AISettings::sessionOnlyKey() const
{
    return SecretStore::hasSessionSecret(AIProvider::openAIKeyAccount);
}

QString AISettings::openAIHost() const
{
    const QUrl url = AIProvider::openAIConfig(m_databasePath).baseUrl;
    return url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port()) : url.host();
}

bool AISettings::openAIHostIsCustom() const
{
    return !CredentialCheck::isOfficialOpenAIUrl(AIProvider::openAIConfig(m_databasePath).baseUrl);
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

QString AISettings::checkState() const
{
    return m_checkState;
}

QString AISettings::checkMessage() const
{
    return m_checkMessage;
}

bool AISettings::candidateReady() const
{
    return m_candidateAccepted && !m_candidate.isEmpty();
}

QString AISettings::lastCheckedAt() const
{
    return m_lastCheckedAt;
}

void AISettings::testCandidateKey(const QString &key, bool destinationConfirmed)
{
    const QString trimmed = key.trimmed();

    if (trimmed.isEmpty()) {
        cancelCheck();
        setCheck({}, QStringLiteral("Paste an OpenAI API key first."));
        return;
    }

    startCheck(trimmed, true, destinationConfirmed);
}

void AISettings::testActiveKey(bool destinationConfirmed)
{
    m_candidate.clear();
    m_candidateAccepted = false;
    const QString key = AIProvider::openAIConfig(m_databasePath).apiKey;

    if (key.isEmpty()) {
        dropCheck();
        setCheck({}, QStringLiteral("No OpenAI key is set up yet."));
        return;
    }

    startCheck(key, false, destinationConfirmed);
}

void AISettings::startCheck(const QString &key, bool candidate, bool destinationConfirmed)
{
    dropCheck();
    const quint64 generation = ++m_checkGeneration;
    m_candidate = candidate ? key : QString();
    m_candidateAccepted = false;
    const QUrl baseUrl = AIProvider::openAIConfig(m_databasePath).baseUrl;

    if (!baseUrl.isValid() || baseUrl.host().isEmpty() || CredentialCheck::isInsecureRemoteUrl(baseUrl)) {
        m_candidate.clear();
        setCheck(QStringLiteral("unavailable"),
                 QStringLiteral("OPENAI_BASE_URL points to %1 without https, so Archivist won't send a key there.")
                     .arg(baseUrl.host().isEmpty() ? baseUrl.toString() : baseUrl.host()));
        return;
    }

    if (!destinationConfirmed && !CredentialCheck::isOfficialOpenAIUrl(baseUrl)) {
        setCheck(QStringLiteral("confirm-destination"),
                 QStringLiteral("OPENAI_BASE_URL sends OpenAI requests to %1, not api.openai.com. Check the key there only if you trust that server.")
                     .arg(openAIHost()));
        return;
    }

    auto *check = new OpenAIKeyCheck(m_network, baseUrl, key, this);
    m_check = check;
    setCheck(QStringLiteral("checking"), QStringLiteral("Checking with %1…").arg(openAIHost()));

    connect(check, &OpenAIKeyCheck::finished, this, [this, check, candidate, generation](CredentialCheck::Outcome outcome, const QString &code) {
        check->deleteLater();

        // A newer check or a cancel came after this one started.
        if (generation != m_checkGeneration) {
            return;
        }

        m_check = nullptr;
        const bool accepted = outcome == CredentialCheck::Outcome::Accepted;
        QString message = CredentialCheck::messageFor(outcome, code);

        if (candidate) {
            m_candidateAccepted = accepted;

            if (accepted) {
                message = QStringLiteral("Key accepted. Save to start using it.");
            } else {
                m_candidate.clear();
            }
        } else if (accepted) {
            m_lastCheckedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        }

        setCheck(CredentialCheck::outcomeId(outcome), message);
    });
    check->start();
}

void AISettings::dropCheck()
{
    ++m_checkGeneration;

    if (m_check) {
        m_check->abort();
        m_check->deleteLater();
        m_check = nullptr;
    }
}

void AISettings::cancelCheck()
{
    dropCheck();
    m_candidate.clear();
    m_candidateAccepted = false;
    setCheck({}, {});
}

bool AISettings::saveCandidateKey()
{
    if (!candidateReady()) {
        setCheck(m_checkState, QStringLiteral("Check the key before saving it."));
        return false;
    }

    QString error;

    if (!storeKey(m_candidate, &error)) {
        // The candidate stays in memory so Save can be retried; the key in
        // use is untouched.
        setCheck(QStringLiteral("storage-failed"), QStringLiteral("Could not save the key to the %1: %2 Your previous setup is unchanged.")
                                                       .arg(keyLocation(), error));
        return false;
    }

    m_candidate.clear();
    m_candidateAccepted = false;
    reload();

    if (m_keySource == QLatin1String("app")) {
        m_lastCheckedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    }

    setCheck({}, {});
    setMessages(QStringLiteral("Saved to the %1.%2").arg(keyLocation(), shadowNotice()), {});

    // A shadowed key changes nothing in use, so the notice above stays.
    if (m_keySource == QLatin1String("app")) {
        refreshModels(AIProvider::openAIProvider);
    }

    return true;
}

bool AISettings::useCandidateForSession()
{
    if (!candidateReady()) {
        setCheck(m_checkState, QStringLiteral("Check the key before using it."));
        return false;
    }

    SecretStore::setSessionSecret(AIProvider::openAIKeyAccount, m_candidate);
    m_candidate.clear();
    m_candidateAccepted = false;
    reload();
    setCheck({}, {});
    setMessages(QStringLiteral("Using this key until Archivist quits. It isn't saved anywhere.%1").arg(shadowNotice()), {});

    if (m_keySource == QLatin1String("app")) {
        refreshModels(AIProvider::openAIProvider);
    }

    return true;
}

bool AISettings::storeKey(const QString &key, QString *error)
{
    if (!SecretStore::write(AIProvider::openAIKeyAccount, key, error)) {
        return false;
    }

    // Only once the new copy reads back is the older plain copy removed.
    if (SecretStore::read(AIProvider::openAIKeyAccount) != key) {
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
    if (m_keySource == QLatin1String("environment")) {
        return QStringLiteral(" OPENAI_API_KEY in the environment still takes precedence, so the saved key isn't in use. "
                              "Unset it and restart Archivist to use the saved key.");
    }

    if (m_keySource == QLatin1String("env-file")) {
        return QStringLiteral(" %1 still sets OPENAI_API_KEY and takes precedence, so the saved key isn't in use. "
                              "Remove that line to use the saved key; no restart is needed.")
            .arg(envFilePath());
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

void AISettings::removeOpenAIKey()
{
    cancelCheck();
    SecretStore::remove(AIProvider::openAIKeyAccount);
    QSettings().remove(QStringLiteral("ai/openaiApiKey"));
    m_lastCheckedAt.clear();
    emit checkChanged();
    reload();

    if (m_keySource == QStringLiteral("environment")) {
        setMessages({}, QStringLiteral("Removed the saved key, but OPENAI_API_KEY is still set in the environment."));
    } else if (m_keySource == QStringLiteral("env-file")) {
        setMessages({}, QStringLiteral("Removed the saved key, but %1 still sets OPENAI_API_KEY, so that key is now in use.").arg(envFilePath()));
    } else {
        setMessages(QStringLiteral("Removed the key from the %1.").arg(keyLocation()), {});
    }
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
    if (!AIProvider::isKnownProvider(provider) || m_databasePath.isEmpty()) {
        return;
    }

    if (m_request) {
        m_request->abort();
        m_request->deleteLater();
    }

    m_keySource = AIProvider::openAIKeySource(m_databasePath);
    emit changed();
    const AIProvider::OpenAIConfig config = AIProvider::configFor(provider, m_databasePath);

    if (provider == AIProvider::openAIProvider && config.apiKey.isEmpty()) {
        setMessages({}, QStringLiteral("Add an OpenAI API key to load OpenAI models."));
        return;
    }

    const QString path = cachePath();
    const bool local = provider == AIProvider::localProvider;
    auto *request = new OpenAIModelList(m_network, config, this);
    m_request = request;
    setBusy(true);
    setMessages(QStringLiteral("Loading models..."), {});

    connect(request, &OpenAIModelList::finished, this, [this, request, provider, path, local](const QVariantList &models) {
        request->deleteLater();
        ModelCatalogCache::applyDiscovery(path, provider, models);
        ++m_modelRevision;
        emit modelsChanged();
        setBusy(false);
        const int count = ModelCatalogCache::models(path, provider).size();

        if (local && count == 0) {
            setMessages({}, QStringLiteral("The server is running but has no models. Pull one first, for example: ollama pull llama3.2"));
        } else {
            setMessages(count == 1 ? QStringLiteral("1 model available.") : QStringLiteral("%1 models available.").arg(count), {});
        }
    });
    connect(request, &OpenAIModelList::failed, this, [this, request, provider, path, local](const QString &message) {
        request->deleteLater();
        ModelCatalogCache::recordDiscoveryFailure(path, provider, message);
        ++m_modelRevision;
        emit modelsChanged();
        setBusy(false);

        if (local) {
            setMessages({}, QStringLiteral("No model server answered at %1. Start Ollama or LM Studio, or change the address.").arg(AIProvider::localBaseUrl()));
        } else {
            setMessages({}, message);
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

void AISettings::setCheck(const QString &state, const QString &message)
{
    if (m_checkState == state && m_checkMessage == message) {
        emit checkChanged(); // candidateReady may still have changed
        return;
    }

    m_checkState = state;
    m_checkMessage = message;
    emit checkChanged();
}

void AISettings::setBusy(bool busy)
{
    if (m_busy != busy) {
        m_busy = busy;
        emit busyChanged();
    }
}
