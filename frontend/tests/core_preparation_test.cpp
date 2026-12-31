// Automatic Library preparation (PREPARATION.md): the acceptance journeys
// that can run without a provider. Paid work is never sent: semantic
// indexing and librarians are fakes counted through Preparation::Hooks, and
// spending goes through the real ledger.

#include "Core/Database/core_database.h"
#include "Core/Domains/Knowledge/knowledge_jobs.h"
#include "Core/Domains/Knowledge/knowledge_model.h"
#include "Core/Domains/Knowledge/librarian_policy.h"
#include "Core/Domains/Knowledge/librarian_scheduler.h"
#include "Core/Domains/Knowledge/librarian_store.h"
#include "Core/Domains/Knowledge/librarian_types.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Libraries/library_repository.h"
#include "Core/Domains/Preparation/preparation_service.h"
#include "Core/Domains/Preparation/preparation_store.h"
#include "Core/Domains/Spending/background_settings.h"
#include "Core/Domains/Spending/spending_ledger.h"
#include "Core/Domains/Spending/spending_pricing.h"
#include "Core/Support/core_values.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <memory>

using namespace CoreValues;

namespace
{
struct Calls
{
    QStringList enabled;
    QStringList synced;
    QStringList paused;
    QStringList resumed;
    QStringList cancelled;
    QStringList retried;
    QStringList wikiNoted;
    int wakes = 0;
};
}

class CorePreparationTest final : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_directory;
    QString m_databasePath;
    CoreDatabase m_database;
    std::shared_ptr<Calls> m_calls;
    std::unique_ptr<Preparation::PreparationService> m_service;

    QString makeLibrary(const QString &name, int files, const QByteArray &body = "Archivist prepares Libraries in the background.\n")
    {
        const QString root = m_directory.filePath(name + newId());
        QDir().mkpath(root);

        for (int index = 0; index < files; ++index) {
            writeFile(root, QStringLiteral("docs/note-%1.md").arg(index), "# Note " + QByteArray::number(index) + "\n\n" + body);
        }

        return LibraryRepository::createLibrary(m_database, {{QStringLiteral("rootPath"), root}, {QStringLiteral("name"), name}})
            .value(QStringLiteral("library"))
            .toMap()
            .value(QStringLiteral("id"))
            .toString();
    }

    static void writeFile(const QString &root, const QString &relativePath, const QByteArray &content)
    {
        const QString path = QDir(root).filePath(relativePath);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(content);
    }

    QString rootOf(const QString &libraryId)
    {
        return m_database.prepare(QStringLiteral("SELECT root_path FROM libraries WHERE id = ?1")).bind(1, libraryId).scalar().toString();
    }

    void saveSettings(const QVariantMap &changes)
    {
        const QVariantMap result = m_database.transaction([&]() { return BackgroundSettings::save(m_database, changes); });
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("error")).toString()));
    }

    void startService(const QString &destination = QStringLiteral("local"), const QString &model = QStringLiteral("nomic-embed-text"))
    {
        Preparation::Hooks hooks;
        hooks.embeddingDestination = destination;
        hooks.embeddingModel = model;
        const std::shared_ptr<Calls> calls = m_calls;
        hooks.enableSemantic = [calls](const QString &id) { calls->enabled.append(id); };
        hooks.syncSemantic = [calls](const QString &id) { calls->synced.append(id); };
        hooks.pauseSemantic = [calls](const QString &id) { calls->paused.append(id); };
        hooks.resumeSemantic = [calls](const QString &id) { calls->resumed.append(id); };
        hooks.cancelSemantic = [calls](const QString &id) { calls->cancelled.append(id); };
        hooks.retrySemantic = [calls](const QString &id) { calls->retried.append(id); };
        hooks.wikiSourcesChanged = [calls](const QString &id) { calls->wikiNoted.append(id); };
        hooks.wakeLibrarians = [calls]() { ++calls->wakes; };
        Preparation::ServicePolicy policy;
        policy.busyIntervalMs = 0;
        policy.idleIntervalMs = 40;
        policy.yieldIntervalMs = 40;
        m_service = std::make_unique<Preparation::PreparationService>(std::move(hooks), policy);
        QVERIFY(m_service->start(m_databasePath));
    }

    void stopService()
    {
        m_service.reset();
    }

    std::optional<Preparation::State> stateOf(const QString &libraryId)
    {
        return Preparation::state(m_database, libraryId);
    }

    // Is the State's field set? False while preparation has no row yet.
    bool isSet(const QString &libraryId, QString Preparation::State::*field)
    {
        const auto current = stateOf(libraryId);
        return current && !((*current).*field).isEmpty();
    }

    QString stageStatus(const QString &libraryId, const QString &stage)
    {
        for (const QVariant &value : m_service->library(libraryId).value(QStringLiteral("stages")).toList()) {
            if (value.toMap().value(QStringLiteral("id")).toString() == stage) {
                return value.toMap().value(QStringLiteral("status")).toString();
            }
        }

        return {};
    }

