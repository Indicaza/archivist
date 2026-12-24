// The encrypted credential vault for provider API keys (CREDENTIAL_VAULT.md).
// Every case runs in a disposable profile with temporary databases, and the
// OS credential store is replaced by a fake that counts every call, so no
// test reads or changes the person's own Keychain, Credential Manager or
// keyring. Fake keys only.

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/credential_vault.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace
{
constexpr auto fakeKey = "sk-archivist-fake-vault-0123456789";
constexpr auto otherKey = "sk-archivist-fake-vault-replacement";
const QString account = QStringLiteral("openai-api-key");

QStringList capturedMessages;

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message)
{
    capturedMessages.append(message);
}

// Stands in for the Keychain, Credential Manager and the Secret Service.
// Provider keys must never reach it.
struct OsStoreCalls
{
    int count = 0;
};

class CountingOsStore final : public SecretStore::Backend
{
public:
    explicit CountingOsStore(std::shared_ptr<OsStoreCalls> calls) : m_calls(std::move(calls)) {}
    bool available() override { ++m_calls->count; return true; }
    QString name() override { ++m_calls->count; return QStringLiteral("fake OS store"); }
    QString read(const QString &, bool *ok) override
    {
        ++m_calls->count;
        if (ok) {
            *ok = true;
        }
        return {};
    }
    bool write(const QString &, const QString &, QString *) override { ++m_calls->count; return true; }
    bool remove(const QString &) override { ++m_calls->count; return true; }

private:
    std::shared_ptr<OsStoreCalls> m_calls;
};

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Every byte SQLite keeps for this database: the file, its WAL and SHM.
QByteArray databaseBytes(const QString &databasePath)
{
    return fileBytes(databasePath) + fileBytes(databasePath + QStringLiteral("-wal")) + fileBytes(databasePath + QStringLiteral("-shm"));
}
} // namespace

