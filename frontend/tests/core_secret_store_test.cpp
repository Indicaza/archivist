// Protected key storage and the move from older plain-text copies
// (onboarding milestone 2). The OS store is replaced by a fake, and
// QSettings lives in a disposable profile, so no test reads or changes the
// person's own Keychain, Credential Manager or keyring. Fake keys only.

#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_key_check.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace
{
constexpr auto fakeKey = "sk-archivist-fake-store";
constexpr auto legacyKey = "sk-archivist-fake-legacy";

struct FakeStoreState
{
    bool available = true;
    bool failWrites = false;
    // Returns this instead of what was written (a store that loses data).
    QString corruptReads;
    QHash<QString, QString> items;
    int writes = 0;
};

class FakeStore final : public SecretStore::Backend
{
public:
    explicit FakeStore(std::shared_ptr<FakeStoreState> state) : m_state(std::move(state)) {}
    bool available() override { return m_state->available; }
    QString name() override { return QStringLiteral("fake keyring"); }
    QString read(const QString &account, bool *ok) override
    {
        if (ok) {
            *ok = m_state->available;
        }
        if (!m_state->corruptReads.isEmpty() && m_state->items.contains(account)) {
            return m_state->corruptReads;
        }
        return m_state->items.value(account);
    }
    bool write(const QString &account, const QString &secret, QString *error) override
    {
        ++m_state->writes;
        if (m_state->failWrites) {
            if (error) {
                *error = QStringLiteral("The fake keyring is locked.");
            }
            return false;
        }
        m_state->items.insert(account, secret);
        return true;
    }
    bool remove(const QString &account) override
    {
        m_state->items.remove(account);
        return true;
    }

private:
    std::shared_ptr<FakeStoreState> m_state;
};

// GET /v1/models: 200 for the fake key.
class FakeModels final : public QObject
{
public:
    QTcpServer server;
    FakeModels()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, socket, [socket]() {
                    const QByteArray request = socket->readAll();
                    const bool ok = request.contains(QByteArray("Bearer ") + fakeKey);
                    const QByteArray body = ok ? QByteArray(R"({"data":[{"id":"gpt-5-mini"}]})") : QByteArray(R"({"error":{}})");
                    socket->write("HTTP/1.1 " + QByteArray(ok ? "200" : "401") + " X\r\nContent-Type: application/json\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        server.listen(QHostAddress::LocalHost);
    }
    QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()); }
};
} // namespace