private slots:
    void init()
    {
        QVERIFY(m_directory.isValid());
        m_databasePath = m_directory.filePath(newId() + QStringLiteral(".db"));
        m_database.open(m_databasePath);
        m_database.runMigrations();
        m_calls = std::make_shared<Calls>();
    }

    void cleanup()
    {
        stopService();
        m_database.close();
    }

    // Journeys 1 and 3: a new Library is browsable at once, then prepared
    // in the background (catalog, keyword index, assessment, local semantic
    // indexing) without anyone opening it.
    void aNewLibraryPreparesItselfInTheBackground()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Notes"), 30);
        startService();

        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
        QCOMPARE(stateOf(libraryId)->origin, QStringLiteral("new"));
        QCOMPARE(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("pendingFiles")).toInt(), 0);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'background'")).scalar().toInt(), 30);
        // Each indexed step reached the semantic index and the Wiki.
        QVERIFY(m_calls->synced.contains(libraryId));
        QVERIFY(m_calls->wikiNoted.contains(libraryId));

        // A model on this computer costs nothing: semantic search goes on,
        // once.
        QTRY_COMPARE_WITH_TIMEOUT(m_calls->enabled, QStringList{libraryId}, 5000);
        // Not complete while semantic indexing is turned on but hasn't
        // reported (found by diagnose-preparation: the Library was marked
        // prepared before its embeddings started).
        QTest::qWait(300);
        QVERIFY(!isSet(libraryId, &Preparation::State::initialCompletedAt));
        m_service->noteSemanticStatus(libraryId, {{QStringLiteral("lifecycle"), QStringLiteral("running")}});
        QTest::qWait(150);
        QVERIFY(!isSet(libraryId, &Preparation::State::initialCompletedAt));
        m_service->noteSemanticStatus(libraryId, {{QStringLiteral("lifecycle"), QStringLiteral("completed")}});
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::initialCompletedAt), 5000);
        // The embeddings phase moved to maintenance.
        QCOMPARE(SpendingLedger::phaseFor(m_database, libraryId, SpendingLedger::Purpose::embeddings), SpendingLedger::Phase::maintenance);
        const QVariantMap assessment = stateOf(libraryId)->assessment;
        QCOMPARE(assessment.value(QStringLiteral("textFiles")).toInt(), 30);
        QVERIFY(assessment.value(QStringLiteral("tokensHigh")).toLongLong() >= assessment.value(QStringLiteral("tokensLow")).toLongLong());
        QVERIFY(assessment.value(QStringLiteral("embedding")).toMap().value(QStringLiteral("free")).toBool());

        const QVariantMap library = m_service->library(libraryId);
        QVERIFY(library.value(QStringLiteral("usable")).toBool());
        QVERIFY(library.value(QStringLiteral("searchable")).toBool());
        QCOMPARE(m_calls->enabled.size(), 1);
    }

    // Journey 13: no text goes to a cloud provider without approval;
    // existing Libraries keep what their person chose; the reusable policy
    // covers new Libraries only, unless the person says all.
    void cloudWorkNeedsTheReusableApproval()
    {
        const QString existing = makeLibrary(QStringLiteral("Existing"), 3);
        // As migration 44 would have recorded it.
        Preparation::ensureRows(m_database, QDateTime::currentDateTimeUtc());
        m_database.prepare(QStringLiteral("UPDATE library_preparation SET origin = 'existing' WHERE library_id = ?1")).bind(1, existing).run();
        const QString fresh = makeLibrary(QStringLiteral("Fresh"), 3);
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));

        QTRY_VERIFY_WITH_TIMEOUT(isSet(fresh, &Preparation::State::assessedAt) && isSet(existing, &Preparation::State::assessedAt), 10000);
        QTest::qWait(200);
        QVERIFY(m_calls->enabled.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(fresh, Preparation::Stage::semantic), QStringLiteral("needs-approval"), 3000);
        QCOMPARE(stageStatus(fresh, Preparation::Stage::librarian), QStringLiteral("needs-approval"));
        QVERIFY(!Preparation::initialPass(m_database, fresh));
        // Searchable with keywords meanwhile.
        QVERIFY(m_service->library(fresh).value(QStringLiteral("searchable")).toBool());
        // The estimate is there before anything is approved.
        QVERIFY(stateOf(fresh)->assessment.value(QStringLiteral("embedding")).toMap().value(QStringLiteral("usdHigh")).toDouble() > 0);

        // Approved for Libraries added from now on: "Fresh" was added
        // before, so neither is covered.
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("new")}}).value(QStringLiteral("ok")).toBool());
        QTest::qWait(300);
        QVERIFY(m_calls->enabled.isEmpty());

        const QString added = makeLibrary(QStringLiteral("Added"), 3);
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->enabled.contains(added), 10000);
        QVERIFY(!m_calls->enabled.contains(fresh));
        QVERIFY(!m_calls->enabled.contains(existing));
        // Librarian research waits for embeddings, then plans; consent is
        // recorded under the policy.
        QTest::qWait(200);
        QVERIFY(!Preparation::initialPass(m_database, added).has_value());
        m_service->noteSemanticStatus(added, {{QStringLiteral("lifecycle"), QStringLiteral("completed")}});
        QTRY_VERIFY_WITH_TIMEOUT(Preparation::initialPass(m_database, added).has_value(), 5000);
        QVERIFY(LibrarianStore::settings(m_database, added).consented());
        QVERIFY(!LibrarianStore::settings(m_database, existing).consented());

        // "All Libraries" reaches the others too.
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudScope"), QStringLiteral("all")}}).value(QStringLiteral("ok")).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->enabled.contains(fresh) && m_calls->enabled.contains(existing), 5000);
        // Conversation memories are never covered by the policy.
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM semantic_source_consents WHERE source_class = 'memories'")).scalar().toInt(), 0);
    }

    // A person who turned semantic search off keeps it off: the policy is
    // applied once per Library.
    void aPersonsChoiceIsNotOverridden()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Mine"), 2);
        startService();
        QTRY_COMPARE_WITH_TIMEOUT(m_calls->enabled.size(), 1, 10000);
        QVERIFY(isSet(libraryId, &Preparation::State::policyAppliedAt));
        stopService();

        // Restart: nothing is turned on again.
        startService();
        writeFile(rootOf(libraryId), QStringLiteral("docs/new.md"), "# New\n\nAnother note.\n");
        m_service->noteCatalogChanged(libraryId);
        QTRY_COMPARE_WITH_TIMEOUT(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("pendingFiles")).toInt(), 0, 5000);
        QTest::qWait(200);
        // Still the one call from before the restart.
        QCOMPARE(m_calls->enabled.size(), 1);
    }

    // Journeys 4 and 5: a person's pause survives a restart and is never
    // lifted by itself; keyword indexing continues where it stopped.
    void pauseSurvivesARestartAndWorkResumes()
    {
        saveSettings({{QStringLiteral("keywordFilesPerStep"), 1}});
        const QString libraryId = makeLibrary(QStringLiteral("Big"), 400);
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("indexedFiles")).toInt() >= 3, 10000);
        m_service->pause(libraryId);
        QCOMPARE(m_calls->paused, QStringList{libraryId});
        QTest::qWait(150);
        const int indexed = LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("indexedFiles")).toInt();
        QVERIFY(indexed < 400);
        stopService();

        startService();
        QTest::qWait(400);
        QVERIFY(stateOf(libraryId)->paused);
        QCOMPARE(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("indexedFiles")).toInt(), indexed);
        QCOMPARE(m_service->library(libraryId).value(QStringLiteral("status")).toString(), QStringLiteral("paused"));

        m_service->resume(libraryId);
        QCOMPARE(m_calls->resumed, QStringList{libraryId});
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
        // Nothing indexed twice: every document is the one made first.
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_documents WHERE library_id = ?1")).bind(1, libraryId).scalar().toInt(), 400);
    }

    // Journey 15: background keyword work waits while a chat streams.
    void backgroundWorkYieldsToAChat()
    {
        saveSettings({{QStringLiteral("keywordFilesPerStep"), 1}});
        const QString libraryId = makeLibrary(QStringLiteral("Yield"), 30);
        startService();
        m_service->setInteractiveBusy(true);
        // The catalog walk is allowed; indexing is not.
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::lastCatalogAt), 5000);
        QTest::qWait(150);
        const int during = LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("indexedFiles")).toInt();
        QTest::qWait(300);
        QCOMPARE(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("indexedFiles")).toInt(), during);
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::keyword), QStringLiteral("waiting-chat"), 2000);

        m_service->setInteractiveBusy(false);
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
    }

    // Journey 9: additions, edits, moves and deletions are indexed
    // incrementally; unchanged files are never processed again.
    void changesAreIndexedIncrementally()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Changes"), 10);
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
        const QString root = rootOf(libraryId);
        const QVariant before = m_database.prepare(QStringLiteral("SELECT MAX(updated_at) FROM library_documents WHERE library_id = ?1")).bind(1, libraryId).scalar();

        writeFile(root, QStringLiteral("docs/note-1.md"), "# Note 1\n\nRewritten with zeppelins.\n");
        writeFile(root, QStringLiteral("docs/added.md"), "# Added\n\nA new page about lighthouses.\n");
        QVERIFY(QFile::remove(QDir(root).filePath(QStringLiteral("docs/note-2.md"))));
        QVERIFY(QFile::rename(QDir(root).filePath(QStringLiteral("docs/note-3.md")), QDir(root).filePath(QStringLiteral("docs/moved.md"))));
        // The shown Library was scanned by LibraryStore; preparation is told.
        LibraryFiles::scan(m_database, libraryId, {.index = false});
        m_service->noteCatalogChanged(libraryId);

        QTRY_COMPARE_WITH_TIMEOUT(LibraryFiles::keywordProgress(m_database, libraryId).value(QStringLiteral("pendingFiles")).toInt(), 0, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'zeppelins'")).scalar().toInt(), 1, 5000);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_chunk_search MATCH 'lighthouses'")).scalar().toInt(), 1);
        // Only the edited, added and moved files were indexed again; the
        // deleted file and the moved file's old path were marked missing.
        // The other seven were not touched.
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_documents WHERE library_id = ?1 AND updated_at > ?2"))
                     .bind(1, libraryId)
                     .bind(2, before)
                     .scalar()
                     .toInt(),
                 5);
        QCOMPARE(m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_documents WHERE library_id = ?1 AND updated_at <= ?2"))
                     .bind(1, libraryId)
                     .bind(2, before)
                     .scalar()
                     .toInt(),
                 7);
    }

    // Journey 14: the initial research plan is bounded, persisted, waits
    // (not fails) at a spending limit, and completes when every step is done.
    void theInitialResearchPassIsBoundedAndResumable()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Research"), 4);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        Preparation::ensureRows(m_database, now);
        m_database.transaction([&]() { Preparation::enableLibrarians(m_database, libraryId); });
        QVERIFY(LibrarianStore::settings(m_database, libraryId).consented());

        QCOMPARE(Preparation::researchSubjects(4), 3);
        QCOMPARE(Preparation::researchSubjects(400), 10);
        QCOMPARE(Preparation::researchSubjects(100), 5);

        const QVariantMap plan = m_database.transaction([&]() { return Preparation::planInitialPass(m_database, libraryId, 4, now); });
        QCOMPARE(plan.value(QStringLiteral("stepsTotal")).toInt(), 3);
        // Planning twice keeps the first plan.
        QCOMPARE(m_database.transaction([&]() { return Preparation::planInitialPass(m_database, libraryId, 400, now); }).value(QStringLiteral("plan")).toList().at(1).toMap().value(QStringLiteral("maxTopics")).toInt(), 3);

        auto advance = [&]() { return m_database.transaction([&]() { return Preparation::advanceInitialPass(m_database, libraryId, now); }); };
        auto finishActiveRun = [&](const QString &errorCode = {}) {
            const QString runId = Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("runId")).toString();
            QVERIFY(!runId.isEmpty());
            for (const QVariant &job : KnowledgeJobs::runJobs(m_database, runId)) {
                KnowledgeJobs::update(m_database, job.toMap().value(QStringLiteral("id")).toString(), {
                    {QStringLiteral("status"), errorCode.isEmpty() ? QStringLiteral("completed") : QStringLiteral("failed")},
                    {QStringLiteral("errorCode"), errorCode.isEmpty() ? QVariant() : QVariant(errorCode)},
                    {QStringLiteral("errorMessage"), errorCode.isEmpty() ? QVariant() : QVariant(QStringLiteral("This Library's librarian allowance is spent."))},
                });
            }
            LibrarianStore::finishRun(m_database, runId, errorCode.isEmpty() ? Librarian::RunStatus::completed : Librarian::RunStatus::failed);
        };

        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::maintenance);
        const QString maintenanceRun = Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("runId")).toString();
        QCOMPARE(LibrarianStore::run(m_database, maintenanceRun)->value(QStringLiteral("trigger")).toString(), Librarian::Trigger::preparation);
        // Still running: nothing new starts.
        QVERIFY(advance().value(QStringLiteral("started")).toString().isEmpty());
        finishActiveRun();

        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        const QString researchRun = Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("runId")).toString();
        QCOMPARE(LibrarianStore::run(m_database, researchRun)->value(QStringLiteral("request")).toMap().value(QStringLiteral("maxTopics")).toInt(), 3);

        // The research run stopped at the allowance: the pass waits for a
        // person instead of failing.
        finishActiveRun(QStringLiteral("LIBRARIAN_SPENDING"));
        QVariantMap outcome = advance();
        QCOMPARE(outcome.value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));
        QCOMPARE(outcome.value(QStringLiteral("waitReason")).toString(), QStringLiteral("authorization"));
        QCOMPARE(Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("stepsDone")).toInt(), 1);
        // Waiting is stable across restarts (it is in the database).
        QCOMPARE(advance().value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));

        // "Approve more" retries the waiting step.
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        finishActiveRun();
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::verification);
        finishActiveRun();
        outcome = advance();
        QVERIFY(outcome.value(QStringLiteral("completed")).toBool());
        QCOMPARE(Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("stepsDone")).toInt(), 3);
    }

    // Preparation runs aren't held by the run and day call caps; the
    // spending ledger governs them, and refuses once the allowance is spent.
    void librarianCallsReserveTheirCostFirst()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Spend"), 1);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        saveSettings({{QStringLiteral("initialLibrarianUsd"), 0.05}});
        m_database.transaction([&]() { Preparation::enableLibrarians(m_database, libraryId); });
        LibrarianStore::updateSettings(m_database, libraryId, {{QStringLiteral("dailyCallBudget"), 1}, {QStringLiteral("maxCallsPerRun"), 1}});
        LibrarianPolicy::recordUsage(m_database, libraryId, {}, QStringLiteral("gpt-6.1-terra"), 10, 10, now);
        // A manual run is held by the day's call cap ...
        QCOMPARE(LibrarianPolicy::admitModelCall(m_database, libraryId, {}, 100, now).code, QStringLiteral("LIBRARIAN_DAILY_BUDGET"));
        // ... a preparation run is not.
        const QVariantMap run = m_database.transaction([&]() {
            return LibrarianRuns::startRun(m_database, libraryId, Librarian::Kind::maintenance, Librarian::Trigger::preparation, {});
        });
        QVERIFY(LibrarianPolicy::admitModelCall(m_database, libraryId, run.value(QStringLiteral("id")).toString(), 100, now).ok);

        Knowledge::ModelRequest request;
        request.model = QStringLiteral("gpt-6.1-terra");
        request.instructions = QStringLiteral("Write a page.");
        request.input = QString(4000, QLatin1Char('a'));
        request.maxOutputTokens = 3000;
        // gpt-6.1-terra: about 1000 + 3000 tokens -> ~$0.016 with the margin.
        const auto first = m_database.transaction([&]() { return LibrarianPolicy::reserveModelCall(m_database, libraryId, QStringLiteral("job-1"), request, now); });
        QVERIFY(first.admission.ok);
        const auto second = m_database.transaction([&]() { return LibrarianPolicy::reserveModelCall(m_database, libraryId, QStringLiteral("job-2"), request, now); });
        QVERIFY(second.admission.ok);
        const auto third = m_database.transaction([&]() { return LibrarianPolicy::reserveModelCall(m_database, libraryId, QStringLiteral("job-3"), request, now); });
        const auto fourth = m_database.transaction([&]() { return LibrarianPolicy::reserveModelCall(m_database, libraryId, QStringLiteral("job-4"), request, now); });
        QVERIFY(!third.admission.ok || !fourth.admission.ok);
        QCOMPARE((!fourth.admission.ok ? fourth : third).admission.code, QStringLiteral("LIBRARIAN_SPENDING"));
        const SpendingLedger::Budget budget = SpendingLedger::budget(m_database, BackgroundSettings::load(m_database), libraryId,
                                                                      SpendingLedger::Purpose::librarian, SpendingLedger::Phase::initial, now);
        QVERIFY(budget.spentUsd() <= 0.05 + 1e-9);
    }

    // Journey 12: concurrent workers on their own connections can't
    // reserve past an allowance together.
    void concurrentReservationsNeverExceedTheAllowance()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Race"), 1);
        saveSettings({{QStringLiteral("initialEmbeddingsUsd"), 0.01}});
        std::atomic<int> granted = 0;
        auto worker = [&]() {
            CoreDatabase database;
            database.open(m_databasePath);
            for (int index = 0; index < 60; ++index) {
                SpendingLedger::Request request;
                request.libraryId = libraryId;
                request.purpose = SpendingLedger::Purpose::embeddings;
                request.destination = QStringLiteral("openai");
                request.model = QStringLiteral("text-embedding-3-small");
                request.price = Spending::embeddingPrice(request.destination, request.model);
                request.inputTokens = 4000; // $0.00008 each, $0.0001 with the margin
                const auto decision = database.transaction([&]() { return SpendingLedger::reserve(database, request, QDateTime::currentDateTimeUtc()); });
                granted += decision.ok ? 1 : 0;
            }
            database.close();
        };
        std::unique_ptr<QThread> one(QThread::create(worker));
        std::unique_ptr<QThread> two(QThread::create(worker));
        one->start();
        two->start();
        QVERIFY(one->wait(30000));
        QVERIFY(two->wait(30000));
        const SpendingLedger::Budget budget = SpendingLedger::budget(m_database, BackgroundSettings::load(m_database), libraryId,
                                                                      SpendingLedger::Purpose::embeddings, SpendingLedger::Phase::initial, QDateTime::currentDateTimeUtc());
        QVERIFY2(budget.spentUsd() <= 0.01 + 1e-9, qPrintable(QString::number(budget.spentUsd(), 'f', 6)));
        QCOMPARE(granted.load(), 100);
    }

    // Journey 10 and performance: a large Library is cataloged in one walk
    // and indexed in bounded steps; one step stays short so a pause or a
    // chat never waits long.
    void largeLibrariesStayResponsive()
    {
        try {
            largeLibrary();
        } catch (const std::exception &error) {
            QFAIL(error.what());
        }
    }

