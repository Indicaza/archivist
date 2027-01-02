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
#include "Core/Domains/Retrieval/embedding_config.h"
#include "Core/Domains/Retrieval/embedding_index.h"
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
    QStringList disabled;
    QStringList cancelledRuns;
    QStringList refused;
    bool holdEnables = false;
    QList<std::function<void()>> held;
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
        // Like SemanticIndexService::enableAuthorized: turning a Library on
        // records consent for its files and Wiki text at the destination,
        // if the authorizer agrees in the same transaction. With
        // holdEnables, the request waits until the test releases it.
        hooks.enableSemantic = [calls, path = m_databasePath, destination](const QString &id, Preparation::Hooks::Authorizer authorized) {
            auto run = [calls, path, destination, id, authorized]() {
                CoreDatabase database;
                database.open(path);
                const bool granted = database.transaction([&]() {
                    if (authorized && !authorized(database, destination)) {
                        return false;
                    }
                    EmbeddingIndex::setLibraryEnabled(database, id, true, destination);
                    return true;
                });
                database.close();
                if (granted) {
                    calls->enabled.append(id);
                } else {
                    calls->refused.append(id);
                }
            };
            if (calls->holdEnables) {
                calls->held.append(run);
            } else {
                run();
            }
        };
        hooks.disableSemantic = [calls](const QString &id) { calls->disabled.append(id); };
        hooks.cancelLibrarianRun = [calls](const QString &runId) { calls->cancelledRuns.append(runId); };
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
        // Each indexed step reached the semantic index and the Wiki. The
        // worker signals that across threads just before it marks the pass
        // complete, so the calls can land a moment after the state does.
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->synced.contains(libraryId), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->wikiNoted.contains(libraryId), 5000);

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

    // Daily-driver sprint: a file added or edited while Archivist was closed
    // waited up to ten minutes (the catalog interval) after the next start,
    // and only the shown Library was scanned sooner.
    void whatChangedWhileClosedIsFoundAtStart()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Closed"), 5);
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
        stopService();

        writeFile(rootOf(libraryId), QStringLiteral("docs/while-closed.md"), "# While closed\n\nThe zephyrine lantern.\n");
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_files WHERE library_id = ?1 AND relative_path = 'docs/while-closed.md'"))
                    .bind(1, libraryId)
                    .scalar()
                    .toInt()
                == 1,
            5000
        );
        QTRY_VERIFY_WITH_TIMEOUT(
            m_database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_chunk_search WHERE library_id = ?1 AND library_chunk_search MATCH 'zephyrine'"))
                    .bind(1, libraryId)
                    .scalar()
                    .toInt()
                >= 1,
            10000
        );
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

    // Audit of 83c845b, critical: withdrawing the reusable approval left the
    // consent it had given in place, so embeddings and librarian calls went
    // on. Now everything the approval turned on is taken back at once
    // (queued work and work after a restart included), what a person chose
    // for a Library themselves is kept, and approving again resumes.
    void withdrawingApprovalTakesBackWhatItGranted()
    {
        const QString mine = makeLibrary(QStringLiteral("Mine"), 2);
        Preparation::ensureRows(m_database, QDateTime::currentDateTimeUtc());
        m_database.prepare(QStringLiteral("UPDATE library_preparation SET origin = 'existing' WHERE library_id = ?1")).bind(1, mine).run();
        // A person's own consent, before any approval.
        m_database.transaction([&]() {
            EmbeddingIndex::setLibraryEnabled(m_database, mine, true, QStringLiteral("openai"));
            LibrarianStore::updateSettings(m_database, mine, {{QStringLiteral("enabled"), true}});
            LibrarianStore::setConsent(m_database, mine, true);
        });
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("new")}});
        // SQLite stamps the Library and Qt the approval; their clocks can be
        // a millisecond apart, which would make "Added" older than it.
        QTest::qWait(20);
        const QString added = makeLibrary(QStringLiteral("Added"), 3);
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));

        QTRY_VERIFY2_WITH_TIMEOUT(m_calls->enabled.contains(added),
                                  qPrintable(QStringLiteral("created %1, approved %2, policy %3").arg(stateOf(added)->createdAt,
                                      BackgroundSettings::load(m_database).cloudApprovedAt,
                                      QString::fromUtf8(QJsonDocument::fromVariant(m_service->library(added).value(QStringLiteral("policy"))).toJson(QJsonDocument::Compact)))),
                                  10000);
        QTRY_COMPARE_WITH_TIMEOUT(stateOf(added)->cloudEmbeddingsDestination, QStringLiteral("openai"), 5000);
        QVERIFY(EmbeddingIndex::hasConsent(m_database, added, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        m_service->noteSemanticStatus(added, {{QStringLiteral("lifecycle"), QStringLiteral("completed")}});
        // The research pass starts its first run under the approval.
        QTRY_VERIFY_WITH_TIMEOUT(!Preparation::initialPass(m_database, added).value_or(QVariantMap()).value(QStringLiteral("runId")).toString().isEmpty(), 5000);
        const QString runId = Preparation::initialPass(m_database, added)->value(QStringLiteral("runId")).toString();
        QVERIFY(stateOf(added)->cloudLibrarian);
        QVERIFY(LibrarianStore::settings(m_database, added).consented());
        QVERIFY(!stateOf(mine)->cloudLibrarian);
        QVERIFY(stateOf(mine)->cloudEmbeddingsDestination.isEmpty());

        const QVariantMap saved = m_service->saveSettings({{QStringLiteral("cloudApproved"), false}});
        QVERIFY(saved.value(QStringLiteral("ok")).toBool());

        // Consent the approval gave is gone, in the database.
        QVERIFY(!EmbeddingIndex::hasConsent(m_database, added, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        QVERIFY(!EmbeddingIndex::hasConsent(m_database, added, EmbeddingIndex::SourceClass::wiki, QStringLiteral("openai")));
        QVERIFY(!EmbeddingIndex::isLibraryEnabled(m_database, added));
        QVERIFY(!LibrarianStore::settings(m_database, added).consented());
        // So nothing queued can send its text, now or after a restart.
        Retrieval::EmbeddingConfig cloud;
        cloud.destination = QStringLiteral("openai");
        QVERIFY(EmbeddingIndex::pendingLibraryChunks(m_database, added, cloud, 50).isEmpty());
        QCOMPARE(LibrarianPolicy::admitModelCall(m_database, added, {}, 100, QDateTime::currentDateTimeUtc()).code, QStringLiteral("LIBRARIAN_NO_CONSENT"));
        // What was in flight is stopped.
        QCOMPARE(m_calls->disabled, QStringList{added});
        QVERIFY(m_calls->cancelledRuns.contains(runId));
        QCOMPARE(LibrarianStore::run(m_database, runId)->value(QStringLiteral("status")).toString(), Librarian::RunStatus::cancelled);
        for (const QVariant &job : KnowledgeJobs::runJobs(m_database, runId)) {
            QCOMPARE(job.toMap().value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));
        }
        // The research pass waits for approval; it isn't complete.
        QCOMPARE(Preparation::initialPass(m_database, added)->value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));
        QCOMPARE(Preparation::initialPass(m_database, added)->value(QStringLiteral("waitReason")).toString(), QStringLiteral("approval"));
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(added, Preparation::Stage::librarian), QStringLiteral("needs-approval"), 3000);

        // A person's own choice is untouched.
        QVERIFY(EmbeddingIndex::hasConsent(m_database, mine, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        QVERIFY(EmbeddingIndex::isLibraryEnabled(m_database, mine));
        QVERIFY(LibrarianStore::settings(m_database, mine).consented());

        // After a restart nothing turns back on by itself.
        stopService();
        m_calls->enabled.clear();
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));
        QTest::qWait(500);
        QVERIFY(m_calls->enabled.isEmpty());
        QVERIFY(!LibrarianStore::settings(m_database, added).consented());

        // Approving again is a new decision: for new Libraries it covers
        // those added from now on, so this one stays off ...
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudApproved"), true}}).value(QStringLiteral("ok")).toBool());
        QTest::qWait(400);
        QVERIFY(m_calls->enabled.isEmpty());
        // ... and for every Library it resumes both.
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudScope"), QStringLiteral("all")}}).value(QStringLiteral("ok")).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->enabled.contains(added), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(LibrarianStore::settings(m_database, added).consented(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(Preparation::initialPass(m_database, added)->value(QStringLiteral("status")).toString() != QStringLiteral("waiting"), 5000);
    }

    // Turning off one purpose, or narrowing the scope, withdraws only what
    // the settings no longer cover.
    void narrowingTheApprovalWithdrawsOnlyWhatItNoLongerCovers()
    {
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("all")}});
        const QString libraryId = makeLibrary(QStringLiteral("Scoped"), 2);
        Preparation::ensureRows(m_database, QDateTime::currentDateTimeUtc());
        m_database.prepare(QStringLiteral("UPDATE library_preparation SET origin = 'existing' WHERE library_id = ?1")).bind(1, libraryId).run();
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->enabled.contains(libraryId), 10000);

        // Librarians off: embeddings stay.
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudLibrarian"), false}}).value(QStringLiteral("ok")).toBool());
        QVERIFY(EmbeddingIndex::hasConsent(m_database, libraryId, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        QVERIFY(m_calls->disabled.isEmpty());

        // New Libraries only: this one existed before, so it loses it.
        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudScope"), QStringLiteral("new")}}).value(QStringLiteral("ok")).toBool());
        QVERIFY(!EmbeddingIndex::hasConsent(m_database, libraryId, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        QCOMPARE(m_calls->disabled, QStringList{libraryId});
    }

    // Audit of 4f165f2: preparation decided on settings it had read
    // earlier, and the semantic index wrote consent later on its own
    // thread, so an approval withdrawn in between was granted again.
    // Every automatic grant is now decided on the stored settings inside
    // the transaction that writes it.
    void aWithdrawalWhileAGrantIsQueuedIsNeverUndone()
    {
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("all")}});
        const QString libraryId = makeLibrary(QStringLiteral("Racing"), 3);
        m_calls->holdEnables = true;
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));
        // Preparation decided and asked the semantic index; it hasn't run yet.
        QTRY_COMPARE_WITH_TIMEOUT(m_calls->held.size(), 1, 10000);
        QCOMPARE(stateOf(libraryId)->cloudEmbeddingsDestination, QStringLiteral("openai"));

        QVERIFY(m_service->saveSettings({{QStringLiteral("cloudApproved"), false}}).value(QStringLiteral("ok")).toBool());
        m_calls->held.takeFirst()();
        QCOMPARE(m_calls->refused, QStringList{libraryId});
        QVERIFY(m_calls->enabled.isEmpty());
        QVERIFY(!EmbeddingIndex::hasConsent(m_database, libraryId, EmbeddingIndex::SourceClass::files, QStringLiteral("openai")));
        QVERIFY(!EmbeddingIndex::isLibraryEnabled(m_database, libraryId));
        QTest::qWait(300);
        QVERIFY(m_calls->held.isEmpty());
        QVERIFY(!LibrarianStore::settings(m_database, libraryId).consented());
    }

    // The same, one level down: grants refused when the stored settings no
    // longer cover them, whatever a stale copy says.
    void automaticGrantsUseTheStoredApproval()
    {
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("all")}});
        const QString libraryId = makeLibrary(QStringLiteral("Stale"), 2);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        Preparation::ensureRows(m_database, now);
        const BackgroundSettings::Settings stale = BackgroundSettings::load(m_database);
        QVERIFY(Preparation::policyFor(*stateOf(libraryId), stale, QStringLiteral("openai")).value(QStringLiteral("librarian")).toBool());

        saveSettings({{QStringLiteral("cloudApproved"), false}});
        m_database.transaction([&]() {
            QVERIFY(!Preparation::grantLibrariansIfCovered(m_database, libraryId, QStringLiteral("openai")));
            QVERIFY(!Preparation::grantEmbeddingsIfCovered(m_database, libraryId, QStringLiteral("openai"), now));
        });
        QVERIFY(!Preparation::semanticGrantAllowed(m_database, libraryId, QStringLiteral("openai")));
        QVERIFY(!LibrarianStore::settings(m_database, libraryId).consented());
        QVERIFY(!stateOf(libraryId)->cloudLibrarian);
        QVERIFY(stateOf(libraryId)->cloudEmbeddingsDestination.isEmpty());
        QVERIFY(!LibrarianPolicy::admitModelCall(m_database, libraryId, {}, 10, now).ok);

        // Approved again: granted, and recorded as the approval's.
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("all")}});
        m_database.transaction([&]() {
            QVERIFY(Preparation::grantLibrariansIfCovered(m_database, libraryId, QStringLiteral("openai")));
            QVERIFY(Preparation::grantEmbeddingsIfCovered(m_database, libraryId, QStringLiteral("openai"), now));
        });
        QVERIFY(Preparation::semanticGrantAllowed(m_database, libraryId, QStringLiteral("openai")));
        QVERIFY(stateOf(libraryId)->cloudLibrarian);
        // A different destination than the one recorded is not.
        QVERIFY(!Preparation::semanticGrantAllowed(m_database, libraryId, QStringLiteral("other-cloud")));
    }

    // Found checking the audit in the app: when a step's run ended and the
    // pass started waiting, the Library wasn't published again, so
    // Background Activity showed "Running" for a pass that waited for a key.
    void aPassThatStartsWaitingIsShownWaiting()
    {
        saveSettings({{QStringLiteral("cloudApproved"), true}, {QStringLiteral("cloudScope"), QStringLiteral("all")}});
        const QString libraryId = makeLibrary(QStringLiteral("Keyless"), 3);
        startService(QStringLiteral("openai"), QStringLiteral("text-embedding-3-small"));
        QTRY_VERIFY_WITH_TIMEOUT(m_calls->enabled.contains(libraryId), 10000);
        m_service->noteSemanticStatus(libraryId, {{QStringLiteral("lifecycle"), QStringLiteral("completed")}});
        QTRY_VERIFY_WITH_TIMEOUT(!Preparation::initialPass(m_database, libraryId).value_or(QVariantMap()).value(QStringLiteral("runId")).toString().isEmpty(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::librarian), QStringLiteral("running"), 3000);

        const QString runId = Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("runId")).toString();
        m_database.transaction([&]() {
            for (const QVariant &job : KnowledgeJobs::runJobs(m_database, runId)) {
                KnowledgeJobs::update(m_database, job.toMap().value(QStringLiteral("id")).toString(), {
                    {QStringLiteral("status"), QStringLiteral("failed")},
                    {QStringLiteral("errorCode"), QStringLiteral("not-configured")},
                    {QStringLiteral("errorMessage"), QStringLiteral("Add an OpenAI API key.")},
                });
            }
            LibrarianStore::settleRun(m_database, runId);
        });
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::librarian), QStringLiteral("needs-credential"), 5000);
        QCOMPARE(Preparation::initialPass(m_database, libraryId)->value(QStringLiteral("stepsDone")).toInt(), 0);
    }

    // Audit of 83c845b: preparation listed archived Libraries, which the
    // scanner refuses, so each showed as a failed folder walk.
    void archivedLibrariesAreLeftOutUntilRestored()
    {
        const QString kept = makeLibrary(QStringLiteral("Kept"), 2);
        const QString archived = makeLibrary(QStringLiteral("Archived"), 2);
        LibraryRepository::archiveLibrary(m_database, archived);
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(isSet(kept, &Preparation::State::keywordCompletedAt), 10000);
        QTest::qWait(300);
        auto listed = [&](const QString &id) {
            for (const QVariant &library : m_service->overview().value(QStringLiteral("libraries")).toList()) {
                if (library.toMap().value(QStringLiteral("libraryId")).toString() == id) {
                    return true;
                }
            }
            return false;
        };
        QVERIFY(listed(kept));
        QVERIFY(!listed(archived));
        QVERIFY(!m_service->library(archived).value(QStringLiteral("stages")).isValid());
        QVERIFY(!Preparation::state(m_database, archived)->lastError.contains(QStringLiteral("Archived")));
        QVERIFY(Preparation::state(m_database, archived)->lastCatalogAt.isEmpty());

        // Restored, it is prepared; archived again, it leaves the list.
        LibraryRepository::restoreLibrary(m_database, archived);
        m_service->noteCatalogChanged(archived);
        QTRY_VERIFY_WITH_TIMEOUT(isSet(archived, &Preparation::State::keywordCompletedAt), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(listed(archived), 3000);
        LibraryRepository::archiveLibrary(m_database, archived);
        m_service->noteCatalogChanged(kept);
        QTRY_VERIFY_WITH_TIMEOUT(!listed(archived), 5000);
        QVERIFY(listed(kept));
    }

    // Audit of 83c845b, high: a Library whose keyword indexing failed, or
    // some of whose files couldn't be read, was reported "Ready".
    void failedKeywordIndexingIsNeverReportedReady()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Unreadable"), 3);
        writeFile(rootOf(libraryId), QStringLiteral("docs/binary.md"), QByteArray("# Title\n\0\0\0 not text", 24));
        startService();
        QTRY_VERIFY_WITH_TIMEOUT(isSet(libraryId, &Preparation::State::keywordCompletedAt), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::keyword), QStringLiteral("partial"), 3000);
        QVariantMap library = m_service->library(libraryId);
        QCOMPARE(library.value(QStringLiteral("unreadableFiles")).toInt(), 1);
        QVERIFY2(library.value(QStringLiteral("headline")).toString().contains(QStringLiteral("1 file couldn't be read")),
                 qPrintable(library.value(QStringLiteral("headline")).toString()));
        // The rest is searchable.
        QVERIFY(library.value(QStringLiteral("searchable")).toBool());

        // Keyword indexing that stopped: failed, not searchable, and it
        // needs a person, whatever else is done.
        m_database.transaction([&]() { Preparation::setKeywordError(m_database, libraryId, QStringLiteral("Keyword indexing stopped: disk I/O error"), QDateTime::currentDateTimeUtc()); });
        m_service->saveSettings({}); // publishes every Library again
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::keyword), QStringLiteral("failed"), 3000);
        library = m_service->library(libraryId);
        QVERIFY(!library.value(QStringLiteral("searchable")).toBool());
        QVERIFY2(!library.value(QStringLiteral("headline")).toString().startsWith(QStringLiteral("Ready")), qPrintable(library.value(QStringLiteral("headline")).toString()));
        QVERIFY(!library.value(QStringLiteral("attention")).toList().isEmpty());
        // The folder walk itself is fine.
        QCOMPARE(stageStatus(libraryId, Preparation::Stage::catalog), QStringLiteral("completed"));

        // Retry clears it and indexing carries on.
        m_service->retry(libraryId);
        QTRY_COMPARE_WITH_TIMEOUT(stageStatus(libraryId, Preparation::Stage::keyword), QStringLiteral("partial"), 5000);
    }

    // Audit of 83c845b, high: a failed research step counted toward a
    // completed pass, and so did a step whose research was refused (no
    // consent, provider backoff, a daily cap). Only a completed run counts.
    void aFailedOrSkippedResearchStepIsNotCountedDone()
    {
        const QString libraryId = makeLibrary(QStringLiteral("Truthful"), 4);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        Preparation::ensureRows(m_database, now);
        m_database.transaction([&]() {
            Preparation::enableLibrarians(m_database, libraryId);
            Preparation::planInitialPass(m_database, libraryId, 4, now);
        });
        auto advance = [&]() { return m_database.transaction([&]() { return Preparation::advanceInitialPass(m_database, libraryId, now); }); };
        auto pass = [&]() { return *Preparation::initialPass(m_database, libraryId); };
        // Ends the active run's jobs: failed with `errorCode`, or completed
        // with `skipped` as the model check it skipped.
        auto finish = [&](const QString &errorCode, const QString &skipped = {}) {
            const QString runId = pass().value(QStringLiteral("runId")).toString();
            QVERIFY(!runId.isEmpty());
            for (const QVariant &job : KnowledgeJobs::runJobs(m_database, runId)) {
                QVariantMap fields{{QStringLiteral("status"), errorCode.isEmpty() ? QStringLiteral("completed") : QStringLiteral("failed")}};
                if (!errorCode.isEmpty()) {
                    fields.insert(QStringLiteral("errorCode"), errorCode);
                    fields.insert(QStringLiteral("errorMessage"), QStringLiteral("OpenAI returned an error."));
                }
                if (!skipped.isEmpty()) {
                    fields.insert(QStringLiteral("result"), QVariantMap{{QStringLiteral("modelSkipped"), skipped}, {QStringLiteral("reason"), QStringLiteral("Skipped.")}});
                }
                KnowledgeJobs::update(m_database, job.toMap().value(QStringLiteral("id")).toString(), fields);
            }
            m_database.transaction([&]() { LibrarianStore::settleRun(m_database, runId); });
        };

        // A failed run: one automatic retry, then it waits for a person.
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::maintenance);
        finish(QStringLiteral("openai-server"));
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("retry"));
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 0);
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now, false); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::maintenance);
        finish(QStringLiteral("openai-server"));
        QVariantMap outcome = advance();
        QCOMPARE(outcome.value(QStringLiteral("waitReason")).toString(), QStringLiteral("failed"));
        QVERIFY(!outcome.value(QStringLiteral("completed")).toBool());
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 0);
        QCOMPARE(pass().value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));
        // Stable until a person retries.
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("failed"));

        // A person's Retry: it runs and completes.
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::maintenance);
        finish({});
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 1);

        // Research "completed" without doing its research: not done.
        finish({}, QStringLiteral("LIBRARIAN_NO_CONSENT"));
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("approval"));
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        finish({}, QStringLiteral("LIBRARIAN_BACKOFF"));
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("retry"));
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now, false); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        finish(QStringLiteral("LIBRARIAN_DAILY_BUDGET"));
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("budget"));
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 1);

        // A run that "completed" because its survey did, while the
        // investigations it queued failed: not done (Zach's profile: every
        // pass showed 3 of 3 with no key and no calls).
        auto completeRunAnyway = [&](const QString &runId) {
            m_database.prepare(QStringLiteral("UPDATE knowledge_librarian_runs SET status = 'completed' WHERE id = ?1")).bind(1, runId).run();
        };
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        QString researchRun = pass().value(QStringLiteral("runId")).toString();
        finish(QStringLiteral("network"));
        completeRunAnyway(researchRun);
        outcome = advance();
        QCOMPARE(outcome.value(QStringLiteral("waitReason")).toString(), QStringLiteral("retry"));
        QVERIFY(pass().value(QStringLiteral("message")).toString().contains(QStringLiteral("failed")));
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 1);
        // No OpenAI key: it waits for one, as a key, not a failure.
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        finish(QStringLiteral("not-configured"));
        QCOMPARE(advance().value(QStringLiteral("waitReason")).toString(), QStringLiteral("credential"));
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 1);
        // Nothing in the Library to say about a topic is an answer.
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::research);
        researchRun = pass().value(QStringLiteral("runId")).toString();
        finish(QStringLiteral("WIKI_NO_EVIDENCE"));
        completeRunAnyway(researchRun);
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::verification);
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 2);
        finish({});
        QVERIFY(advance().value(QStringLiteral("completed")).toBool());
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 3);

        // A pass an earlier version completed although a step's run had a
        // failed job is reopened at start, and only that step runs again.
        const QVariantList plan = pass().value(QStringLiteral("plan")).toList();
        const QString verificationRun = plan.at(2).toMap().value(QStringLiteral("runId")).toString();
        m_database.prepare(QStringLiteral("UPDATE knowledge_jobs SET status = 'failed', error_code = 'network' WHERE run_id = ?1")).bind(1, verificationRun).run();
        QCOMPARE(m_database.transaction([&]() { return Preparation::reopenMiscountedPasses(m_database, now); }), 1);
        QCOMPARE(pass().value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));
        QCOMPARE(pass().value(QStringLiteral("stepsDone")).toInt(), 2);
        QCOMPARE(m_database.transaction([&]() { return Preparation::reopenMiscountedPasses(m_database, now); }), 0);
        m_database.transaction([&]() { Preparation::retryInitialPass(m_database, libraryId, now, false); });
        QCOMPARE(advance().value(QStringLiteral("started")).toString(), Librarian::Kind::verification);
        finish({});
        QVERIFY(advance().value(QStringLiteral("completed")).toBool());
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