class CoreCredentialVaultTest final : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_root;
    std::shared_ptr<OsStoreCalls> m_osCalls;

    // A profile folder holding a database upgraded to the latest schema.
    QString makeDatabase(const QString &name)
    {
        const QString folder = QDir(m_root->path()).filePath(name);
        QDir().mkpath(folder);
        const QString path = QDir(folder).filePath(QStringLiteral("archivist.db"));
        CoreDatabase database;
        database.open(path);
        database.runMigrations();
        return path;
    }

    static void execute(const QString &databasePath, const QString &sql, const QVariantList &values = {})
    {
        CoreDatabase database;
        database.open(databasePath);
        auto statement = database.prepare(sql);
        statement.bindAll(values);
        statement.run();
    }

    static int rowCount(const QString &databasePath)
    {
        CoreDatabase database;
        database.open(databasePath);
        return database.prepare(QStringLiteral("SELECT COUNT(*) FROM provider_credentials")).scalar().toInt();
    }

    static QVariantMap row(const QString &databasePath, const QString &name)
    {
        CoreDatabase database;
        database.open(databasePath);
        auto statement = database.prepare(QStringLiteral("SELECT * FROM provider_credentials WHERE account = ?"));
        statement.bind(1, name);
        return statement.one().value_or(QVariantMap());
    }

    static void writeOk(const QString &databasePath, const QString &secret, const QString &name = account)
    {
        QString error;
        QVERIFY2(CredentialVault::write(databasePath, name, secret, &error), qPrintable(error));
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-credential-vault-test"));
        QVERIFY(AppProfile::active());
        qInstallMessageHandler(captureMessage);
        // Nothing listens on port 1: model lists fail at once, offline.
        qputenv("OPENAI_BASE_URL", "http://127.0.0.1:1/v1");
    }

    void init()
    {
        m_root = std::make_unique<QTemporaryDir>();
        QVERIFY(m_root->isValid());
        m_osCalls = std::make_shared<OsStoreCalls>();
        SecretStore::setBackendForTesting(std::make_unique<CountingOsStore>(m_osCalls));
        qunsetenv("OPENAI_API_KEY");
    }

    void cleanup()
    {
        // Provider keys never reached the OS credential store, in any case.
        QCOMPARE(m_osCalls->count, 0);
        SecretStore::setBackendForTesting(nullptr);
        SecretStore::setSessionSecret(account, {});
        m_root.reset();
    }

    void cleanupTestCase()
    {
        qInstallMessageHandler(nullptr);
        for (const QString &message : std::as_const(capturedMessages)) {
            QVERIFY2(!message.contains(QLatin1String(fakeKey)) && !message.contains(QLatin1String(otherKey)), qPrintable(message));
        }
        qunsetenv("OPENAI_BASE_URL");
    }

    void encryptsAndDecrypts()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        QCOMPARE(CredentialVault::read(database, account).status, CredentialVault::Status::NotFound);
        writeOk(database, QLatin1String(fakeKey));

        const CredentialVault::ReadResult stored = CredentialVault::read(database, account);
        QVERIFY2(stored.ok(), qPrintable(stored.error));
        QCOMPARE(stored.secret, QLatin1String(fakeKey));

        const QVariantMap sealed = row(database, account);
        QCOMPARE(sealed.value(QStringLiteral("format")).toInt(), 1);
        QCOMPARE(sealed.value(QStringLiteral("nonce")).toByteArray().size(), 24);
        QCOMPARE(sealed.value(QStringLiteral("tag")).toByteArray().size(), 16);
        QVERIFY(sealed.value(QStringLiteral("ciphertext")).toByteArray() != QByteArray(fakeKey));

        // Non-ASCII survives the round trip.
        writeOk(database, QStringLiteral("clé-ü-✓"), QStringLiteral("other"));
        QCOMPARE(CredentialVault::read(database, QStringLiteral("other")).secret, QStringLiteral("clé-ü-✓"));
    }

    void storesNoPlaintextInSqlite()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        writeOk(database, QLatin1String(fakeKey));
        // Before and after a checkpoint, in the database, its WAL and the
        // key file: the key is nowhere in plain text.
        QVERIFY(!databaseBytes(database).contains(fakeKey));
        execute(database, QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)"));
        QVERIFY(!databaseBytes(database).contains(fakeKey));
        QVERIFY(!fileBytes(CredentialVault::masterKeyPath(database)).contains(fakeKey));

        // The master key lives outside SQLite, beside it.
        const QString keyFile = CredentialVault::masterKeyPath(database);
        QCOMPARE(QFileInfo(keyFile).dir().absolutePath(), QFileInfo(database).dir().absolutePath());
        QCOMPARE(QFileInfo(keyFile).size(), 36);
        QVERIFY(!databaseBytes(database).contains(fileBytes(keyFile).mid(4)));
#ifndef Q_OS_WIN
        const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
        QCOMPARE(QFile::permissions(keyFile) & ~(ownerOnly | QFileDevice::ReadUser | QFileDevice::WriteUser), QFileDevice::Permissions());
