// M1 5a: where the OpenAI key is kept (the encrypted credential vault in the
// profile's database), and what the settings UI says about it. Every case
// runs inside a disposable profile (ARCHIVIST_PROFILE_DIR), so no test reads
// or changes the person's own Keychain, registry or settings, and only fake
// keys are used. Requests go to a closed loopback port.

#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/credential_vault.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace
{
QStringList capturedMessages;

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message)
{
    capturedMessages.append(message);
}
} // namespace

class CoreSecretSettingsTest final : public QObject
{
    Q_OBJECT

    static constexpr auto fakeKey = "sk-archivist-fake-5a";

    std::unique_ptr<QTemporaryDir> m_profile;
    QString m_databasePath;

    // A new, empty profile, with QSettings pointed into it.
    void useFreshProfile()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        useProfile(m_profile->path());
    }

    void useProfile(const QString &path)
    {
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(path));
        QVERIFY(AppProfile::isolateSettings());
        QVERIFY(AppProfile::active());
        // backend/.env is looked up next to the database's folder, so keep
        // both inside the profile too.
        QDir(path).mkpath(QStringLiteral("data"));
        m_databasePath = QDir(path).filePath(QStringLiteral("data/archivist.db"));
        // The vault lives in the profile's database, as the app makes it.
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
    }

    QByteArray databaseBytes() const
    {
        QByteArray bytes;
        for (const QString &suffix : {QString(), QStringLiteral("-wal"), QStringLiteral("-shm")}) {
            QFile file(m_databasePath + suffix);
            if (file.open(QIODevice::ReadOnly)) {
                bytes += file.readAll();
            }
        }
        return bytes;
    }

    static QString settingsFile()
    {
        return QSettings().fileName();
    }

    static QByteArray settingsBytes()
    {
        QFile file(settingsFile());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

    static void waitUntilIdle(const AISettings &settings)
    {
        QTRY_VERIFY_WITH_TIMEOUT(!settings.busy(), 30000);
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-secret-settings-test"));
        qunsetenv("OPENAI_API_KEY");
        // Nothing listens on port 1: model lists fail at once, offline.
        qputenv("OPENAI_BASE_URL", "http://127.0.0.1:1/v1");
        qInstallMessageHandler(captureMessage);
    }

    void cleanup()
    {
        qunsetenv("OPENAI_API_KEY");
    }

    void cleanupTestCase()
    {
        qInstallMessageHandler(nullptr);
        // The key never reaches the log.
        for (const QString &message : std::as_const(capturedMessages)) {
            QVERIFY2(!message.contains(QLatin1String(fakeKey)), qPrintable(message));
        }
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("OPENAI_BASE_URL");
    }

    void savesReloadsAndRemovesTheKey()
    {
        useFreshProfile();
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(!settings.openAIKeyConfigured());
        QCOMPARE(settings.keyLocation(), QStringLiteral("encrypted key vault"));

        QVERIFY(!settings.saveOpenAIKey(QStringLiteral("   ")));
        QVERIFY(settings.saveOpenAIKey(QLatin1String(fakeKey)));
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("app"));
        waitUntilIdle(settings);
        QVERIFY(!settings.errorMessage().contains(QLatin1String(fakeKey)));
        QVERIFY(!settings.statusMessage().contains(QLatin1String(fakeKey)));
        // Encrypted in the profile's database, never in plain text anywhere.
        QVERIFY(!settingsBytes().contains(fakeKey));
        QVERIFY(!databaseBytes().contains(fakeKey));
        QVERIFY(QFileInfo::exists(CredentialVault::masterKeyPath(m_databasePath)));

        // A restart (a new settings object) finds the saved key.
        AISettings reloaded;
        reloaded.setDatabasePath(m_databasePath);
        QVERIFY(reloaded.openAIKeyConfigured());
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(fakeKey));

        reloaded.removeOpenAIKey();
        QVERIFY(!reloaded.openAIKeyConfigured());
        QCOMPARE(reloaded.statusMessage(), QStringLiteral("Removed the key from the encrypted key vault. Archivist has no OpenAI key now."));
        QVERIFY(!settingsBytes().contains(fakeKey));
        QVERIFY(AIProvider::openAIConfig(m_databasePath).apiKey.isEmpty());
    }

#ifndef Q_OS_WIN
    // A test profile's settings file holds OS-store secrets (the account
    // sign-in) unencrypted: only its owner may read it, including files
    // older builds left readable by everyone.
    void theSettingsFileIsReadableOnlyByItsOwner()
    {
        useFreshProfile();
        QString error;
        QVERIFY2(SecretStore::write(QStringLiteral("openai"), QLatin1String(fakeKey), &error), qPrintable(error));
        const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
        const QFileDevice::Permissions others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther;
        QCOMPARE(QFile::permissions(settingsFile()) & others, QFileDevice::Permissions());
        QVERIFY((QFile::permissions(settingsFile()) & ownerOnly) == ownerOnly);

        QVERIFY(QFile::setPermissions(settingsFile(), ownerOnly | QFileDevice::ReadGroup | QFileDevice::ReadOther));
        QCOMPARE(SecretStore::read(QStringLiteral("openai")), QLatin1String(fakeKey));
        QCOMPARE(QFile::permissions(settingsFile()) & others, QFileDevice::Permissions());
        SecretStore::remove(QStringLiteral("openai"));
    }
