// Checking an OpenAI key before it is kept (onboarding milestone 2). Every
// case runs in a disposable profile with fake keys against a local stand-in
// for GET /v1/models, so nothing reaches a real provider, Keychain or
// settings file.

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_key_check.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Domains/AI/credential_check.h"
#include "Core/Domains/Models/model_catalog_cache.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/secret_redaction.h"
#include "Core/Support/credential_vault.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QSignalSpy>
#include <QHash>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <memory>

namespace
{
QStringList capturedMessages;

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message)
{
    capturedMessages.append(message);
}

constexpr auto goodKey = "sk-archivist-fake-good";
constexpr auto otherGoodKey = "sk-archivist-fake-good-2";
constexpr auto badKey = "sk-archivist-fake-bad";

// Answers GET /v1/models by the bearer key: a key in `statuses` gets that
// status (200 lists one model), anything else 401. `delayMs` holds each
// answer back; `silent` never answers.
class FakeModels final : public QObject
{
public:
    QHash<QByteArray, int> statuses{{goodKey, 200}, {otherGoodKey, 200}};
    QByteArray okBody = R"({"object":"list","data":[{"id":"gpt-5-mini","created":1,"owned_by":"openai"}]})";
    QByteArray errorBody = R"({"error":{"message":"raw provider text sk-archivist-fake-bad","code":"invalid_api_key"}})";
    int delayMs = 0;
    bool silent = false;
    QList<QByteArray> keysSeen;
    QTcpServer server;

    FakeModels()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { handle(socket); });
            }
        });
        server.listen(QHostAddress::LocalHost);
    }

    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()); }

private:
    QHash<QTcpSocket *, QByteArray> m_pending;

    void handle(QTcpSocket *socket)
    {
        QByteArray &data = m_pending[socket];
        data += socket->readAll();

        if (!data.contains("\r\n\r\n")) {
            return;
        }

        QByteArray key;

        for (const QByteArray &line : data.split('\n')) {
            if (line.toLower().startsWith("authorization: bearer ")) {
                key = line.mid(22).trimmed();
            }
        }

        data.clear();
        keysSeen.append(key);

        if (silent) {
            return;
        }

        const int status = statuses.value(key, 401);
        const QByteArray body = status == 200 ? okBody : errorBody;
        const QPointer<QTcpSocket> guarded(socket);
        QTimer::singleShot(delayMs, this, [guarded, status, body]() {
            if (!guarded) {
                return;
            }
            guarded->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                           + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            guarded->disconnectFromHost();
        });
    }
};
} // namespace

