// Checking an OpenAI key before it is kept (onboarding milestone 2). Every
// case runs in a disposable profile with fake keys against a local stand-in
// for GET /v1/models, so nothing reaches a real provider, Keychain or
// settings file.

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Domains/AI/credential_check.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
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
        m_server = std::make_unique<FakeModels>();
        qputenv("OPENAI_BASE_URL", m_server->baseUrl().toUtf8());
    }

    void writeEnvFile(const QByteArray &contents)
    {
        QFile env(QDir(m_profile->path()).filePath(QStringLiteral(".env")));
        QVERIFY(env.open(QIODevice::WriteOnly));
        env.write(contents);
    }

    // The stand-in is a custom destination, so each check confirms it.
    static void check(AISettings &settings, const QString &key)
    {
        settings.testCandidateKey(key, true);
    }

    static void waitForOutcome(const AISettings &settings, int timeoutMs = 3000)
    {
        QTRY_VERIFY_WITH_TIMEOUT(settings.checkState() != QStringLiteral("checking"), timeoutMs);
    }

    static void verifyNoSecrets(const AISettings &settings)
    {
        for (const QString &text : {settings.checkMessage(), settings.statusMessage(), settings.errorMessage()}) {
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
        check(settings, QLatin1String(goodKey));
        QCOMPARE(settings.checkState(), QStringLiteral("checking"));
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), QStringLiteral("accepted"));
        QVERIFY(settings.candidateReady());
        // Accepted is not saved.
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(SecretStore::read(AIProvider::openAIKeyAccount).isEmpty());

        QVERIFY(settings.saveCandidateKey());
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("app"));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));
        QVERIFY(!settings.candidateReady());
        QVERIFY(!settings.lastCheckedAt().isEmpty());
        verifyNoSecrets(settings);
    }

    // A wrong key while a valid one is in use changes nothing.
    void aBadReplacementKeepsTheWorkingKey()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));

        check(settings, QLatin1String(badKey));
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), QStringLiteral("invalid-key"));
        QVERIFY(!settings.candidateReady());
        QVERIFY(!settings.saveCandidateKey());
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(goodKey));
        verifyNoSecrets(settings);
    }

    // The candidate is tested on its own, even when the old key works.
    void theCandidateIsWhatGetsChecked()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        // Saving refreshes the model list with the saved key; wait it out.
        QTRY_VERIFY(!settings.busy());
        m_server->keysSeen.clear();
        check(settings, QLatin1String(otherGoodKey));
        waitForOutcome(settings);
        QCOMPARE(m_server->keysSeen, QList<QByteArray>{otherGoodKey});
        QVERIFY(settings.saveCandidateKey());
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(otherGoodKey));
    }

    // Typing a second key before the first answer: only the second counts.
    void rapidReplacementDropsTheStaleAnswer()
    {
        useFreshProfile();
        m_server->delayMs = 300;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        check(settings, QLatin1String(goodKey));
        check(settings, QLatin1String(badKey));
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), QStringLiteral("invalid-key"));
        // Give the first (good) answer time to arrive; it must not land.
        QTest::qWait(500);
        QCOMPARE(settings.checkState(), QStringLiteral("invalid-key"));
        QVERIFY(!settings.candidateReady());
        QVERIFY(!settings.saveCandidateKey());
        QVERIFY(!settings.openAIKeyConfigured());
    }

    void aLateAnswerAfterCancelIsIgnored()
    {
        useFreshProfile();
        m_server->delayMs = 200;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        check(settings, QLatin1String(goodKey));
        settings.cancelCheck();
        QCOMPARE(settings.checkState(), QString());
        QTest::qWait(500);
        QCOMPARE(settings.checkState(), QString());
        QVERIFY(!settings.candidateReady());
        QVERIFY(!settings.saveCandidateKey());
        QVERIFY(!settings.openAIKeyConfigured());
    }

    void noAnswerTimesOut()
    {
        useFreshProfile();
        m_server->silent = true;
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        QElapsedTimer timer;
        timer.start();
        check(settings, QLatin1String(otherGoodKey));
        waitForOutcome(settings, CredentialCheck::timeoutMs + 3000);
        QCOMPARE(settings.checkState(), QStringLiteral("offline"));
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
        check(settings, QLatin1String(badKey));
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), state);
        QVERIFY(!settings.candidateReady());
        QVERIFY(!settings.checkMessage().isEmpty());
        verifyNoSecrets(settings);
    }

    // OPENAI_BASE_URL elsewhere than api.openai.com: ask before sending.
    void aCustomDestinationIsConfirmedFirst()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.openAIHostIsCustom());
        settings.testCandidateKey(QLatin1String(goodKey));
        QCOMPARE(settings.checkState(), QStringLiteral("confirm-destination"));
        QVERIFY(settings.checkMessage().contains(QStringLiteral("127.0.0.1")));
        QTest::qWait(100);
        QVERIFY(m_server->keysSeen.isEmpty());

        settings.testCandidateKey(QLatin1String(goodKey), true);
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), QStringLiteral("accepted"));
    }

    void plainHttpToAnotherComputerIsRefused()
    {
        useFreshProfile();
        qputenv("OPENAI_BASE_URL", "http://203.0.113.9/v1");
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        settings.testCandidateKey(QLatin1String(goodKey), true);
        QCOMPARE(settings.checkState(), QStringLiteral("unavailable"));
        QVERIFY(!settings.candidateReady());
        verifyNoSecrets(settings);
    }

    void aStorageFailureKeepsTheCandidateAndSavesNothing()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        check(settings, QLatin1String(goodKey));
        waitForOutcome(settings);
        QVERIFY(settings.candidateReady());
        // A folder where the settings file should be: no write succeeds.
        QVERIFY(QDir().mkpath(QSettings().fileName()));
        QVERIFY(!settings.saveCandidateKey());
        QCOMPARE(settings.checkState(), QStringLiteral("storage-failed"));
        QVERIFY(settings.candidateReady());
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(AIProvider::openAIConfig(m_databasePath).apiKey.isEmpty());
        verifyNoSecrets(settings);
    }

    // A developer's environment and .env win over app storage, and the
    // settings say which one is in use without showing any key.
    void sourcesAreListedInPrecedenceOrder()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        writeEnvFile(QByteArray("OPENAI_API_KEY=") + otherGoodKey + "\n");
        qputenv("OPENAI_API_KEY", badKey);
        settings.reload();

        const QVariantList sources = settings.openAIKeySources();
        QCOMPARE(sources.size(), 3);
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
        QCOMPARE(ids, (QStringList{QStringLiteral("environment"), QStringLiteral("env-file"), QStringLiteral("app")}));
        QCOMPARE(active, QStringList{QStringLiteral("environment")});

        // Saving while the environment wins says the saved key isn't used.
        check(settings, QLatin1String(goodKey));
        waitForOutcome(settings);
        QVERIFY(settings.saveCandidateKey());
        QVERIFY2(settings.statusMessage().contains(QStringLiteral("isn't in use")), qPrintable(settings.statusMessage()));

        qunsetenv("OPENAI_API_KEY");
        settings.reload();
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("env-file"));

        // Removing the saved key names the .env that takes over, by its path.
        settings.removeOpenAIKey();
        QVERIFY2(settings.errorMessage().contains(settings.envFilePath()), qPrintable(settings.errorMessage()));
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("env-file"));
        verifyNoSecrets(settings);
    }

    void checkingTheActiveKeyRecordsWhen()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        settings.testActiveKey(true);
        QCOMPARE(settings.checkState(), QString());
        QVERIFY(settings.saveOpenAIKey(QLatin1String(goodKey)));
        settings.testActiveKey(true);
        waitForOutcome(settings);
        QCOMPARE(settings.checkState(), QStringLiteral("accepted"));
        QVERIFY(!settings.lastCheckedAt().isEmpty());
        QVERIFY(!settings.candidateReady());
    }
};

QTEST_GUILESS_MAIN(CoreAICredentialCheckTest)
#include "core_ai_credential_check_test.moc"