#endif

    // When the key can't be stored, the UI says so and keeps nothing.
    void unavailableStorageIsReported()
    {
        useFreshProfile();
        // A folder where the vault's key file should be: no save can
        // succeed, whoever runs the test.
        QVERIFY(QDir().mkpath(CredentialVault::masterKeyPath(m_databasePath)));
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(!settings.saveOpenAIKey(QLatin1String(fakeKey)));
        QVERIFY2(settings.errorMessage().startsWith(QStringLiteral("Could not save the key to the encrypted key vault")),
                 qPrintable(settings.errorMessage()));
        QVERIFY(!settings.errorMessage().contains(QLatin1String(fakeKey)));
        QVERIFY(!settings.busy());

        AISettings reloaded;
        reloaded.setDatabasePath(m_databasePath);
        QVERIFY(!reloaded.openAIKeyConfigured());
    }

    // In a disposable test profile only, OPENAI_API_KEY can stand in for a
    // saved key (the Observatory and the harness acceptance run use it).
    void anEnvironmentKeyNeedsNoStorage()
    {
        useFreshProfile();
        qputenv("OPENAI_API_KEY", fakeKey);
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QVERIFY(settings.openAIKeyConfigured());
        QCOMPARE(settings.openAIKeySource(), QStringLiteral("environment"));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(fakeKey));
        QVERIFY(!settingsBytes().contains(fakeKey));

        QVERIFY(settings.removeOpenAIKey());
        QVERIFY(settings.errorMessage().isEmpty());
        QCOMPARE(settings.statusMessage(),
                 QStringLiteral("No key was saved in Archivist. OPENAI_API_KEY from the environment is still set, so that key stays in use."));
        QVERIFY(!settingsBytes().contains(fakeKey));
    }

    // A .env file never supplies a key, even in a test profile.
    void anEnvFileNeverSuppliesAKey()
    {
        useFreshProfile();
        QFile env(QDir(m_profile->path()).filePath(QStringLiteral(".env")));
        QVERIFY(env.open(QIODevice::WriteOnly));
        env.write(QByteArray("OPENAI_API_KEY=") + fakeKey + "\n");
        env.close();

        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QCOMPARE(settings.openAIKeySource(), QString());
        QVERIFY(!settings.openAIKeyConfigured());
        QVERIFY(AIProvider::openAIConfig(m_databasePath).apiKey.isEmpty());
        for (const QVariant &source : settings.openAIKeySources()) {
            QVERIFY(source.toMap().value(QStringLiteral("id")).toString() != QStringLiteral("env-file"));
        }
    }

    // One profile never sees another's key.
    void profilesKeepTheirOwnKeys()
    {
        useFreshProfile();
        const QString first = m_profile->path();
        QVERIFY(SecretStore::write(QStringLiteral("openai"), QLatin1String(fakeKey)));
        const auto keepFirst = std::move(m_profile);

        useFreshProfile();
        QVERIFY(SecretStore::read(QStringLiteral("openai")).isEmpty());
        AISettings other;
        other.setDatabasePath(m_databasePath);
        QVERIFY(!other.openAIKeyConfigured());

        useProfile(first);
        QCOMPARE(SecretStore::read(QStringLiteral("openai")), QLatin1String(fakeKey));
        SecretStore::remove(QStringLiteral("openai"));
    }

    // Older builds kept the key as ai/openaiApiKey in plain text. It is no
    // longer read; saving a key to the vault removes it.
    void anOlderPlainKeyIsReplaced()
    {
        useFreshProfile();
        {
            QSettings settings;
            settings.setValue(QStringLiteral("ai/openaiApiKey"), QStringLiteral("sk-archivist-fake-old"));
        }
        AISettings settings;
        settings.setDatabasePath(m_databasePath);
        QCOMPARE(settings.openAIKeySource(), QString());
        QVERIFY(QSettings().contains(QStringLiteral("ai/openaiApiKey")));

        QVERIFY(settings.saveOpenAIKey(QLatin1String(fakeKey)));
        waitUntilIdle(settings);
        QVERIFY(!QSettings().contains(QStringLiteral("ai/openaiApiKey")));
        QCOMPARE(AIProvider::openAIConfig(m_databasePath).apiKey, QLatin1String(fakeKey));

        settings.removeOpenAIKey();
        QVERIFY(!settings.openAIKeyConfigured());
    }

    // What the settings UI promises about storage, without a profile: API
    // keys go to the vault on every platform; the OS store only keeps the
    // account sign-in.
    void theStorageLabelIsAccurate()
    {
        QCOMPARE(SecretStore::providerKeyLocationName(), QStringLiteral("encrypted key vault"));
        AISettings settings;
        QCOMPARE(settings.keyLocation(), QStringLiteral("encrypted key vault"));
        QVERIFY(settings.persistentStorageAvailable());
        const QByteArray saved = qgetenv("ARCHIVIST_PROFILE_DIR");
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        const QString label = SecretStore::locationName();
        qputenv("ARCHIVIST_PROFILE_DIR", saved);
#if defined(Q_OS_MACOS)
        QCOMPARE(label, QStringLiteral("macOS Keychain"));
#elif defined(Q_OS_WIN)
        QCOMPARE(label, QStringLiteral("Windows Credential Manager"));
#else
        QCOMPARE(label, QStringLiteral("system keyring"));
#endif
        // Nothing claims plain-text storage any more.
        QVERIFY2(!label.contains(QStringLiteral("unencrypted")), qPrintable(label));
    }
};

QTEST_GUILESS_MAIN(CoreSecretSettingsTest)
#include "core_secret_settings_test.moc"
