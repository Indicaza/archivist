#include "ai_key_check.h"

#include "Core/Domains/AI/ai_settings.h"
#include "Core/Domains/AI/credential_check.h"

AIKeyCheck::AIKeyCheck(AISettings *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
}

AIKeyCheck::~AIKeyCheck()
{
    drop();
    m_candidate.fill(QLatin1Char('\0'));
    m_candidate.clear();
}

QString AIKeyCheck::state() const
{
    return m_state;
}

QString AIKeyCheck::message() const
{
    return m_message;
}

bool AIKeyCheck::candidateReady() const
{
    return m_candidateAccepted && !m_candidate.isEmpty();
}

QString AIKeyCheck::pendingDestination() const
{
    return m_state == QLatin1String("confirm-destination") ? m_destination.toString() : QString();
}

bool AIKeyCheck::activeKey() const
{
    return !m_lastWasCandidate;
}

void AIKeyCheck::testCandidateKey(const QString &key, const QString &confirmedDestination)
{
    const QString trimmed = key.trimmed();

    if (trimmed.isEmpty()) {
        cancel();
        setState({}, QStringLiteral("Paste an OpenAI API key first."));
        return;
    }

    start(trimmed, true, confirmedDestination);
}

void AIKeyCheck::testActiveKey(const QString &confirmedDestination)
{
    if (!m_settings) {
        return;
    }

    const QString key = m_settings->activeOpenAIKey();

    if (key.isEmpty()) {
        cancel();
        m_lastWasCandidate = false;
        setState({}, QStringLiteral("No OpenAI key is set up yet."));
        return;
    }

    start(key, false, confirmedDestination);
}

void AIKeyCheck::confirmDestination()
{
    if (m_state != QLatin1String("confirm-destination")) {
        return;
    }

    // Confirms the URL the person was shown, not whatever is in use now:
    // start() asks again if the two differ.
    const QString confirmed = m_destination.toString();

    if (m_lastWasCandidate) {
        start(m_candidate, true, confirmed);
    } else {
        testActiveKey(confirmed);
    }
}

void AIKeyCheck::retry()
{
    // A retry never carries an earlier confirmation: the URL is looked up
    // again and a custom one is confirmed again unless it is unchanged and
    // was trusted this session.
    const QString confirmed = m_settings && m_settings->isTrustedDestination(m_destination) ? m_destination.toString() : QString();

    if (m_lastWasCandidate) {
        if (m_candidate.isEmpty()) {
            setState({}, QStringLiteral("Paste an OpenAI API key first."));
            return;
        }
        start(m_candidate, true, confirmed);
    } else {
        testActiveKey(confirmed);
    }
}