#endif
    }

    void usesAFreshNonceForEverySave()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        writeOk(database, QLatin1String(fakeKey));
        const QVariantMap first = row(database, account);
        writeOk(database, QLatin1String(fakeKey));
        const QVariantMap second = row(database, account);
        QVERIFY(first.value(QStringLiteral("nonce")) != second.value(QStringLiteral("nonce")));
        QVERIFY(first.value(QStringLiteral("ciphertext")) != second.value(QStringLiteral("ciphertext")));
    }

    void persistsAcrossRestarts()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        {
            AISettings settings;
            settings.setDatabasePath(database);
            QVERIFY(settings.saveOpenAIKey(QLatin1String(fakeKey)));
            QTRY_VERIFY_WITH_TIMEOUT(!settings.busy(), 30000);
        }
        // A new run (and a rebuilt app: nothing depends on the binary) opens
        // the same database and key file and finds the key, with no prompt.
        AISettings reopened;
        reopened.setDatabasePath(database);
        QVERIFY(reopened.openAIKeyConfigured());
        QCOMPARE(reopened.openAIKeySource(), QStringLiteral("app"));
        QCOMPARE(reopened.keyLocation(), QStringLiteral("encrypted key vault"));
        QCOMPARE(AIProvider::openAIConfig(database).apiKey, QLatin1String(fakeKey));
        QVERIFY(reopened.errorMessage().isEmpty());
    }

    void isolatesProfiles()
    {
        const QString first = makeDatabase(QStringLiteral("first"));
        const QString second = makeDatabase(QStringLiteral("second"));
        writeOk(first, QLatin1String(fakeKey));
        QCOMPARE(CredentialVault::read(second, account).status, CredentialVault::Status::NotFound);
        QVERIFY(AIProvider::openAIConfig(second).apiKey.isEmpty());

        writeOk(second, QLatin1String(otherKey));
        QCOMPARE(CredentialVault::read(first, account).secret, QLatin1String(fakeKey));
        QCOMPARE(CredentialVault::read(second, account).secret, QLatin1String(otherKey));
        QVERIFY(fileBytes(CredentialVault::masterKeyPath(first)) != fileBytes(CredentialVault::masterKeyPath(second)));

        // A sealed row copied into another profile can't be opened there.
        const QVariantMap sealed = row(first, account);
        execute(second, QStringLiteral("UPDATE provider_credentials SET key_id = ?, nonce = ?, ciphertext = ?, tag = ? WHERE account = ?"),
                {sealed.value(QStringLiteral("key_id")), sealed.value(QStringLiteral("nonce")), sealed.value(QStringLiteral("ciphertext")),
                 sealed.value(QStringLiteral("tag")), account});
        QCOMPARE(CredentialVault::read(second, account).status, CredentialVault::Status::WrongMasterKey);
    }

    void replacesAndRemoves()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        AISettings settings;
        settings.setDatabasePath(database);
        QVERIFY(settings.saveOpenAIKey(QLatin1String(fakeKey)));
        QVERIFY(settings.saveOpenAIKey(QLatin1String(otherKey)));
        QTRY_VERIFY_WITH_TIMEOUT(!settings.busy(), 30000);
        QCOMPARE(rowCount(database), 1);
        QCOMPARE(AIProvider::openAIConfig(database).apiKey, QLatin1String(otherKey));

        QVERIFY(settings.removeOpenAIKey());
        QCOMPARE(rowCount(database), 0);
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(AIProvider::openAIConfig(database).apiKey.isEmpty());
        QCOMPARE(settings.statusMessage(), QStringLiteral("Removed the key from the encrypted key vault. Archivist has no OpenAI key now."));
        // Removing again is harmless.
        QVERIFY(settings.removeOpenAIKey());
    }

    void failsGracefullyWithoutItsMasterKey()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        writeOk(database, QLatin1String(fakeKey));
        QVERIFY(QFile::remove(CredentialVault::masterKeyPath(database)));

        const CredentialVault::ReadResult stored = CredentialVault::read(database, account);
        QCOMPARE(stored.status, CredentialVault::Status::MissingMasterKey);
        QVERIFY(stored.secret.isEmpty());
        QVERIFY(!stored.error.contains(QLatin1String(fakeKey)));
        QVERIFY(AIProvider::openAIConfig(database).apiKey.isEmpty());

        // Settings says so instead of failing silently, and re-entering the
        // key makes a new master key and replaces the unreadable one.
        AISettings settings;
        settings.setDatabasePath(database);
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY2(settings.errorMessage().contains(QStringLiteral("vault key file is missing")), qPrintable(settings.errorMessage()));
        QVERIFY(settings.saveOpenAIKey(QLatin1String(otherKey)));
        QTRY_VERIFY_WITH_TIMEOUT(!settings.busy(), 30000);
        QCOMPARE(CredentialVault::read(database, account).secret, QLatin1String(otherKey));
    }

    void refusesAnIncorrectMasterKey()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        const QString other = makeDatabase(QStringLiteral("other"));
        writeOk(database, QLatin1String(fakeKey));
        writeOk(other, QLatin1String(otherKey));
        const QString keyFile = CredentialVault::masterKeyPath(database);
        const QByteArray original = fileBytes(keyFile);

        // Another, valid master key.
        QVERIFY(QFile::remove(keyFile));
        QVERIFY(QFile::copy(CredentialVault::masterKeyPath(other), keyFile));
        QCOMPARE(CredentialVault::read(database, account).status, CredentialVault::Status::WrongMasterKey);

        // A malformed key file: reads fail, and a save neither replaces the
        // file nor the credential it may still open.
        QFile::setPermissions(keyFile, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        {
            QFile file(keyFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("AVK1short");
        }
        QCOMPARE(CredentialVault::read(database, account).status, CredentialVault::Status::WrongMasterKey);
        QString error;
        QVERIFY(!CredentialVault::write(database, account, QLatin1String(otherKey), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(fileBytes(keyFile), QByteArray("AVK1short"));

        // Put the right key back: the original credential was never lost.
        {
            QFile file(keyFile);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(original);
        }
        QCOMPARE(CredentialVault::read(database, account).secret, QLatin1String(fakeKey));
    }

    void detectsTamperedCiphertext()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        writeOk(database, QLatin1String(fakeKey));
        const QVariantMap sealed = row(database, account);

        for (const QString &column : {QStringLiteral("ciphertext"), QStringLiteral("tag"), QStringLiteral("nonce")}) {
            QByteArray changed = sealed.value(column).toByteArray();
            changed[0] = static_cast<char>(changed.at(0) ^ 0x01);
            execute(database, QStringLiteral("UPDATE provider_credentials SET %1 = ? WHERE account = ?").arg(column), {changed, account});
            const CredentialVault::ReadResult stored = CredentialVault::read(database, account);
            QVERIFY2(stored.status == CredentialVault::Status::Tampered, qPrintable(column));
            QVERIFY(stored.secret.isEmpty());
            execute(database, QStringLiteral("UPDATE provider_credentials SET %1 = ? WHERE account = ?").arg(column), {sealed.value(column), account});
        }
        QCOMPARE(CredentialVault::read(database, account).secret, QLatin1String(fakeKey));

        // The account is bound to the ciphertext: a row moved to another
        // account doesn't open.
        execute(database, QStringLiteral("UPDATE provider_credentials SET account = 'another-provider' WHERE account = ?"), {account});
        QCOMPARE(CredentialVault::read(database, QStringLiteral("another-provider")).status, CredentialVault::Status::Tampered);
    }

    void needsAnUpgradedDatabase()
    {
        // No database: nothing is created, reads find nothing, saves fail.
        const QString missing = QDir(m_root->path()).filePath(QStringLiteral("none/archivist.db"));
        QCOMPARE(CredentialVault::read(missing, account).status, CredentialVault::Status::Unavailable);
        QString error;
        QVERIFY(!CredentialVault::write(missing, account, QLatin1String(fakeKey), &error));
        QVERIFY(!QFileInfo::exists(missing));
        QVERIFY(!QFileInfo::exists(CredentialVault::masterKeyPath(missing)));
        QVERIFY(CredentialVault::remove(missing, account));
        QVERIFY(AIProvider::openAIConfig(missing).apiKey.isEmpty());
    }

    // A real profile (no ARCHIVIST_PROFILE_DIR) never takes a provider key
    // from the environment or a .env file, and never asks the OS store.
    void aRealProfileUsesOnlyTheVault()
    {
        const QString database = makeDatabase(QStringLiteral("data"));
        // backend/.env sits one folder above the database's folder.
        QFile env(QDir(m_root->path()).filePath(QStringLiteral(".env")));
        QVERIFY(env.open(QIODevice::WriteOnly));
        env.write(QByteArray("OPENAI_API_KEY=") + otherKey + "\nOPENAI_BASE_URL=http://127.0.0.1:1/v1\n");
        env.close();
        QCOMPARE(QFileInfo(AIProvider::envFilePath(database)).absoluteFilePath(), QFileInfo(env.fileName()).absoluteFilePath());

        const QByteArray profile = qgetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        qputenv("OPENAI_API_KEY", otherKey);
        QVERIFY(!AppProfile::active());

        QVERIFY(AIProvider::openAIConfig(database).apiKey.isEmpty());
        QCOMPARE(AIProvider::openAIKeySource(database), QString());
        QCOMPARE(AIProvider::openAIKeySources(database).size(), 1);
        writeOk(database, QLatin1String(fakeKey));
        QCOMPARE(AIProvider::openAIConfig(database).apiKey, QLatin1String(fakeKey));
        QCOMPARE(AIProvider::openAIKeySource(database), QStringLiteral("app"));
        // Unrelated configuration from the environment still applies.
        QCOMPARE(AIProvider::openAIConfig(database).baseUrl, QUrl(QStringLiteral("http://127.0.0.1:1/v1")));

        qunsetenv("OPENAI_API_KEY");
        qputenv("ARCHIVIST_PROFILE_DIR", profile);
        QVERIFY(AppProfile::active());
    }

    // A plain copy an older build left in the settings file goes once the
    // vault holds the replacement, never before.
    void removesOlderPlainCopiesOnlyAfterTheReplacementIsStored()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        QSettings settings;
        settings.setValue(QStringLiteral("secrets/") + AppProfile::secretAccount(account), QLatin1String(otherKey));
        settings.setValue(QStringLiteral("ai/openaiApiKey"), QLatin1String(otherKey));
        settings.sync();
        // Neither is read any more.
        QVERIFY(AIProvider::openAIConfig(database).apiKey.isEmpty());

        // A failed save leaves them alone.
        QFile::remove(CredentialVault::masterKeyPath(database));
        QVERIFY(QDir().mkpath(CredentialVault::masterKeyPath(database)));
        AISettings failing;
        failing.setDatabasePath(database);
        QVERIFY(!failing.saveOpenAIKey(QLatin1String(fakeKey)));
        settings.sync();
        QCOMPARE(settings.value(QStringLiteral("ai/openaiApiKey")).toString(), QLatin1String(otherKey));
        QVERIFY(QDir().rmdir(CredentialVault::masterKeyPath(database)));

        AISettings saving;
        saving.setDatabasePath(database);
        QVERIFY(saving.saveOpenAIKey(QLatin1String(fakeKey)));
        QTRY_VERIFY_WITH_TIMEOUT(!saving.busy(), 30000);
        settings.sync();
        QVERIFY(!settings.contains(QStringLiteral("secrets/") + AppProfile::secretAccount(account)));
        QVERIFY(!settings.contains(QStringLiteral("ai/openaiApiKey")));
        QVERIFY(!fileBytes(settings.fileName()).contains(otherKey));
    }

    // A tool that only borrows the keys (archivist-harness) can read the
    // vault but never change it.
    void aReadOnlyProcessCanOnlyRead()
    {
        const QString database = makeDatabase(QStringLiteral("profile"));
        writeOk(database, QLatin1String(fakeKey));
        SecretStore::setReadOnly();
        QCOMPARE(SecretStore::readProviderKey(database, account), QLatin1String(fakeKey));
        QString error;
        QVERIFY(!SecretStore::writeProviderKey(database, account, QLatin1String(otherKey), &error));
        QVERIFY(!SecretStore::removeProviderKey(database, account, &error));
        SecretStore::clearReadOnlyForTesting();
        QCOMPARE(CredentialVault::read(database, account).secret, QLatin1String(fakeKey));
    }
};

QTEST_GUILESS_MAIN(CoreCredentialVaultTest)
#include "core_credential_vault_test.moc"
