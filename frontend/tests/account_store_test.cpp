// The account flows a person goes through, against the simulated sign-in
// (development builds only): staying local, associating an existing profile
// without moving anything, sessions across restarts, ended sessions, signing
// out, another account on the same computer, and linking. Synthetic users in
// a disposable profile; nothing reaches Auth0 or the person's keychain.

#include "App/Domains/Account/account_store.h"
#include "Core/Domains/Identity/simulated_auth.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/secret_store.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace
{
const QString refreshKey = QStringLiteral("auth/simulated/refresh-token");
} // namespace

class AccountStoreTest final : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_root;
    std::unique_ptr<QSettings> m_settings;
    int m_restarts = 0;

    QString identityFile() const { return QDir(m_root->path()).filePath(QStringLiteral("dev-identity.json")); }

    void writeIdentities(const QString &signInAs, const QString &state = QStringLiteral("signed-in"))
    {
        const auto user = [](const QString &key, const QString &name) {
            return QJsonObject{
                {QStringLiteral("key"), key},
                {QStringLiteral("accountId"), QStringLiteral("dev-") + key},
                {QStringLiteral("subject"), QStringLiteral("google-oauth2|dev-") + key},
                {QStringLiteral("email"), key + QStringLiteral("@example.test")},
                {QStringLiteral("name"), name},
            };
        };
        const QJsonObject file{
            {QStringLiteral("users"), QJsonArray{user(QStringLiteral("alice"), QStringLiteral("Alice")), user(QStringLiteral("bob"), QStringLiteral("Bob"))}},
            {QStringLiteral("signInAs"), signInAs},
            {QStringLiteral("state"), state},
        };
        QFile out(identityFile());
        QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
        out.write(QJsonDocument(file).toJson());
    }

    std::unique_ptr<AccountStore> makeStore(const QString &profileId = LocalProfiles::defaultId())
    {
        auto store = std::make_unique<AccountStore>(std::make_unique<SimulatedAuth>(identityFile()), m_root->path(), profileId, m_settings.get());
        store->setRestartHandler([this]() { ++m_restarts; });
        return store;
    }

    LocalProfiles registry() const
    {
        LocalProfiles profiles(m_root->path());
        profiles.load();
        return profiles;
    }

    // Signs in through the simulated backend and waits for the result.
    static void signIn(AccountStore &store, const QString &expected)
    {
        store.signIn();
        QTRY_COMPARE(store.state(), expected);
    }

