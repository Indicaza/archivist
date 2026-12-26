// The Memory view's store against a real CoreRuntime in a disposable
// profile: filters and counts, what needs attention, keeping one of a
// repeated note, a dismissed question staying answered, and the forming
// controls (method, where, consent and unknown usage).

#include "App/Domains/Account/memory_manager_store.h"
#include "Core/Database/core_database.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Memory/memory_model_formation.h"
#include "Core/Domains/Memory/memory_store.h"
#include "Core/Support/core_values.h"
#include "Core/core_runtime.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using CoreValues::newId;

class MemoryManagerStoreTest final : public QObject
{
    Q_OBJECT

    QTemporaryDir m_root;
    QString m_databasePath;
    QString m_libraryId;
    std::unique_ptr<CoreRuntime> m_core;

    static Memory::NewMemory note(const QString &content, const QString &subject, const QString &agent, const QString &library)
    {
        Memory::NewMemory memory;
        memory.kind = Memory::Kind::semantic;
        memory.scope = Memory::Scope::agent;
        memory.agentId = agent;
        memory.hatId = QStringLiteral("hat-1");
        memory.libraryId = library;
        memory.subject = subject;
        memory.content = content;
        memory.sources = {QVariantMap{{QStringLiteral("type"), QStringLiteral("chat-message")}, {QStringLiteral("messageId"), newId()}}};
        return memory;
    }

    // Waits for the write a store call queued, then its reload.
    static void settle(MemoryManagerStore &store)
    {
        QTRY_VERIFY(!store.busy());
    }

private slots:
    void init()
    {
        m_databasePath = QDir(m_root.path()).filePath(QStringLiteral("memory-%1.db").arg(newId()));
        const QString libraryRoot = QDir(m_root.path()).filePath(newId());
        QDir().mkpath(libraryRoot);
        {
            CoreDatabase database;
            database.open(m_databasePath);
            database.runMigrations();
            m_libraryId = LibraryRepository::createLibrary(database, {{QStringLiteral("rootPath"), libraryRoot}, {QStringLiteral("name"), QStringLiteral("Ember")}})
                              .value(QStringLiteral("library")).toMap().value(QStringLiteral("id")).toString();
            // Two repeats of one note under different subjects, one other note,
            // and one of another Agent.
            Memory::remember(database, note(QStringLiteral("The ember kiln fires at 1200 degrees every Tuesday."), QStringLiteral("kiln firing"), QStringLiteral("agent-a"), m_libraryId));
            Memory::remember(database, note(QStringLiteral("The ember kiln fires at 1200 degrees every Tuesday morning."), QStringLiteral("tuesday kiln"), QStringLiteral("agent-a"), m_libraryId));
            Memory::remember(database, note(QStringLiteral("Glaze orders go to Hollis."), QStringLiteral("glaze supplier"), QStringLiteral("agent-a"), m_libraryId));
            Memory::remember(database, note(QStringLiteral("The gallery opens in March."), QStringLiteral("gallery opening"), QStringLiteral("agent-b"), m_libraryId));
        }
        m_core = std::make_unique<CoreRuntime>();
        QVERIFY(m_core->start(m_databasePath));
    }

    void cleanup()
    {
        m_core.reset();
    }

