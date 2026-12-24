#include "Core/Database/core_database.h"
#include "Core/Domains/AI/ai_provider.h"
#include "Core/Domains/Models/model_prices.h"
#include "Core/Domains/Orchestration/harness_connections.h"
#include "Core/Domains/Orchestration/task_pricing.h"
#include "Core/Support/app_profile.h"
#include "Core/Support/credential_vault.h"
#include "Core/Support/secret_store.h"

#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using HarnessConnections::Authorization;
using HarnessConnections::Connections;

namespace
{
constexpr auto savedKey = "sk-test-saved-key-000000000000";

struct StoreState
{
    QHash<QString, QString> items;
    int changes = 0;
};

class FakeStore final : public SecretStore::Backend
{
public:
    explicit FakeStore(std::shared_ptr<StoreState> state) : m_state(std::move(state)) {}
    bool available() override { return true; }
    QString name() override { return QStringLiteral("fake keyring"); }
    QString read(const QString &account, bool *ok) override
    {
        if (ok) {
            *ok = true;
        }
        return m_state->items.value(account);
    }
    bool write(const QString &account, const QString &secret, QString *) override
    {
        ++m_state->changes;
        m_state->items.insert(account, secret);
        return true;
    }
    bool remove(const QString &account) override
    {
        ++m_state->changes;
        m_state->items.remove(account);
        return true;
    }

private:
    std::shared_ptr<StoreState> m_state;
};

QVariantMap member(const QString &id, const QString &provider, const QString &model)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("engine"), QVariantMap{{QStringLiteral("provider"), provider}, {QStringLiteral("model"), model}}}};
}

QVariantMap spec(const QVariantList &members, const QVariant &budget)
{
    return {{QStringLiteral("members"), members}, {QStringLiteral("limits"), QVariantMap{{QStringLiteral("budgetMicros"), budget}}}};
}
}