void AIKeyCheck::start(const QString &key, bool candidate, const QString &confirmedDestination)
{
    drop();

    if (!m_settings) {
        return;
    }

    const quint64 generation = ++m_generation;
    m_lastWasCandidate = candidate;
    m_candidate = candidate ? key : QString();
    m_candidateAccepted = false;
    m_destination = m_settings->openAIBaseUrl();
    const QString host = AISettings::hostOf(m_destination);

    if (!m_destination.isValid() || m_destination.host().isEmpty() || CredentialCheck::isInsecureRemoteUrl(m_destination)) {
        setState(QStringLiteral("unavailable"),
                 QStringLiteral("OPENAI_BASE_URL points to %1 without https, so Archivist won't send a key there.")
                     .arg(host.isEmpty() ? m_destination.toString() : host));
        return;
    }

    const bool official = CredentialCheck::isOfficialOpenAIUrl(m_destination);

    if (!official && confirmedDestination != m_destination.toString()) {
        // Either nothing was confirmed, or the URL changed after the person
        // confirmed a different one.
        const bool changedSinceConfirm = !confirmedDestination.isEmpty();
        setState(QStringLiteral("confirm-destination"),
                 (changedSinceConfirm ? QStringLiteral("The OpenAI address changed to %1 since you confirmed it. ")
                                      : QStringLiteral("OPENAI_BASE_URL sends OpenAI requests to %1, not api.openai.com. "))
                         .arg(m_destination.toString())
                     + QStringLiteral("Check the key there only if you trust that server."));
        return;
    }

    if (!official) {
        m_settings->trustDestination(m_destination);
    }

    if (!candidate) {
        m_activeFingerprint = m_settings->connectionFingerprint();
        m_checkingActive = true;
        m_settings->beginConnectionCheck(m_activeFingerprint);
    }

    auto *check = new OpenAIKeyCheck(m_settings->network(), m_destination, key, this);
    m_check = check;
    setState(QStringLiteral("checking"), QStringLiteral("Checking with %1…").arg(host));

    connect(check, &OpenAIKeyCheck::finished, this, [this, check, candidate, generation](CredentialCheck::Outcome outcome, const QString &code) {
        check->deleteLater();

        // A newer check or a cancel came after this one started.
        if (generation != m_generation) {
            return;
        }

        m_check = nullptr;
        const bool accepted = outcome == CredentialCheck::Outcome::Accepted;
        QString message = CredentialCheck::messageFor(outcome, code);

        if (candidate) {
            m_candidateAccepted = accepted;

            if (accepted) {
                message = QStringLiteral("Key accepted. Save to start using it.");
            }
        } else if (m_settings) {
            m_checkingActive = false;
            m_settings->finishConnectionCheck(m_activeFingerprint, outcome, message);
        }

        setState(CredentialCheck::outcomeId(outcome), message);
    });
    check->start();
}

void AIKeyCheck::drop()
{
    ++m_generation;

    if (m_check) {
        m_check->abort();
        m_check->deleteLater();
        m_check = nullptr;
    }

    if (m_checkingActive) {
        m_checkingActive = false;

        if (m_settings) {
            m_settings->abandonConnectionCheck(m_activeFingerprint);
        }
    }
}

void AIKeyCheck::cancel()
{
    drop();
    m_candidate.fill(QLatin1Char('\0'));
    m_candidate.clear();
    m_candidateAccepted = false;
    m_lastWasCandidate = true;
    m_destination = QUrl();
    setState({}, {});
}

bool AIKeyCheck::readyToAdopt()
{
    if (!m_settings) {
        return false;
    }

    if (!candidateReady()) {
        setState(m_state, QStringLiteral("Check the key before using it."));
        return false;
    }

    // The key was accepted by m_destination. If OPENAI_BASE_URL or the .env
    // now points elsewhere, that answer says nothing about the new place.
    if (m_settings->openAIBaseUrl() != m_destination) {
        m_candidateAccepted = false;
        setState(QStringLiteral("destination-changed"),
                 QStringLiteral("The OpenAI address changed to %1 after the check, so the key wasn't used. Check it again.")
                     .arg(m_settings->openAIBaseUrl().toString()));
        return false;
    }

    return true;
}

void AIKeyCheck::forgetCandidate()
{
    m_candidate.fill(QLatin1Char('\0'));
    m_candidate.clear();
    m_candidateAccepted = false;
    m_destination = QUrl();
    setState({}, {});
    emit saved();
}

bool AIKeyCheck::save()
{
    if (!readyToAdopt()) {
        return false;
    }

    QString error;

    if (!m_settings->adoptCheckedKey(m_candidate, m_destination, &error)) {
        // The candidate stays in memory so Save (or session use) can be
        // retried; the key in use is untouched.
        setState(QStringLiteral("storage-failed"),
                 QStringLiteral("Could not save the key to the %1: %2 Your previous setup is unchanged.").arg(m_settings->keyLocation(), error));
        return false;
    }

    forgetCandidate();
    return true;
}

bool AIKeyCheck::useForSession()
{
    if (!readyToAdopt()) {
        return false;
    }

    m_settings->adoptCheckedKeyForSession(m_candidate, m_destination);
    forgetCandidate();
    return true;
}

void AIKeyCheck::setState(const QString &state, const QString &message)
{
    m_state = state;
    m_message = message;
    emit changed(); // candidateReady may change with the same state
}