class CoreAICredentialCheckTest final : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_profile;
    std::unique_ptr<FakeModels> m_server;
    QString m_databasePath;

    void useFreshProfile()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_profile->path()));
        QVERIFY(AppProfile::isolateSettings());
        QDir(m_profile->path()).mkpath(QStringLiteral("data"));
        m_databasePath = QDir(m_profile->path()).filePath(QStringLiteral("data/archivist.db"));
        // Saved keys go to the encrypted vault in the profile's database.
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
        m_server = std::make_unique<FakeModels>();
        qputenv("OPENAI_BASE_URL", m_server->baseUrl().toUtf8());
    }

    void writeEnvFile(const QByteArray &contents)
    {
        QFile env(QDir(m_profile->path()).filePath(QStringLiteral(".env")));
        QVERIFY(env.open(QIODevice::WriteOnly));
        env.write(contents);
    }

    // The stand-in is a custom destination, so each check confirms exactly
    // its URL.
    QString confirmed() const { return QUrl(m_server->baseUrl()).toString(); }

    void check(AIKeyCheck &keys, const QString &key) const
    {
        keys.testCandidateKey(key, confirmed());
    }

    static void waitForOutcome(const AIKeyCheck &keys, int timeoutMs = 3000)
    {
        QTRY_VERIFY_WITH_TIMEOUT(keys.state() != QStringLiteral("checking"), timeoutMs);
    }

    static void verifyNoSecrets(const AISettings &settings, const AIKeyCheck &keys)
    {
        for (const QString &text : {keys.message(), settings.statusMessage(), settings.errorMessage(), settings.connectionMessage()}) {
            for (const char *key : {goodKey, otherGoodKey, badKey}) {
                QVERIFY2(!text.contains(QLatin1String(key)), qPrintable(text));
            }
            QVERIFY2(!text.contains(QStringLiteral("raw provider text")), qPrintable(text));
        }
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-ai-credential-check-test"));
        qunsetenv("OPENAI_API_KEY");
        qInstallMessageHandler(captureMessage);
    }

    void cleanup()
    {
        qunsetenv("OPENAI_API_KEY");
    }

    void cleanupTestCase()
    {
        qInstallMessageHandler(nullptr);
        for (const QString &message : std::as_const(capturedMessages)) {
            for (const char *key : {goodKey, otherGoodKey, badKey}) {
                QVERIFY2(!message.contains(QLatin1String(key)), qPrintable(message));
            }
        }
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("OPENAI_BASE_URL");
    }

    void statusesMapToOutcomes()
    {
        using CredentialCheck::Outcome;
        QCOMPARE(CredentialCheck::classify(200), Outcome::Accepted);
        QCOMPARE(CredentialCheck::classify(401), Outcome::InvalidKey);
        QCOMPARE(CredentialCheck::classify(403), Outcome::AccessRestricted);
        QCOMPARE(CredentialCheck::classify(429), Outcome::RateLimited);
        QCOMPARE(CredentialCheck::classify(0), Outcome::Offline);
        QCOMPARE(CredentialCheck::classify(408), Outcome::Offline);
        QCOMPARE(CredentialCheck::classify(500), Outcome::ProviderUnavailable);
        QCOMPARE(CredentialCheck::classify(404), Outcome::ProviderUnavailable);
        QVERIFY(CredentialCheck::messageFor(Outcome::RateLimited, QStringLiteral("insufficient_quota")).contains(QStringLiteral("credit")));
        QVERIFY(CredentialCheck::isOfficialOpenAIUrl(QUrl(QStringLiteral("https://api.openai.com/v1"))));
        QVERIFY(!CredentialCheck::isOfficialOpenAIUrl(QUrl(QStringLiteral("http://api.openai.com/v1"))));
        QVERIFY(!CredentialCheck::isOfficialOpenAIUrl(QUrl(QStringLiteral("https://api.openai.com.example.net/v1"))));
        QVERIFY(CredentialCheck::isInsecureRemoteUrl(QUrl(QStringLiteral("http://example.com/v1"))));
        QVERIFY(!CredentialCheck::isInsecureRemoteUrl(QUrl(QStringLiteral("http://127.0.0.1:1234/v1"))));
    }

    // A fresh profile: check, then save, then the key is in use.
    void anAcceptedKeyIsSavedOnlyOnSave()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        QCOMPARE(keys.state(), QStringLiteral("checking"));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("accepted"));
        QVERIFY(keys.candidateReady());
        // Accepted is not saved.
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(SecretStore::readProviderKey(m_databasePath, AIProvider::openAIKeyAccount).isEmpty());

        QVERIFY(keys.save());
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("app"));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));
        QVERIFY(!keys.candidateReady());
        QVERIFY(!settings.lastCheckedAt().isEmpty());
        QCOMPARE(settings.connectionState(), QStringLiteral("connected"));
        verifyNoSecrets(settings, keys);
    }

    // A wrong key while a valid one is in use changes nothing.
    void aBadReplacementKeepsTheWorkingKey()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));

        check(keys, QLatin1String(badKey));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("invalid-key"));
        QVERIFY(!keys.candidateReady());
        QVERIFY(!keys.save());
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));
        verifyNoSecrets(settings, keys);
    }

    // The candidate is tested on its own, even when the old key works.
    void theCandidateIsWhatGetsChecked()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        // Saving refreshes the model list with the saved key; wait it out.
        QTRY_VERIFY(!settings.busy());
        m_server->keysSeen.clear();
        check(keys, QLatin1String(otherGoodKey));
        waitForOutcome(keys);
        QCOMPARE(m_server->keysSeen, QList<QByteArray>{otherGoodKey});
        QVERIFY(keys.save());
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(otherGoodKey));
    }

    // Typing a second key before the first answer: only the second counts.
    void rapidReplacementDropsTheStaleAnswer()
    {
        useFreshProfile();
        m_server->delayMs = 300;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        check(keys, QLatin1String(badKey));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("invalid-key"));
        // Give the first (good) answer time to arrive; it must not land.
        QTest::qWait(500);
        QCOMPARE(keys.state(), QStringLiteral("invalid-key"));
        QVERIFY(!keys.candidateReady());
        QVERIFY(!keys.save());
        QVERIFY(!settings.openAIKeyConfigured());
    }

    void aLateAnswerAfterCancelIsIgnored()
    {
        useFreshProfile();
        m_server->delayMs = 200;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        keys.cancel();
        QCOMPARE(keys.state(), QString());
        QTest::qWait(500);
        QCOMPARE(keys.state(), QString());
        QVERIFY(!keys.candidateReady());
        QVERIFY(!keys.save());
        QVERIFY(!settings.openAIKeyConfigured());
    }

    void noAnswerTimesOut()
    {
        useFreshProfile();
        m_server->silent = true;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        QElapsedTimer timer;
        timer.start();
        check(keys, QLatin1String(otherGoodKey));
        waitForOutcome(keys, CredentialCheck::timeoutMs + 3000);
        QCOMPARE(keys.state(), QStringLiteral("offline"));
        QVERIFY(timer.elapsed() < CredentialCheck::timeoutMs + 2000);
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));
    }

    void eachFailureHasItsOwnOutcome_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QString>("state");
        QTest::newRow("restricted") << 403 << QByteArray(R"({"error":{"message":"x"}})") << QStringLiteral("restricted");
        QTest::newRow("rate limited") << 429 << QByteArray(R"({"error":{"message":"x"}})") << QStringLiteral("rate-limited");
        QTest::newRow("no credit") << 429 << QByteArray(R"({"error":{"message":"x","code":"insufficient_quota"}})") << QStringLiteral("rate-limited");
        QTest::newRow("server error") << 503 << QByteArray("oops") << QStringLiteral("unavailable");
        QTest::newRow("captive portal") << 200 << QByteArray("<html>sign in</html>") << QStringLiteral("unavailable");
    }

    void eachFailureHasItsOwnOutcome()
    {
        QFETCH(int, status);
        QFETCH(QByteArray, body);
        QFETCH(QString, state);
        useFreshProfile();
        m_server->statuses.insert(badKey, status);
        m_server->errorBody = body;
        m_server->okBody = body;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(badKey));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), state);
        QVERIFY(!keys.candidateReady());
        QVERIFY(!keys.message().isEmpty());
        verifyNoSecrets(settings, keys);
    }

    // OPENAI_BASE_URL elsewhere than api.openai.com: ask before sending.
    void aCustomDestinationIsConfirmedFirst()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.openAIHostIsCustom());
        keys.testCandidateKey(QLatin1String(goodKey));
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QVERIFY(keys.message().contains(QStringLiteral("127.0.0.1")));
        QTest::qWait(100);
        QVERIFY(m_server->keysSeen.isEmpty());

        keys.confirmDestination();
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("accepted"));
    }

    void plainHttpToAnotherComputerIsRefused()
    {
        useFreshProfile();
        qputenv("OPENAI_BASE_URL", "http://203.0.113.9/v1");
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        keys.testCandidateKey(QLatin1String(goodKey), QStringLiteral("http://203.0.113.9/v1"));
        QCOMPARE(keys.state(), QStringLiteral("unavailable"));
        QVERIFY(!keys.candidateReady());
        verifyNoSecrets(settings, keys);
    }

    void aStorageFailureKeepsTheCandidateAndSavesNothing()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        waitForOutcome(keys);
        QVERIFY(keys.candidateReady());
        // A folder where the vault's key file should be: no save succeeds.
        QVERIFY(QDir().mkpath(CredentialVault::masterKeyPath(m_databasePath)));
        QVERIFY(!keys.save());
        QCOMPARE(keys.state(), QStringLiteral("storage-failed"));
        QVERIFY(keys.candidateReady());
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(AIProvider::openAIConfig(m_databasePath).apiKey.isEmpty());
        verifyNoSecrets(settings, keys);
    }

    // In a test profile OPENAI_API_KEY wins over the vault; a .env file is
    // never a source. The settings say which one is in use without showing
    // any key.
    void sourcesAreListedInPrecedenceOrder()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        writeEnvFile(QByteArray("OPENAI_API_KEY=") + otherGoodKey + "\n");
        qputenv("OPENAI_API_KEY", badKey);
        settings.reload();

        const QVariantList sources = settings.openAIKeySources();
        QCOMPARE(sources.size(), 2);
        QStringList ids;
        QStringList active;
        for (const QVariant &value : sources) {
            const QVariantMap source = value.toMap();
            ids.append(source.value(QStringLiteral("id")).toString());
            QVERIFY(source.value(QStringLiteral("present")).toBool());
            if (source.value(QStringLiteral("active")).toBool()) {
                active.append(source.value(QStringLiteral("id")).toString());
            }
            for (const QVariant &field : source) {
                for (const char *key : {goodKey, otherGoodKey, badKey}) {
                    QVERIFY(!field.toString().contains(QLatin1String(key)));
                }
            }
        }
        QCOMPARE(ids, (QStringList{QStringLiteral("environment"), QStringLiteral("app")}));
        QCOMPARE(active, QStringList{QStringLiteral("environment")});

        // Saving while the environment wins says the saved key isn't used.
        check(keys, QLatin1String(goodKey));
        waitForOutcome(keys);
        QVERIFY(keys.save());
        QVERIFY2(settings.statusMessage().contains(QStringLiteral("isn't in use")), qPrintable(settings.statusMessage()));

        // Without the variable the vault's key is used, never the .env's.
        qunsetenv("OPENAI_API_KEY");
        settings.reload();
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("app"));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));

        QVERIFY(settings.removeOpenAIKey());
        QCOMPARE(settings.openAIKeySource(), QString());
        QVERIFY(AIProvider::openAIConfig(m_databasePath).apiKey.isEmpty());
        verifyNoSecrets(settings, keys);
    }

    void checkingTheActiveKeyRecordsWhen()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        keys.testActiveKey(confirmed());
        QCOMPARE(keys.state(), QString());
        QCOMPARE(settings.connectionState(), QStringLiteral("none"));
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        // A key that exists is not a key that works.
        QCOMPARE(settings.connectionState(), QStringLiteral("configured"));
        QVERIFY(settings.lastCheckedAt().isEmpty());
        keys.testActiveKey(confirmed());
        QCOMPARE(settings.connectionState(), QStringLiteral("checking"));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("accepted"));
        QCOMPARE(settings.connectionState(), QStringLiteral("connected"));
        QVERIFY(!settings.lastCheckedAt().isEmpty());
        QVERIFY(!keys.candidateReady());
    }
    // ---- Audit of PR 178 ------------------------------------------------

    // P1: the confirmation is for one exact URL. If OPENAI_BASE_URL moves
    // after the person was asked, confirming sends nothing and asks again.
    void aDestinationChangeBeforeConfirmAsksAgain()
    {
        useFreshProfile();
        FakeModels elsewhere;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        keys.testCandidateKey(QLatin1String(goodKey));
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QCOMPARE(keys.pendingDestination(), confirmed());

        qputenv("OPENAI_BASE_URL", elsewhere.baseUrl().toUtf8());
        keys.confirmDestination();
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QCOMPARE(keys.pendingDestination(), QUrl(elsewhere.baseUrl()).toString());
        QVERIFY2(keys.message().contains(QStringLiteral("changed")), qPrintable(keys.message()));
        // An old confirmation passed in directly doesn't count either.
        keys.testCandidateKey(QLatin1String(goodKey), confirmed());
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QTest::qWait(100);
        QVERIFY(m_server->keysSeen.isEmpty());
        QVERIFY(elsewhere.keysSeen.isEmpty());
    }

    // P1: an answer from one URL doesn't let the key be saved for another.
    void aDestinationChangeBeforeSaveVoidsTheCheck()
    {
        useFreshProfile();
        FakeModels elsewhere;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        waitForOutcome(keys);
        QVERIFY(keys.candidateReady());

        qputenv("OPENAI_BASE_URL", elsewhere.baseUrl().toUtf8());
        QVERIFY(!keys.save());
        QCOMPARE(keys.state(), QStringLiteral("destination-changed"));
        QVERIFY(!keys.candidateReady());
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(SecretStore::readProviderKey(m_databasePath, AIProvider::openAIKeyAccount).isEmpty());

        // Retrying goes to the new URL only after it is confirmed.
        keys.retry();
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QTest::qWait(100);
        QVERIFY(elsewhere.keysSeen.isEmpty());
        verifyNoSecrets(settings, keys);
    }

    void aRetryAfterTheDestinationChangesAsksAgain()
    {
        useFreshProfile();
        FakeModels elsewhere;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(badKey));
        waitForOutcome(keys);
        QCOMPARE(keys.state(), QStringLiteral("invalid-key"));

        // Same URL: a retry needs no second confirmation.
        m_server->keysSeen.clear();
        keys.retry();
        waitForOutcome(keys);
        QCOMPARE(m_server->keysSeen, QList<QByteArray>{badKey});

        qputenv("OPENAI_BASE_URL", elsewhere.baseUrl().toUtf8());
        keys.retry();
        QCOMPARE(keys.state(), QStringLiteral("confirm-destination"));
        QTest::qWait(100);
        QVERIFY(elsewhere.keysSeen.isEmpty());
    }

    // P1: listing models sends the key too, so it obeys the same rules.
    void modelDiscoveryOnlyGoesToConfirmedDestinations()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        // Saved without a check: the custom URL was never confirmed.
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        settings.refreshModels(AIProvider::openAIProvider);
        QTest::qWait(200);
        QVERIFY(m_server->keysSeen.isEmpty());
        QVERIFY2(settings.errorMessage().contains(QStringLiteral("127.0.0.1")), qPrintable(settings.errorMessage()));

        // Checked and confirmed: discovery after saving may follow.
        check(keys, QLatin1String(otherGoodKey));
        waitForOutcome(keys);
        QVERIFY(keys.save());
        QTRY_VERIFY(!settings.busy());
        QCOMPARE(m_server->keysSeen, (QList<QByteArray>{otherGoodKey, otherGoodKey}));

        // Whoever asks, a key never goes over plain http to another computer.
        QNetworkAccessManager network;
        AIProvider::OpenAIConfig config;
        config.baseUrl = QUrl(QStringLiteral("http://203.0.113.9/v1"));
        config.apiKey = QLatin1String(goodKey);
        OpenAIModelList list(&network, config);
        QSignalSpy failed(&list, &OpenAIModelList::failed);
        list.start();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("https")));
    }

    // Providers add and retire models, so the lists stay current: quietly
    // when a surface opens or a timer fires, never over a load the person
    // asked for, and never offering a retired model.
    void modelListsStayCurrent()
    {
        useFreshProfile();
        m_server->okBody = R"({"object":"list","data":[)"
                           R"({"id":"gpt-5-mini","created":1,"owned_by":"openai"},)"
                           R"({"id":"gpt-6.1-terra","created":2,"owned_by":"openai"},)"
                           R"({"id":"gpt-6-luna","created":3,"owned_by":"openai"}]})";
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        waitForOutcome(keys);
        QVERIFY(keys.save());
        QTRY_VERIFY(!settings.busy());
        const qsizetype afterSave = m_server->keysSeen.size();

        QStringList ids;
        for (const QVariant &model : settings.models(AIProvider::openAIProvider)) {
            ids.append(model.toMap().value(QStringLiteral("modelId")).toString());
        }
        QVERIFY2(!ids.contains(QStringLiteral("gpt-5-mini")), qPrintable(ids.join(u',')));
        QVERIFY2(ids.contains(QStringLiteral("gpt-6.1-terra")) && ids.contains(QStringLiteral("gpt-6-luna")), qPrintable(ids.join(u',')));
        const auto terra = ModelCatalogCache::definition(ModelCatalogCache::cachePathForDatabase(m_databasePath),
                                                         AIProvider::openAIProvider, QStringLiteral("gpt-6.1-terra"));
        QVERIFY(terra);
        QCOMPARE(terra->value(QStringLiteral("status")).toString(), QStringLiteral("verified"));
        // An agent saved with the retired model still loads.
        QVERIFY(ModelCatalogCache::definition(QString(), AIProvider::openAIProvider, QStringLiteral("gpt-5-mini")));

        // Just answered: nothing is asked again.
        const QString status = settings.statusMessage();
        settings.refreshModelsIfStale(AIProvider::openAIProvider, 300);
        QVERIFY(!settings.busy());
        QCOMPARE(m_server->keysSeen.size(), afterSave);

        // Stale: asked again, without touching what Settings shows.
        m_server->okBody = R"({"object":"list","data":[{"id":"gpt-6.2-sol","created":4,"owned_by":"openai"}]})";
        settings.refreshModelsIfStale(AIProvider::openAIProvider, 0);
        QTRY_VERIFY(!settings.busy());
        QCOMPARE(m_server->keysSeen.size(), afterSave + 1);
        QCOMPARE(settings.statusMessage(), status);
        QVERIFY(settings.errorMessage().isEmpty());
        ids.clear();
        for (const QVariant &model : settings.models(AIProvider::openAIProvider)) {
            ids.append(model.toMap().value(QStringLiteral("modelId")).toString());
        }
        QVERIFY2(ids.contains(QStringLiteral("gpt-6.2-sol")), qPrintable(ids.join(u',')));

        // A quiet refresh never interrupts a load the person asked for.
        m_server->delayMs = 300;
        settings.refreshModels(AIProvider::openAIProvider);
        QVERIFY(settings.busy());
        settings.refreshModelsIfStale(AIProvider::openAIProvider, 0);
        QTRY_VERIFY(!settings.busy());
        QCOMPARE(m_server->keysSeen.size(), afterSave + 2);
        QVERIFY2(settings.statusMessage().endsWith(QStringLiteral("models available.")), qPrintable(settings.statusMessage()));
        m_server->delayMs = 0;

        // At startup the lists are fetched at once, then on a timer.
        settings.startAutomaticRefresh(1500);
        QTRY_COMPARE(m_server->keysSeen.size(), afterSave + 3);
        QTRY_VERIFY(!settings.busy());
        QTRY_COMPARE_WITH_TIMEOUT(m_server->keysSeen.size(), afterSave + 4, 4000);
    }

    void retiredModelsNameTheirReplacement()
    {
        AISettings settings;
        const QVariantMap mini = settings.modelRetirement(QStringLiteral("openai"), QStringLiteral("gpt-5-mini-2025-08-07"));
        QVERIFY(mini.value(QStringLiteral("retired")).toBool());
        QCOMPARE(mini.value(QStringLiteral("replacement")).toString(), QStringLiteral("gpt-6.1-terra"));
        QCOMPARE(mini.value(QStringLiteral("notice")).toString(),
                 QStringLiteral("OpenAI retired gpt-5-mini on 11 December 2026. This agent can't run until you pick another model."));
        QCOMPARE(settings.modelRetirement(QStringLiteral("openai"), QStringLiteral("gpt-5")).value(QStringLiteral("replacement")).toString(),
                 QStringLiteral("gpt-6.2-sol"));
        QCOMPARE(settings.modelRetirement(QStringLiteral("openai"), QStringLiteral("gpt-5-nano")).value(QStringLiteral("replacement")).toString(),
                 QStringLiteral("gpt-6-luna"));
        QVERIFY(settings.modelRetirement(QStringLiteral("openai"), QStringLiteral("gpt-6.1-terra")).isEmpty());
        QVERIFY(settings.modelRetirement(QStringLiteral("openai"), QStringLiteral("gpt-5.1")).isEmpty());
        QVERIFY(settings.modelRetirement(QStringLiteral("local"), QStringLiteral("gpt-5-mini")).isEmpty());
    }

    // P1: a provider that quotes the key back never gets it on screen, in a
    // log or in the model cache.
    void providerErrorsAreRedacted()
    {
        const QByteArray quoting = R"({"error":{"message":"Incorrect API key provided: sk-proj-AbCdEf0123456789xyz. Bearer sk-live-zz9988776655 api_key=hunter2secretvalue"}})";
        const QString message = AIProvider::errorMessageFor(401, quoting);
        QVERIFY2(!message.contains(QStringLiteral("AbCdEf0123456789")), qPrintable(message));
        QVERIFY2(!message.contains(QStringLiteral("zz9988776655")), qPrintable(message));
        QVERIFY2(!message.contains(QStringLiteral("hunter2secretvalue")), qPrintable(message));
        QVERIFY(message.startsWith(QStringLiteral("401 Incorrect API key provided")));
        QCOMPARE(SecretRedaction::redact(QStringLiteral("key is abc12345xyz"), {QStringLiteral("abc12345xyz")}), QStringLiteral("key is [redacted]"));
        QVERIFY(SecretRedaction::redact(QString(1000, QLatin1Char('a'))).size() <= 400);
        // Ordinary text and model names survive.
        QCOMPARE(SecretRedaction::redact(QStringLiteral("The model gpt-5-mini-2025-08-07 does not exist")),
                 QStringLiteral("The model gpt-5-mini-2025-08-07 does not exist"));

        // Discovery right after saving: the provider echoes the key back.
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        check(keys, QLatin1String(goodKey));
        waitForOutcome(keys);
        m_server->statuses.insert(goodKey, 401);
        m_server->errorBody = QByteArray("{\"error\":{\"message\":\"Incorrect API key provided: ") + goodKey + "\"}}";
        QVERIFY(keys.save());
        QTRY_VERIFY(!settings.busy());
        QVERIFY(!settings.errorMessage().isEmpty());
        verifyNoSecrets(settings, keys);
        QFile cache(ModelCatalogCache::cachePathForDatabase(m_databasePath));
        QVERIFY(cache.open(QIODevice::ReadOnly));
        const QByteArray cached = cache.readAll();
        QVERIFY(cached.contains("Incorrect API key"));
        QVERIFY2(!cached.contains(goodKey), cached.constData());
    }

    // P2: each surface has its own check, and nothing outlives its owner.
    void checksAreIsolatedBetweenSurfaces()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QObject settingsPanel;
        auto *agentPanel = new QObject;
        AIKeyCheck *inSettings = settings.createKeyCheck(&settingsPanel);
        AIKeyCheck *inAgentEditor = settings.createKeyCheck(agentPanel);
        QCOMPARE(inSettings->parent(), &settingsPanel);

        check(*inSettings, QLatin1String(goodKey));
        waitForOutcome(*inSettings);
        QVERIFY(inSettings->candidateReady());
        QCOMPARE(inAgentEditor->state(), QString());
        QVERIFY(!inAgentEditor->candidateReady());
        QVERIFY(!inAgentEditor->save());
        QVERIFY(!settings.openAIKeyConfigured());

        // Cancelling one leaves the other alone.
        inAgentEditor->cancel();
        QVERIFY(inSettings->candidateReady());

        // A panel that goes away takes its check in flight with it.
        m_server->delayMs = 300;
        QPointer<AIKeyCheck> guard(inAgentEditor);
        check(*inAgentEditor, QLatin1String(otherGoodKey));
        QCOMPARE(inAgentEditor->state(), QStringLiteral("checking"));
        delete agentPanel;
        QVERIFY(guard.isNull());
        QTest::qWait(500);
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(inSettings->candidateReady());
    }

    // P2: "connected" means a check passed for this exact key, source and
    // URL; anything else is said as it is, and goes stale when they change.
    void connectionStatusFollowsChecksAndGoesStale()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QCOMPARE(settings.connectionState(), QStringLiteral("none"));
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        QCOMPARE(settings.connectionState(), QStringLiteral("configured"));
        keys.testActiveKey(confirmed());
        waitForOutcome(keys);
        QCOMPARE(settings.connectionState(), QStringLiteral("connected"));

        // The environment now supplies a different key: stale.
        qputenv("OPENAI_API_KEY", otherGoodKey);
        settings.reload();
        QCOMPARE(settings.connectionState(), QStringLiteral("configured"));
        QVERIFY(settings.lastCheckedAt().isEmpty());
        qunsetenv("OPENAI_API_KEY");
        settings.reload();

        // So does a different destination, even with the same key.
        keys.testActiveKey(confirmed());
        waitForOutcome(keys);
        QCOMPARE(settings.connectionState(), QStringLiteral("connected"));
        FakeModels elsewhere;
        qputenv("OPENAI_BASE_URL", elsewhere.baseUrl().toUtf8());
        settings.reload();
        QCOMPARE(settings.connectionState(), QStringLiteral("configured"));
        qputenv("OPENAI_BASE_URL", m_server->baseUrl().toUtf8());
        settings.reload();

        const QList<QPair<int, QString>> outcomes{{401, QStringLiteral("invalid")}, {403, QStringLiteral("restricted")},
                                                  {429, QStringLiteral("restricted")}, {503, QStringLiteral("unreachable")}};
        for (const auto &[status, state] : outcomes) {
            m_server->statuses.insert(goodKey, status);
            keys.testActiveKey(confirmed());
            QCOMPARE(settings.connectionState(), QStringLiteral("checking"));
            waitForOutcome(keys);
            QCOMPARE(settings.connectionState(), state);
            QVERIFY(settings.lastCheckedAt().isEmpty());
        }

        // A check abandoned halfway (the panel closed) doesn't leave
        // "checking" behind.
        m_server->delayMs = 300;
        keys.testActiveKey(confirmed());
        QCOMPARE(settings.connectionState(), QStringLiteral("checking"));
        keys.cancel();
        QCOMPARE(settings.connectionState(), QStringLiteral("unreachable"));
        verifyNoSecrets(settings, keys);
    }

    // P2: the saved key can go even while the environment wins, and the
    // result says what is in use afterwards.
    void aSavedKeyCanBeRemovedWhileTheEnvironmentOverridesIt()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        AIKeyCheck keys(&settings);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        qputenv("OPENAI_API_KEY", otherGoodKey);
        settings.reload();
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("environment"));
        QVERIFY(settings.savedKeyPresent());

        QVERIFY(settings.removeOpenAIKey());
        QVERIFY(!settings.savedKeyPresent());
        QVERIFY(SecretStore::readProviderKey(m_databasePath, AIProvider::openAIKeyAccount).isEmpty());
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("environment"));
        QVERIFY2(settings.statusMessage().contains(QStringLiteral("OPENAI_API_KEY from the environment")), qPrintable(settings.statusMessage()));
        QVERIFY(settings.errorMessage().isEmpty());

        // With nothing left, it says so.
        qunsetenv("OPENAI_API_KEY");
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        QVERIFY(settings.removeOpenAIKey());
        QVERIFY(!settings.openAIKeyConfigured());
        QCOMPARE(settings.connectionState(), QStringLiteral("none"));
        QVERIFY2(settings.statusMessage().contains(QStringLiteral("no OpenAI key")), qPrintable(settings.statusMessage()));
        verifyNoSecrets(settings, keys);
    }
};

QTEST_GUILESS_MAIN(CoreAICredentialCheckTest)
#include "core_ai_credential_check_test.moc"