// What a harness run outside the app may spend and which saved connections
// it may use (harness_connections.h), and the list prices behind the caps.
class CoreHarnessConnectionsTest final : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_profile;
    std::shared_ptr<StoreState> m_store;
    QString m_databasePath;

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("ArchivistTest"));
        QCoreApplication::setApplicationName(QStringLiteral("core-harness-connections-test"));
        qunsetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_BASE_URL");
        qunsetenv("ARCHIVIST_LOCAL_AI_URL");
    }

    void init()
    {
        m_profile = std::make_unique<QTemporaryDir>();
        QVERIFY(m_profile->isValid());
        qputenv("ARCHIVIST_PROFILE_DIR", QFile::encodeName(m_profile->path()));
        QVERIFY(AppProfile::isolateSettings());
        QVERIFY(QDir(m_profile->path()).mkpath(QStringLiteral("data")));
        m_databasePath = m_profile->filePath(QStringLiteral("data/archivist.db"));
        // Saved provider keys live in the encrypted vault in this database.
        CoreDatabase database;
        database.open(m_databasePath);
        database.runMigrations();
        m_store = std::make_shared<StoreState>();
        SecretStore::setBackendForTesting(std::make_unique<FakeStore>(m_store));
    }

    void cleanup()
    {
        SecretStore::clearReadOnlyForTesting();
        SecretStore::removeProviderKey(m_databasePath, AIProvider::openAIKeyAccount);
        SecretStore::setBackendForTesting(nullptr);
    }

    // --- Authorization ----------------------------------------------------

    void paidRunsNeedPermissionAndALimit_data()
    {
        QTest::addColumn<QString>("model");
        QTest::addColumn<bool>("paid");
        QTest::addColumn<int>("maxSpend"); // -1: not given
        QTest::addColumn<QString>("expected"); // empty: allowed
        const QString terra = QStringLiteral("gpt-6.1-terra");
        QTest::newRow("nothing said") << terra << false << -1 << "add --allow-paid --max-spend";
        QTest::newRow("a limit alone") << terra << false << 900000 << "add --allow-paid --max-spend";
        QTest::newRow("permission alone") << terra << true << -1 << "add --allow-paid --max-spend";
        QTest::newRow("a limit below the harness's cap") << terra << true << 499999 << "more than the";
        QTest::newRow("a limit equal to it") << terra << true << 500000 << "";
        QTest::newRow("an unpriced model") << QStringLiteral("gpt-9-mystery") << true << 900000 << "doesn't know what it costs";
        QTest::newRow("a retired model") << QStringLiteral("gpt-5-mini") << true << 900000 << "worker: ";
    }

    void paidRunsNeedPermissionAndALimit()
    {
        QFETCH(QString, model);
        QFETCH(bool, paid);
        QFETCH(int, maxSpend);
        QFETCH(QString, expected);
        Authorization authorization;
        authorization.paid = paid;
        if (maxSpend >= 0) {
            authorization.maxSpendMicros = maxSpend;
        }
        // One paid member among free ones is enough to need permission.
        const auto refused = HarnessConnections::refusal(
            spec({member(QStringLiteral("lead"), QStringLiteral("local"), QStringLiteral("llama3.2")), member(QStringLiteral("worker"), QStringLiteral("openai"), model)}, 500000),
            authorization, m_profile->filePath(QStringLiteral("models.json"))
        );
        QCOMPARE(refused.has_value(), !expected.isEmpty());
        if (refused) {
            QVERIFY2(refused->contains(expected), qPrintable(*refused));
        }
    }

    void freeRunsNeedNoPermission()
    {
        const auto refused = HarnessConnections::refusal(
            spec({member(QStringLiteral("lead"), QStringLiteral("local"), QStringLiteral("llama3.2"))}, QVariant::fromValue(nullptr)), {}, {}
        );
        QVERIFY2(!refused, qPrintable(refused.value_or(QString())));
    }

    void existingAgentsCantRunInADisposableProfile()
    {
        const auto refused = HarnessConnections::refusal(
            spec({QVariantMap{{QStringLiteral("id"), QStringLiteral("lead")}, {QStringLiteral("agentId"), QStringLiteral("a1")}}}, 500000), {true, 900000}, {}
        );
        QVERIFY(refused && refused->contains(QStringLiteral("existing Agent")));
    }

    // --- Borrowed connections ----------------------------------------------

    void theSavedKeyIsUsedWithoutBeingCopiedOrShown()
    {
        QVERIFY(SecretStore::writeProviderKey(m_databasePath, AIProvider::openAIKeyAccount, QLatin1String(savedKey)));
        const auto items = m_store->items;
        const int changes = m_store->changes;

        QString error;
        const auto connections = Connections::borrow({QStringLiteral("openai"), QStringLiteral("local")}, m_databasePath, &error);
        QVERIFY2(connections, qPrintable(error));
        QCOMPARE(connections->configFor(QStringLiteral("openai")).apiKey, QLatin1String(savedKey));
        QVERIFY(connections->configFor(QStringLiteral("local")).chatCompletions);

        const QString described = connections->describe().join(QLatin1Char('\n'));
        QVERIFY2(described.contains(QStringLiteral("openai: api.openai.com, key from encrypted key vault")), qPrintable(described));
        QVERIFY(!described.contains(QLatin1String(savedKey)));

        // From here this process can't change what is saved.
        QVERIFY(!SecretStore::writeProviderKey(m_databasePath, AIProvider::openAIKeyAccount, QStringLiteral("other")));
        QVERIFY(!SecretStore::removeProviderKey(m_databasePath, AIProvider::openAIKeyAccount));
        QCOMPARE(CredentialVault::read(m_databasePath, AIProvider::openAIKeyAccount).secret, QLatin1String(savedKey));
        // The OS credential store was never involved.
        QCOMPARE(m_store->items, items);
        QCOMPARE(m_store->changes, changes);
        QVERIFY(m_store->items.isEmpty());

        // And no file in the profile holds it.
        QSettings().sync();
        QDirIterator files(m_profile->path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QVERIFY2(!file.readAll().contains(savedKey), qPrintable(file.fileName()));
        }
    }

    // An older build left the key in plain settings. Provider keys come only
    // from the vault now, so a borrower neither uses nor moves it.
    void anOlderPlainCopyIsNotUsed()
    {
        const QString entry = QStringLiteral("secrets/") + AppProfile::secretAccount(AIProvider::openAIKeyAccount);
        QSettings().setValue(entry, QLatin1String(savedKey));
        QSettings().sync();

        QString error;
        QVERIFY(!Connections::borrow({QStringLiteral("openai")}, m_databasePath, &error));
        QVERIFY2(error.contains(QStringLiteral("isn't connected")), qPrintable(error));
        QVERIFY(m_store->items.isEmpty());
        QCOMPARE(QSettings().value(entry).toString(), QLatin1String(savedKey));
        QSettings().remove(entry);
    }

    void onlyTheNamedProvidersAreBorrowed()
    {
        QVERIFY(SecretStore::writeProviderKey(m_databasePath, AIProvider::openAIKeyAccount, QLatin1String(savedKey)));
        const auto connections = Connections::borrow({QStringLiteral("local")}, m_databasePath);
        QVERIFY(connections);
        QVERIFY(connections->configFor(QStringLiteral("openai")).apiKey.isEmpty());
    }

    void aMissingKeyIsReportedBeforeAnythingRuns()
    {
        QString error;
        QVERIFY(!Connections::borrow({QStringLiteral("openai")}, m_databasePath, &error));
        QVERIFY2(error.contains(QStringLiteral("isn't connected")), qPrintable(error));
    }

    // --- List prices --------------------------------------------------------

    void pricesMatchTheModelOrItsSnapshotOnly()
    {
        const QString openai = QStringLiteral("openai");
        const auto terra = ModelPrices::find(openai, QStringLiteral("gpt-6.1-terra"));
        QVERIFY(terra);
        QCOMPARE(terra->input, 1'250'000);
        QCOMPARE(terra->output, 5'000'000);
        QVERIFY(ModelPrices::find(openai, QStringLiteral("gpt-6.1-terra-2026-10-01")));
        for (const QString &other : {QStringLiteral("gpt-6.1-terra-pro"), QStringLiteral("gpt-6.1"), QStringLiteral("gpt-6.1-terra-2026-10"), QStringLiteral("")}) {
            QVERIFY2(!ModelPrices::find(openai, other), qPrintable(other));
        }
        QVERIFY(!ModelPrices::find(QStringLiteral("other"), QStringLiteral("gpt-6.1-terra")));
    }

    void longPromptsCostTheLongRate()
    {
        const auto price = TaskPricing::priceFor(QStringLiteral("openai"), QStringLiteral("gpt-6.1-terra"), {});
        QVERIFY(price);
        QCOMPARE(TaskPricing::cost(*price, 272'000, 1000), 340'000 + 5'000);
        QCOMPARE(TaskPricing::cost(*price, 300'000, 1000), 750'000 + 7'500);
        QVERIFY(!TaskPricing::priceFor(QStringLiteral("someone-new"), QStringLiteral("m"), {})); // unknown is never free
    }
};

QTEST_GUILESS_MAIN(CoreHarnessConnectionsTest)
#include "core_harness_connections_test.moc"