class CoreSecretStoreTest final : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_profile;
    std::shared_ptr<FakeStoreState> m_store;
    QString m_databasePath;

    void useFreshProfile()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_profile->path()));
        QVERIFY(AppProfile::isolateSettings());
        QDir(m_profile->path()).mkpath(QStringLiteral("data"));
        m_databasePath = QDir(m_profile->path()).filePath(QStringLiteral("data/archivist.db"));
        m_store = std::make_shared<FakeStoreState>();
        SecretStore::setBackendForTesting(std::make_unique<FakeStore>(m_store));
    }

    static QByteArray settingsBytes()
    {
        QSettings().sync();
        QFile file(QSettings().fileName());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    // What an older build left behind: the key in plain settings.
    static void writeLegacyCopy(const QString &account, const QString &secret)
    {
        QSettings settings;
        settings.setValue(QStringLiteral("secrets/") + account, secret);
        settings.sync();
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-secret-store-test"));
        qunsetenv("OPENAI_API_KEY");
    }

    void cleanup()
    {
        SecretStore::remove(AIProvider::openAIKeyAccount);
        SecretStore::setBackendForTesting(nullptr);
    }

    void cleanupTestCase()
    {
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("OPENAI_BASE_URL");
    }

    void writesGoToProtectedStorageOnly()
    {
        useFreshProfile();
        QString error;
        QVERIFY2(SecretStore::write(QStringLiteral("a"), QLatin1String(fakeKey), &error), qPrintable(error));
        QCOMPARE(m_store->items.value(QStringLiteral("a")), QLatin1String(fakeKey));
        QVERIFY(!settingsBytes().contains(fakeKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(fakeKey));
        QCOMPARE(SecretStore::locationName(), QStringLiteral("fake keyring"));
    }

    // An older plain copy moves into protected storage, and the plain copy
    // goes only after the new one reads back.
    void aLegacyCopyMovesAfterVerifying()
    {
        useFreshProfile();
        writeLegacyCopy(QStringLiteral("a"), QLatin1String(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(legacyKey));
        QCOMPARE(m_store->items.value(QStringLiteral("a")), QLatin1String(legacyKey));
        QVERIFY(!settingsBytes().contains(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(legacyKey));
    }

    void aFailedMoveKeepsTheLegacyCopy()
    {
        useFreshProfile();
        m_store->failWrites = true;
        writeLegacyCopy(QStringLiteral("a"), QLatin1String(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(legacyKey));
        QVERIFY(settingsBytes().contains(legacyKey));
    }

    void anUnverifiedMoveKeepsTheLegacyCopy()
    {
        useFreshProfile();
        m_store->corruptReads = QStringLiteral("something else");
        writeLegacyCopy(QStringLiteral("a"), QLatin1String(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(legacyKey));
        QVERIFY(settingsBytes().contains(legacyKey));
    }

    // No keyring: nothing is written in plain text, older copies still work.
    void noKeyringMeansNoPlainTextFallback()
    {
        useFreshProfile();
        m_store->available = false;
        QVERIFY(!SecretStore::persistentAvailable());
        QString error;
        QVERIFY(!SecretStore::write(QStringLiteral("a"), QLatin1String(fakeKey), &error));
        QVERIFY2(error.contains(QStringLiteral("keyring")), qPrintable(error));
        QVERIFY(!error.contains(QLatin1String(fakeKey)));
        QVERIFY(!settingsBytes().contains(fakeKey));
        QCOMPARE(m_store->writes, 0);

        writeLegacyCopy(QStringLiteral("b"), QLatin1String(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("b")), QLatin1String(legacyKey));
        QCOMPARE(m_store->writes, 0);
    }

    void aSessionSecretIsNeverWritten()
    {
        useFreshProfile();
        SecretStore::setSessionSecret(QStringLiteral("a"), QLatin1String(fakeKey));
        QVERIFY(SecretStore::hasSessionSecret(QStringLiteral("a")));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(fakeKey));
        QVERIFY(m_store->items.isEmpty());
        QVERIFY(!settingsBytes().contains(fakeKey));
        SecretStore::remove(QStringLiteral("a"));
        QVERIFY(!SecretStore::hasSessionSecret(QStringLiteral("a")));
        QVERIFY(SecretStore::read(QStringLiteral("a")).isEmpty());
    }

    void savingRemovesTheLegacyCopy()
    {
        useFreshProfile();
        m_store->failWrites = true;
        writeLegacyCopy(QStringLiteral("a"), QLatin1String(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(legacyKey));
        m_store->failWrites = false;
        QVERIFY(SecretStore::write(QStringLiteral("a"), QLatin1String(fakeKey)));
        QVERIFY(!settingsBytes().contains(legacyKey));
        QCOMPARE(SecretStore::read(QStringLiteral("a")), QLatin1String(fakeKey));
    }

    // When the key vault can't be written (here: no database yet), the
    // checked key can be used for the session, never saved in plain text.
    // Whether an OS keyring runs doesn't matter to API keys.
    void settingsOfferSessionOnlyUse()
    {
        useFreshProfile();
        m_store->available = false;
        FakeModels server;
        qputenv("OPENAI_BASE_URL", server.baseUrl().toUtf8());
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.persistentStorageAvailable());

        AIKeyCheck keys(&settings);
        keys.testCandidateKey(QLatin1String(fakeKey), QUrl(server.baseUrl()).toString());
        QTRY_COMPARE(keys.state(), QStringLiteral("accepted"));
        QVERIFY(!keys.save());
        QCOMPARE(keys.state(), QStringLiteral("storage-failed"));
        QVERIFY(keys.candidateReady());

        QVERIFY(keys.useForSession());
        QCOMPARE(settings.connectionState(), QStringLiteral("connected"));
        QVERIFY(settings.sessionOnlyKey());
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("app"));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(fakeKey));
        QCOMPARE(settings.openAIKeySources().last().toMap().value(QStringLiteral("label")).toString(), QStringLiteral("This session only"));
        QVERIFY(!settingsBytes().contains(fakeKey));
        QVERIFY(m_store->items.isEmpty());
        QTRY_VERIFY(!settings.busy());
    }
};

QTEST_GUILESS_MAIN(CoreSecretStoreTest)
#include "core_secret_store_test.moc"