private slots:
    void init()
    {
        m_root = std::make_unique<QTemporaryDir>();
        QVERIFY(m_root->isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_root->path()));
        AppProfile::selectLocalProfile(QString(), QString());
        m_settings = std::make_unique<QSettings>(QDir(m_root->path()).filePath(QStringLiteral("account-test.ini")), QSettings::IniFormat);
        SecretStore::remove(refreshKey);
        m_restarts = 0;
    }

    void cleanup()
    {
        AppProfile::selectLocalProfile(QString(), QString());
        SecretStore::remove(refreshKey);
        m_settings.reset();
    }

    void simulationNeedsADisposableProfileAndItsFile()
    {
        QVERIFY(!SimulatedAuth::enabled());
        writeIdentities(QStringLiteral("alice"));
        QVERIFY(SimulatedAuth::enabled());
        qunsetenv("ARCHIVIST_PROFILE_DIR");
        QVERIFY(!SimulatedAuth::enabled());
    }

    void localUntilThePersonChooses()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        QCOMPARE(store->state(), QStringLiteral("local"));
        QVERIFY(store->account().isEmpty());

        signIn(*store, QStringLiteral("choose"));
        QVERIFY(store->canUseThisProfile());
        QCOMPARE(store->pendingAccount().value(QStringLiteral("accountId")).toString(), QStringLiteral("dev-alice"));
        // Nothing is associated or saved before the person picks.
        QVERIFY(!registry().find(LocalProfiles::defaultId())->hasAccount());
        QVERIFY(SecretStore::read(refreshKey).isEmpty());

        store->cancel();
        QCOMPARE(store->state(), QStringLiteral("local"));
    }

    void associatingKeepsTheProfileAndSurvivesRestart()
    {
        writeIdentities(QStringLiteral("alice"));
        {
            auto store = makeStore();
            signIn(*store, QStringLiteral("choose"));
            store->useThisProfile();
            QCOMPARE(store->state(), QStringLiteral("signed-in"));
            QCOMPARE(store->account().value(QStringLiteral("name")).toString(), QStringLiteral("Alice"));
            QCOMPARE(m_restarts, 0);
        }
        const auto profile = registry().find(LocalProfiles::defaultId());
        QCOMPARE(profile->accountId, QStringLiteral("dev-alice"));
        QCOMPARE(profile->accountEnvironment, QStringLiteral("simulated"));
        QVERIFY(!SecretStore::read(refreshKey).isEmpty());

        // A restart: signed in straight away, and the session checks out.
        auto restarted = makeStore();
        QCOMPARE(restarted->state(), QStringLiteral("signed-in"));
        QCOMPARE(restarted->account().value(QStringLiteral("accountId")).toString(), QStringLiteral("dev-alice"));
        restarted->start();
        QTest::qWait(20);
        QCOMPARE(restarted->state(), QStringLiteral("signed-in"));

        // Offline at the next start: still signed in.
        writeIdentities(QStringLiteral("alice"), QStringLiteral("offline"));
        auto offline = makeStore();
        offline->start();
        QTest::qWait(20);
        QCOMPARE(offline->state(), QStringLiteral("signed-in"));
    }

    void anEndedSessionSignsOutButKeepsTheProfile()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        signIn(*store, QStringLiteral("choose"));
        store->useThisProfile();

        writeIdentities(QStringLiteral("alice"), QStringLiteral("expired"));
        auto restarted = makeStore();
        restarted->start();
        QTRY_COMPARE(restarted->state(), QStringLiteral("signed-out"));
        QVERIFY(SecretStore::read(refreshKey).isEmpty());
        QCOMPARE(registry().find(LocalProfiles::defaultId())->accountId, QStringLiteral("dev-alice"));
        QVERIFY(restarted->message().contains(QStringLiteral("ended")));

        // Signing back in as the same person reconnects this profile.
        writeIdentities(QStringLiteral("alice"));
        signIn(*restarted, QStringLiteral("signed-in"));
    }

    void signingOutForgetsTheSessionOnly()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        signIn(*store, QStringLiteral("choose"));
        store->useThisProfile();
        store->signOut();
        QCOMPARE(store->state(), QStringLiteral("signed-out"));
        QVERIFY(SecretStore::read(refreshKey).isEmpty());
        QCOMPARE(registry().find(LocalProfiles::defaultId())->accountId, QStringLiteral("dev-alice"));
    }

    // Someone else signs in on this computer: never into Alice's profile.
    void anotherAccountGetsItsOwnProfile()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        signIn(*store, QStringLiteral("choose"));
        store->useThisProfile();
        const QString aliceToken = SecretStore::read(refreshKey);

        writeIdentities(QStringLiteral("bob"));
        store->signInAsSomeoneElse();
        QTRY_COMPARE(store->state(), QStringLiteral("choose"));
        QVERIFY(!store->canUseThisProfile());
        store->useThisProfile();
        QCOMPARE(store->state(), QStringLiteral("choose"));
        // Bob's session never lands in Alice's profile.
        QCOMPARE(SecretStore::read(refreshKey), aliceToken);

        store->startNewProfile();
        QCOMPARE(m_restarts, 1);
        const LocalProfiles profiles = registry();
        const auto bobs = profiles.forAccount(QStringLiteral("simulated"), QStringLiteral("dev-bob"));
        QVERIFY(bobs);
        QVERIFY(bobs->id != LocalProfiles::defaultId());
        QCOMPARE(profiles.activeId(), bobs->id);
        QCOMPARE(profiles.find(LocalProfiles::defaultId())->accountId, QStringLiteral("dev-alice"));
        QVERIFY(QFileInfo(profiles.directoryFor(bobs->id)).isDir());

        // The restart opens Bob's profile, with its own secrets.
        AppProfile::selectLocalProfile(bobs->id, profiles.directoryFor(bobs->id));
        writeIdentities(QStringLiteral("alice"));
        auto bobStore = makeStore(bobs->id);
        QCOMPARE(bobStore->state(), QStringLiteral("signed-out"));
        bobStore->signInAsSomeoneElse();
        QTRY_COMPARE(bobStore->state(), QStringLiteral("elsewhere"));
        QCOMPARE(bobStore->pendingProfile().value(QStringLiteral("id")).toString(), LocalProfiles::defaultId());
        bobStore->switchToPendingProfile();
        QCOMPARE(m_restarts, 2);
        QCOMPARE(registry().activeId(), LocalProfiles::defaultId());
        // Nothing of Alice's was saved in Bob's profile.
        QVERIFY(SecretStore::read(refreshKey).isEmpty());
        AppProfile::selectLocalProfile(QString(), QString());
        QCOMPARE(SecretStore::read(refreshKey), aliceToken);
    }

    void switchingAndNewLocalProfilesRestart()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        store->createLocalProfile(QStringLiteral("Scratch"));
        QCOMPARE(m_restarts, 1);
        const LocalProfiles profiles = registry();
        QCOMPARE(profiles.profiles().size(), 2);
        const QString scratch = profiles.activeId();
        QVERIFY(scratch != LocalProfiles::defaultId());
        QVERIFY(!profiles.find(scratch)->hasAccount());

        auto scratchStore = makeStore(scratch);
        QCOMPARE(scratchStore->state(), QStringLiteral("local"));
        scratchStore->switchProfile(LocalProfiles::defaultId());
        QCOMPARE(m_restarts, 2);
        QCOMPARE(registry().activeId(), LocalProfiles::defaultId());
    }

    void linkingProvesBothSignIns()
    {
        writeIdentities(QStringLiteral("alice"));
        auto store = makeStore();
        signIn(*store, QStringLiteral("choose"));
        store->useThisProfile();

        store->linkMethod(QStringLiteral("google"));
        QVERIFY(store->message().contains(QStringLiteral("already use")));
        QCOMPARE(store->state(), QStringLiteral("signed-in"));

        store->linkMethod(QStringLiteral("github"));
        QCOMPARE(store->state(), QStringLiteral("linking"));
        QTRY_COMPARE(store->state(), QStringLiteral("signed-in"));
        QVERIFY2(store->message().startsWith(QStringLiteral("Linked")), qPrintable(store->message()));

        // A method whose account has its own local profile is never merged.
        LocalProfiles profiles = registry();
        const auto other = profiles.create(QStringLiteral("Alice's GitHub"));
        QVERIFY(profiles.associate(other->id, QStringLiteral("simulated"), QStringLiteral("dev-alice-github")));
        QVERIFY(profiles.save());
        auto again = makeStore();
        again->linkMethod(QStringLiteral("github"));
        QTRY_COMPARE(again->state(), QStringLiteral("signed-in"));
        QVERIFY2(again->message().contains(QStringLiteral("own local profile")), qPrintable(again->message()));

        // Proving the wrong primary account links nothing.
        writeIdentities(QStringLiteral("bob"));
        again->linkMethod(QStringLiteral("email"));
        QTRY_COMPARE(again->state(), QStringLiteral("signed-in"));
        QVERIFY2(again->message().contains(QStringLiteral("wasn't the account")), qPrintable(again->message()));
    }

    void aDeniedSignInStaysLocal()
    {
        writeIdentities(QStringLiteral("alice"), QStringLiteral("denied"));
        auto store = makeStore();
        signIn(*store, QStringLiteral("local"));
        QVERIFY(store->message().contains(QStringLiteral("cancelled")));
    }
};

QTEST_GUILESS_MAIN(AccountStoreTest)
#include "account_store_test.moc"