private:
    void largeLibrary()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Large"), 2000, QByteArray("Paragraph about indexing.\n").repeated(20));
        QElapsedTimer timer;
        timer.start();
        LibraryFiles::scan(m_database, libraryId, {.index = false});
        const qint64 catalogMs = timer.elapsed();
        qint64 slowestStep = 0;
        int steps = 0;

        for (;;) {
            timer.restart();
            const QVariantMap step = LibraryFiles::indexPending(m_database, libraryId, 100);
            slowestStep = std::max(slowestStep, timer.elapsed());
            ++steps;
            if (step.value(QStringLiteral("remaining")).toInt() == 0) {
                break;
            }
        }

        timer.restart();
        const QVariantMap assessment = m_database.transaction([&]() {
            return Preparation::assess(m_database, libraryId, QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"), QDateTime::currentDateTimeUtc());
        });
        const qint64 assessMs = timer.elapsed();
        qInfo().noquote() << QStringLiteral("PERF 2000 files: catalog %1 ms, %2 keyword steps, slowest %3 ms, assessment %4 ms, tokens %5-%6, $%7-$%8")
                                 .arg(catalogMs)
                                 .arg(steps)
                                 .arg(slowestStep)
                                 .arg(assessMs)
                                 .arg(assessment.value(QStringLiteral("tokensLow")).toLongLong())
                                 .arg(assessment.value(QStringLiteral("tokensHigh")).toLongLong())
                                 .arg(assessment.value(QStringLiteral("embedding")).toMap().value(QStringLiteral("usdLow")).toDouble(), 0, 'f', 4)
                                 .arg(assessment.value(QStringLiteral("embedding")).toMap().value(QStringLiteral("usdHigh")).toDouble(), 0, 'f', 4);
        QCOMPARE(steps, 20);
        QCOMPARE(assessment.value(QStringLiteral("textFiles")).toInt(), 2000);
        // Generous bounds for a debug build on a shared machine.
        QVERIFY2(slowestStep < 5000, qPrintable(QString::number(slowestStep)));
    }
};

QTEST_GUILESS_MAIN(CorePreparationTest)

#include "core_preparation_test.moc"