    void filtersCountsAndRepeatsComeTogether()
    {
        MemoryManagerStore store;
        store.reload();
        QCOMPARE(store.counts().value(QStringLiteral("current")).toInt(), 4);
        QCOMPARE(store.memories().size(), 4);
        QCOMPARE(store.facets().value(QStringLiteral("libraries")).toList().first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Ember"));

        store.setFilter(QStringLiteral("agentId"), QStringLiteral("agent-b"));
        QCOMPARE(store.memories().size(), 1);
        QCOMPARE(store.counts().value(QStringLiteral("current")).toInt(), 1);
        store.clearFilters();
        QCOMPARE(store.memories().size(), 4);

        // The two kiln notes are one repeat, found now.
        QCOMPARE(store.attention().size(), 1);
        const QVariantMap repeat = store.attention().first().toMap();
        QCOMPARE(repeat.value(QStringLiteral("type")).toString(), QStringLiteral("duplicate-memory"));
        QCOMPARE(repeat.value(QStringLiteral("memories")).toList().size(), 2);
        QVERIFY(repeat.value(QStringLiteral("findingId")).toString().isEmpty());

        // Keep the older one: the newer is set aside, kept in history.
        const QVariantList two = repeat.value(QStringLiteral("memories")).toList();
        const QString kept = two.last().toMap().value(QStringLiteral("id")).toString();
        store.keepOne(repeat.value(QStringLiteral("id")).toString(), kept);
        settle(store);
        QVERIFY(store.errorMessage().isEmpty());
        QCOMPARE(store.counts().value(QStringLiteral("current")).toInt(), 3);
        QCOMPARE(store.counts().value(QStringLiteral("archived")).toInt(), 1);
        QVERIFY(store.attention().isEmpty());
        store.setFilter(QStringLiteral("view"), QStringLiteral("archived"));
        QCOMPARE(store.memories().size(), 1);
        QVERIFY(store.memories().first().toMap().value(QStringLiteral("id")).toString() != kept);
        // Using it again brings the repeat back as a question.
        store.restore(store.memories().first().toMap().value(QStringLiteral("id")).toString());
        settle(store);
        QCOMPARE(store.counts().value(QStringLiteral("current")).toInt(), 4);
    }

    void aDismissedRepeatIsNotAskedAgain()
    {
        MemoryManagerStore store;
        store.reload();
        QCOMPARE(store.attention().size(), 1);
        const QVariantMap asked = store.attention().first().toMap();
        store.dismiss(asked.value(QStringLiteral("id")).toString());
        settle(store);
        QVERIFY(store.errorMessage().isEmpty());
        if (!store.attention().isEmpty()) {
            // Says what is still asked, and what is recorded, so a failure on another machine can be read from its log.
            qWarning().noquote() << "asked:" << QJsonDocument(QJsonObject::fromVariantMap(asked)).toJson(QJsonDocument::Compact);
            qWarning().noquote() << "still asked:" << QJsonDocument(QJsonArray::fromVariantList(store.attention())).toJson(QJsonDocument::Compact);
            CoreDatabase database;
            database.open(m_databasePath);
            for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT id, library_id, kind, status, evidence, fingerprint FROM knowledge_librarian_findings")).all()) {
                qWarning().noquote() << "finding:" << QJsonDocument(QJsonObject::fromVariantMap(row)).toJson(QJsonDocument::Compact);
            }
        }
        QVERIFY(store.attention().isEmpty());
        QCOMPARE(store.counts().value(QStringLiteral("current")).toInt(), 4); // nothing changed

        // A new store (a restart) doesn't ask again either.
        MemoryManagerStore again;
        again.reload();
        QVERIFY(again.attention().isEmpty());
    }

    void formingControlsKeepConsentExplicit()
    {
        namespace MF = Memory::ModelFormation;
        MemoryManagerStore store;
        store.reload();
        QVariantMap formation = store.controls().value(QStringLiteral("formation")).toMap();
        QCOMPARE(formation.value(QStringLiteral("method")).toString(), QStringLiteral("static"));
        QCOMPARE(formation.value(QStringLiteral("where")).toString(), QStringLiteral("device"));
        // No model request yet: zero requests; tokens are known to be none.
        QCOMPARE(formation.value(QStringLiteral("usage")).toMap().value(QStringLiteral("requests")).toInt(), 0);

        store.setFormationMethod(QStringLiteral("every"));
        settle(store);
        QCOMPARE(MF::settings(m_core->reader()).strategy, MF::Strategy::local);

        // OpenAI without consent is refused, and nothing changes.
        store.setFormationModel(QStringLiteral("openai"), QStringLiteral("gpt-4.1-mini"), false);
        settle(store);
        QVERIFY(!store.errorMessage().isEmpty());
        QCOMPARE(store.controls().value(QStringLiteral("formation")).toMap().value(QStringLiteral("where")).toString(), QStringLiteral("device"));

        store.setFormationModel(QStringLiteral("openai"), QStringLiteral("gpt-4.1-mini"), true);
        settle(store);
        formation = store.controls().value(QStringLiteral("formation")).toMap();
        QCOMPARE(formation.value(QStringLiteral("where")).toString(), QStringLiteral("openai"));
        QVERIFY(formation.value(QStringLiteral("cloudConsented")).toBool());
        QCOMPARE(formation.value(QStringLiteral("strategy")).toString(), MF::Strategy::cloud);

        // Back on this computer: the consent ends with it.
        store.setFormationModel(QStringLiteral("device"), QString(), false);
        settle(store);
        formation = store.controls().value(QStringLiteral("formation")).toMap();
        QCOMPARE(formation.value(QStringLiteral("where")).toString(), QStringLiteral("device"));
        QVERIFY(!formation.value(QStringLiteral("cloudConsented")).toBool());
        QCOMPARE(formation.value(QStringLiteral("strategy")).toString(), MF::Strategy::local);

        // A request whose usage was never reported: tokens are unknown, not 0.
        bool written = false;
        m_core->write([](CoreDatabase &database) {
            if (MF::reserveRequest(database, MF::settings(database))) {
                MF::recordUsage(database, -1, -1);
            }
            return QVariant();
        }, this, [&written](const CoreResult &) { written = true; }, "test-usage");
        QTRY_VERIFY(written);
        store.reload();
        const QVariantMap usage = store.controls().value(QStringLiteral("formation")).toMap().value(QStringLiteral("usage")).toMap();
        QCOMPARE(usage.value(QStringLiteral("requests")).toInt(), 1);
        QVERIFY(!usage.value(QStringLiteral("inputTokens")).isValid() || usage.value(QStringLiteral("inputTokens")).isNull());
    }
};

QTEST_GUILESS_MAIN(MemoryManagerStoreTest)
#include "memory_manager_store_test.moc"
