#include "preparation_store.h"

#include "Core/Domains/Knowledge/knowledge_jobs.h"
#include "Core/Domains/Knowledge/librarian_scheduler.h"
#include "Core/Domains/Knowledge/librarian_store.h"
#include "Core/Domains/Knowledge/librarian_types.h"
#include "Core/Domains/Libraries/library_files.h"
#include "Core/Domains/Retrieval/embedding_index.h"
#include "Core/Domains/Observatory/live_events.h"
#include "Core/Domains/Spending/spending_ledger.h"
#include "Core/Domains/Spending/spending_pricing.h"
#include "Core/Support/js_compat.h"
#include "Core/Support/json_values.h"
#include "Core/core_error.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace Preparation
{
namespace
{
QString iso(const QDateTime &now)
{
    return JsCompat::isoTimestamp(now);
}

QVariant nullable(const QString &value)
{
    return value.isEmpty() ? QVariant() : QVariant(value);
}

QVariantMap parseObject(const QVariant &value)
{
    return QJsonDocument::fromJson(value.toString().toUtf8()).object().toVariantMap();
}

QVariantList parseArray(const QVariant &value)
{
    return QJsonDocument::fromJson(value.toString().toUtf8()).array().toVariantList();
}

QString json(const QVariantMap &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(value)).toJson(QJsonDocument::Compact));
}

QString json(const QVariantList &value)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(value)).toJson(QJsonDocument::Compact));
}

void touch(CoreDatabase &database, const QString &libraryId, const QString &assignments, const QVariantList &values, const QDateTime &now)
{
    SqliteStatement statement = database.prepare(QStringLiteral("UPDATE library_preparation SET %1, updated_at = ?1 WHERE library_id = ?2").arg(assignments));
    statement.bind(1, iso(now));
    statement.bind(2, libraryId);

    for (int index = 0; index < values.size(); ++index) {
        statement.bind(index + 3, values.at(index));
    }

    statement.run();
}

// The model research investigations use, and what one costs at most:
// evidence and instructions in, the whole output allowance out.
constexpr qint64 investigationInputTokens = 9000;
constexpr qint64 investigationOutputTokens = 8000;
}

QVariantMap State::toVariant() const
{
    return {
        {QStringLiteral("libraryId"), libraryId},
        {QStringLiteral("name"), name},
        {QStringLiteral("origin"), origin},
        {QStringLiteral("createdAt"), createdAt},
        {QStringLiteral("paused"), paused},
        {QStringLiteral("pausedAt"), nullable(pausedAt)},
        {QStringLiteral("assessment"), assessment},
        {QStringLiteral("assessedAt"), nullable(assessedAt)},
        {QStringLiteral("initialStartedAt"), nullable(initialStartedAt)},
        {QStringLiteral("initialCompletedAt"), nullable(initialCompletedAt)},
        {QStringLiteral("keywordCompletedAt"), nullable(keywordCompletedAt)},
        {QStringLiteral("lastCatalogAt"), nullable(lastCatalogAt)},
        {QStringLiteral("policyAppliedAt"), nullable(policyAppliedAt)},
        {QStringLiteral("lastError"), nullable(lastError)},
        {QStringLiteral("keywordError"), nullable(keywordError)},
        {QStringLiteral("cloudEmbeddingsDestination"), nullable(cloudEmbeddingsDestination)},
        {QStringLiteral("cloudLibrarian"), cloudLibrarian},
    };
}

QStringList ensureRows(CoreDatabase &database, const QDateTime &now)
{
    database.prepare(QStringLiteral(
                         "INSERT INTO library_preparation (library_id, origin, initial_started_at, created_at, updated_at) "
                         "SELECT id, 'new', ?1, ?1, ?1 FROM libraries WHERE id NOT IN (SELECT library_id FROM library_preparation)"))
        .bind(1, iso(now))
        .run();
    QStringList ids;

    // An archived Library can't be scanned, so it isn't prepared (or shown)
    // until it is restored. Its row stays, with its origin.
    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT id FROM libraries WHERE archived_at IS NULL ORDER BY created_at ASC, id ASC")).all()) {
        ids.append(row.value(QStringLiteral("id")).toString());
    }

    return ids;
}

std::optional<State> state(CoreDatabase &database, const QString &libraryId)
{
    const auto row = database
                         .prepare(QStringLiteral(
                             "SELECT l.id, l.name, l.root_path AS rootPath, l.created_at AS createdAt, p.origin, p.paused, p.paused_at AS pausedAt, "
                             "p.assessment, p.assessed_at AS assessedAt, p.initial_started_at AS initialStartedAt, "
                             "p.initial_completed_at AS initialCompletedAt, p.keyword_completed_at AS keywordCompletedAt, "
                             "p.last_catalog_at AS lastCatalogAt, p.policy_applied_at AS policyAppliedAt, p.last_error AS lastError, "
                             "p.cloud_embeddings_destination AS cloudEmbeddingsDestination, p.cloud_librarian AS cloudLibrarian, p.keyword_error AS keywordError "
                             "FROM libraries l JOIN library_preparation p ON p.library_id = l.id WHERE l.id = ?1"))
                         .bind(1, libraryId)
                         .one();

    if (!row) {
        return std::nullopt;
    }

    State result;
    result.libraryId = row->value(QStringLiteral("id")).toString();
    result.name = row->value(QStringLiteral("name")).toString();
    result.rootPath = row->value(QStringLiteral("rootPath")).toString();
    result.createdAt = row->value(QStringLiteral("createdAt")).toString();
    result.origin = row->value(QStringLiteral("origin")).toString();
    result.paused = row->value(QStringLiteral("paused")).toInt() != 0;
    result.pausedAt = row->value(QStringLiteral("pausedAt")).toString();
    result.assessment = parseObject(row->value(QStringLiteral("assessment")));
    result.assessedAt = row->value(QStringLiteral("assessedAt")).toString();
    result.initialStartedAt = row->value(QStringLiteral("initialStartedAt")).toString();
    result.initialCompletedAt = row->value(QStringLiteral("initialCompletedAt")).toString();
    result.keywordCompletedAt = row->value(QStringLiteral("keywordCompletedAt")).toString();
    result.lastCatalogAt = row->value(QStringLiteral("lastCatalogAt")).toString();
    result.policyAppliedAt = row->value(QStringLiteral("policyAppliedAt")).toString();
    result.lastError = row->value(QStringLiteral("lastError")).toString();
    result.keywordError = row->value(QStringLiteral("keywordError")).toString();
    result.cloudEmbeddingsDestination = row->value(QStringLiteral("cloudEmbeddingsDestination")).toString();
    result.cloudLibrarian = row->value(QStringLiteral("cloudLibrarian")).toInt() != 0;
    return result;
}

void setPaused(CoreDatabase &database, const QString &libraryId, bool paused, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("paused = ?3, paused_at = ?4"), {paused ? 1 : 0, paused ? QVariant(iso(now)) : QVariant()}, now);
}

void markCatalog(CoreDatabase &database, const QString &libraryId, const QDateTime &now, const QString &error)
{
    // A fresh walk gives keyword indexing another try.
    touch(database, libraryId, QStringLiteral("last_catalog_at = ?3, last_error = ?4, keyword_error = NULL"), {iso(now), nullable(error)}, now);
}

void markKeyword(CoreDatabase &database, const QString &libraryId, bool done, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("keyword_completed_at = ?3"), {done ? QVariant(iso(now)) : QVariant()}, now);
}

void markPolicyApplied(CoreDatabase &database, const QString &libraryId, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("policy_applied_at = ?3"), {iso(now)}, now);
}

void markInitialComplete(CoreDatabase &database, const QString &libraryId, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("initial_completed_at = COALESCE(initial_completed_at, ?3)"), {iso(now)}, now);
}

void setError(CoreDatabase &database, const QString &libraryId, const QString &error, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("last_error = ?3"), {nullable(error)}, now);
}

void setKeywordError(CoreDatabase &database, const QString &libraryId, const QString &error, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("keyword_error = ?3"), {nullable(error)}, now);
}

int researchSubjects(int textFiles)
{
    // A handful for a small project, ten for a large one: enough for a
    // first map of the Library without a bill that grows with its size.
    return std::clamp(static_cast<int>(std::lround(std::sqrt(std::max(0, textFiles)) / 2.0)), 3, 10);
}

QVariantMap assess(CoreDatabase &database, const QString &libraryId, const QString &embeddingDestination, const QString &embeddingModel,
                   const QDateTime &now)
{
    const QVariantMap keyword = LibraryFiles::keywordProgress(database, libraryId);
    const int files = database.prepare(QStringLiteral("SELECT COUNT(*) FROM library_files WHERE library_id = ?1 AND status = 'available'"))
                          .bind(1, libraryId)
                          .scalar()
                          .toInt();
    qint64 characters = 0;
    qint64 tokensHigh = 0;
    int chunks = 0;

    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT content FROM library_chunks WHERE library_id = ?1")).bind(1, libraryId).all()) {
        const QString content = row.value(QStringLiteral("content")).toString();
        characters += content.size();
        tokensHigh += Spending::estimateTokens(content);
        ++chunks;
    }

    const qint64 tokensLow = characters / 4;
    const Spending::Price price = Spending::embeddingPrice(embeddingDestination, embeddingModel);
    const QString librarianModel = LibrarianStore::settings(database, libraryId).effectiveModel();
    const Spending::Price librarianPrice = Spending::generationPrice(QStringLiteral("openai"), librarianModel);
    const int topics = researchSubjects(keyword.value(QStringLiteral("textFiles")).toInt());
    // Research topics plus one verification pass.
    const int calls = topics + 1;
    const QVariantMap result{
        {QStringLiteral("files"), files},
        {QStringLiteral("textFiles"), keyword.value(QStringLiteral("textFiles"))},
        {QStringLiteral("chunks"), chunks},
        {QStringLiteral("characters"), characters},
        {QStringLiteral("tokensLow"), tokensLow},
        {QStringLiteral("tokensHigh"), tokensHigh},
        {QStringLiteral("embedding"), QVariantMap{
                                          {QStringLiteral("destination"), embeddingDestination},
                                          {QStringLiteral("model"), embeddingModel},
                                          {QStringLiteral("priceKnown"), price.known},
                                          {QStringLiteral("free"), price.free},
                                          {QStringLiteral("usdLow"), price.known ? Spending::costUsd(price, tokensLow, 0) : QVariant()},
                                          {QStringLiteral("usdHigh"), price.known ? Spending::costUsd(price, tokensHigh, 0) : QVariant()},
                                      }},
        {QStringLiteral("librarian"), QVariantMap{
                                          {QStringLiteral("model"), librarianModel},
                                          {QStringLiteral("topics"), topics},
                                          {QStringLiteral("calls"), calls},
                                          {QStringLiteral("priceKnown"), librarianPrice.known},
                                          {QStringLiteral("usdHigh"), librarianPrice.known
                                                                          ? QVariant(Spending::costUsd(librarianPrice, investigationInputTokens * calls,
                                                                                                       investigationOutputTokens * calls))
                                                                          : QVariant()},
                                      }},
        // Worth a word in the panel: embedding it all would take a while.
        {QStringLiteral("largeLibrary"), tokensHigh > 20'000'000 || files > 50'000},
    };
    touch(database, libraryId, QStringLiteral("assessment = ?3, assessed_at = ?4"), {json(result), iso(now)}, now);
    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("assessed"), {
        {QStringLiteral("files"), files},
        {QStringLiteral("chunks"), chunks},
        {QStringLiteral("tokensHigh"), tokensHigh},
        {QStringLiteral("priceKnown"), price.known},
    });
    return result;
}

QVariantMap policyFor(const State &state, const BackgroundSettings::Settings &settings, const QString &embeddingDestination)
{
    const bool local = embeddingDestination == QStringLiteral("local");
    // "new" scope: Libraries added after the approval. A Library that
    // existed when migration 44 ran, or before the approval, keeps
    // whatever its person chose.
    const auto coveredByScope = [&](const QString &since) {
        if (settings.cloudScope == QStringLiteral("all")) {
            return true;
        }

        return state.origin == QStringLiteral("new") && (since.isEmpty() || state.createdAt >= since);
    };
    QVariantMap result{{QStringLiteral("semantic"), false}, {QStringLiteral("librarian"), false}};

    if (!settings.automatic) {
        result.insert(QStringLiteral("semanticReason"), QStringLiteral("manual"));
        result.insert(QStringLiteral("librarianReason"), QStringLiteral("manual"));
        return result;
    }

    if (local) {
        // Text stays on this computer: no money, no destination consent
        // beyond the Library itself. Existing Libraries still follow scope.
        if (coveredByScope({})) {
            result.insert(QStringLiteral("semantic"), true);
        } else {
            result.insert(QStringLiteral("semanticReason"), QStringLiteral("scope"));
        }
    } else if (!settings.cloudCovers(QStringLiteral("embeddings"), embeddingDestination)) {
        result.insert(QStringLiteral("semanticReason"), QStringLiteral("approval"));
    } else if (!coveredByScope(settings.cloudApprovedAt)) {
        result.insert(QStringLiteral("semanticReason"), QStringLiteral("scope"));
    } else {
        result.insert(QStringLiteral("semantic"), true);
    }

    // Librarians always write with OpenAI.
    if (!settings.cloudCovers(QStringLiteral("librarian"), QStringLiteral("openai"))) {
        result.insert(QStringLiteral("librarianReason"), QStringLiteral("approval"));
    } else if (!coveredByScope(settings.cloudApprovedAt)) {
        result.insert(QStringLiteral("librarianReason"), QStringLiteral("scope"));
    } else {
        result.insert(QStringLiteral("librarian"), true);
    }

    return result;
}

void enableLibrarians(CoreDatabase &database, const QString &libraryId)
{
    LibrarianStore::updateSettings(database, libraryId, {{QStringLiteral("enabled"), true}});

    if (!LibrarianStore::settings(database, libraryId).consented()) {
        LibrarianStore::setConsent(database, libraryId, true);
        database.prepare(QStringLiteral("UPDATE library_preparation SET cloud_librarian = 1 WHERE library_id = ?1")).bind(1, libraryId).run();
    }
}

void recordCloudEmbeddings(CoreDatabase &database, const QString &libraryId, const QString &destination, const QDateTime &now)
{
    touch(database, libraryId, QStringLiteral("cloud_embeddings_destination = ?3"), {nullable(destination)}, now);
}

namespace
{
bool policyAllowsNow(CoreDatabase &database, const QString &libraryId, const QString &destination, const QString &purpose)
{
    const auto current = state(database, libraryId);
    return current && policyFor(*current, BackgroundSettings::load(database), destination).value(purpose).toBool();
}
}

bool grantLibrariansIfCovered(CoreDatabase &database, const QString &libraryId, const QString &embeddingDestination)
{
    if (!policyAllowsNow(database, libraryId, embeddingDestination, QStringLiteral("librarian"))) {
        return false;
    }

    enableLibrarians(database, libraryId);
    return true;
}

bool grantEmbeddingsIfCovered(CoreDatabase &database, const QString &libraryId, const QString &destination, const QDateTime &now)
{
    if (!policyAllowsNow(database, libraryId, destination, QStringLiteral("semantic"))) {
        return false;
    }

    if (destination != QStringLiteral("local")) {
        recordCloudEmbeddings(database, libraryId, destination, now);
    }

    return true;
}

bool semanticGrantAllowed(CoreDatabase &database, const QString &libraryId, const QString &destination)
{
    if (!policyAllowsNow(database, libraryId, destination, QStringLiteral("semantic"))) {
        return false;
    }

    if (destination == QStringLiteral("local")) {
        return true;
    }

    const auto current = state(database, libraryId);
    return current && current->cloudEmbeddingsDestination == destination;
}

std::optional<QVariantMap> initialPass(CoreDatabase &database, const QString &libraryId)
{
    const auto row = database
                         .prepare(QStringLiteral(
                             "SELECT library_id AS libraryId, status, plan, steps_total AS stepsTotal, steps_done AS stepsDone, run_id AS runId, "
                             "wait_reason AS waitReason, message, created_at AS createdAt, started_at AS startedAt, completed_at AS completedAt, updated_at AS updatedAt "
                             "FROM librarian_initial_passes WHERE library_id = ?1"))
                         .bind(1, libraryId)
                         .one();

    if (!row) {
        return std::nullopt;
    }

    QVariantMap result = *row;
    result.insert(QStringLiteral("plan"), parseArray(row->value(QStringLiteral("plan"))));
    return result;
}

QVariantMap planInitialPass(CoreDatabase &database, const QString &libraryId, int textFiles, const QDateTime &now)
{
    if (const auto existing = initialPass(database, libraryId)) {
        return *existing;
    }

    const QVariantList plan{
        QVariantMap{{QStringLiteral("librarian"), Librarian::Kind::maintenance}, {QStringLiteral("status"), QStringLiteral("pending")}},
        QVariantMap{{QStringLiteral("librarian"), Librarian::Kind::research},
                    {QStringLiteral("status"), QStringLiteral("pending")},
                    {QStringLiteral("maxTopics"), researchSubjects(textFiles)}},
        QVariantMap{{QStringLiteral("librarian"), Librarian::Kind::verification}, {QStringLiteral("status"), QStringLiteral("pending")}},
    };
    database.prepare(QStringLiteral("INSERT INTO librarian_initial_passes (library_id, status, plan, steps_total, created_at, updated_at) "
                                    "VALUES (?1, 'planned', ?2, ?3, ?4, ?4)"))
        .bind(1, libraryId)
        .bind(2, json(plan))
        .bind(3, plan.size())
        .bind(4, iso(now))
        .run();
    LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("librarian-planned"), {{QStringLiteral("steps"), plan.size()}});
    return *initialPass(database, libraryId);
}

namespace
{
void savePass(CoreDatabase &database, const QString &libraryId, const QString &status, const QVariantList &plan, const QString &runId,
              const QString &waitReason, const QString &message, const QDateTime &now)
{
    int done = 0;

    for (const QVariant &value : plan) {
        const QString stepStatus = value.toMap().value(QStringLiteral("status")).toString();
        done += stepStatus == QStringLiteral("completed") ? 1 : 0;
    }

    database.prepare(QStringLiteral(
                         "UPDATE librarian_initial_passes SET status = ?2, plan = ?3, steps_done = ?4, run_id = ?5, wait_reason = ?6, message = ?7, "
                         "started_at = COALESCE(started_at, CASE WHEN ?2 = 'running' THEN ?8 END), "
                         "completed_at = CASE WHEN ?2 IN ('completed', 'cancelled') THEN ?8 ELSE NULL END, updated_at = ?8 WHERE library_id = ?1"))
        .bind(1, libraryId)
        .bind(2, status)
        .bind(3, json(plan))
        .bind(4, done)
        .bind(5, nullable(runId))
        .bind(6, nullable(waitReason))
        .bind(7, nullable(message))
        .bind(8, iso(now))
        .run();
}

// Why a step's run did not do its research, if it didn't:
//   "authorization"  a person must allow more spending
//   "budget"         a daily or monthly limit renews
//   "approval"       consent to send text to OpenAI is missing (withdrawn)
//   "credential"     there is no OpenAI key
//   "retry"          something passing (provider backoff, a pause, a chat)
// Empty when the run's model work happened (or needed none).
QString stopOf(CoreDatabase &database, const QString &runId, QString *message)
{
    static const QHash<QString, QString> reasons{
        {QStringLiteral("LIBRARIAN_SPENDING"), QStringLiteral("authorization")},
        {QStringLiteral("LIBRARIAN_SPENDING_RENEWS"), QStringLiteral("budget")},
        {QStringLiteral("LIBRARIAN_DAILY_BUDGET"), QStringLiteral("budget")},
        {QStringLiteral("LIBRARIAN_NO_CONSENT"), QStringLiteral("approval")},
        {QStringLiteral("LIBRARIAN_DISABLED"), QStringLiteral("approval")},
        {QStringLiteral("LIBRARIAN_BACKOFF"), QStringLiteral("retry")},
        {QStringLiteral("LIBRARIAN_PAUSED"), QStringLiteral("retry")},
        {QStringLiteral("LIBRARIAN_INTERACTIVE"), QStringLiteral("retry")},
        {QStringLiteral("LIBRARIAN_RUN_BUDGET"), QStringLiteral("retry")},
        // No OpenAI key: nothing was sent.
        {QStringLiteral("not-configured"), QStringLiteral("credential")},
    };
    // The reason that needs the most from a person wins.
    static const QStringList rank{QStringLiteral("approval"), QStringLiteral("credential"), QStringLiteral("authorization"), QStringLiteral("budget"),
                                  QStringLiteral("retry")};
    QString reason;

    for (const QVariant &value : KnowledgeJobs::runJobs(database, runId)) {
        const QVariantMap job = value.toMap();
        const QVariantMap result = job.value(QStringLiteral("result")).toMap();
        QString code = job.value(QStringLiteral("errorCode")).toString();

        if (code.isEmpty()) {
            code = result.value(QStringLiteral("modelSkipped")).toString();
        }

        QString found = reasons.value(code);

        // Verification that needed the model but had no consent.
        if (found.isEmpty() && result.value(QStringLiteral("consentNeeded")).toBool()) {
            found = QStringLiteral("approval");
        }

        if (found.isEmpty() || (!reason.isEmpty() && rank.indexOf(found) >= rank.indexOf(reason))) {
            continue;
        }

        reason = found;

        if (message) {
            const QString text = job.value(QStringLiteral("errorMessage")).toString();
            *message = text.isEmpty() ? result.value(QStringLiteral("reason")).toString() : text;
        }
    }

    return reason;
}

// Jobs of the run that failed. A topic with nothing in the Library to say
// about it (WIKI_NO_EVIDENCE) is an answer, not a failure. Sets `message`
// to the first failure's message.
int failedJobs(CoreDatabase &database, const QString &runId, QString *message = nullptr)
{
    int failed = 0;

    for (const QVariant &value : KnowledgeJobs::runJobs(database, runId)) {
        const QVariantMap job = value.toMap();

        if (job.value(QStringLiteral("status")).toString() != QStringLiteral("failed")
            || job.value(QStringLiteral("errorCode")).toString() == QStringLiteral("WIKI_NO_EVIDENCE")) {
            continue;
        }

        if (failed++ == 0 && message) {
            *message = job.value(QStringLiteral("errorMessage")).toString();
        }
    }

    return failed;
}

// A failed step is tried once more on its own before it waits for a person.
constexpr int automaticStepAttempts = 2;
}

QVariantMap advanceInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now)
{
    const auto pass = initialPass(database, libraryId);

    if (!pass) {
        return {{QStringLiteral("status"), QString()}};
    }

    QString status = pass->value(QStringLiteral("status")).toString();
    QVariantList plan = pass->value(QStringLiteral("plan")).toList();
    QString runId = pass->value(QStringLiteral("runId")).toString();
    QString waitReason = pass->value(QStringLiteral("waitReason")).toString();
    QString message = pass->value(QStringLiteral("message")).toString();
    QVariantMap outcome{{QStringLiteral("completed"), false}};

    if (status == QStringLiteral("completed") || status == QStringLiteral("cancelled") || status == QStringLiteral("waiting")) {
        outcome.insert(QStringLiteral("status"), status);
        outcome.insert(QStringLiteral("completed"), status == QStringLiteral("completed"));
        outcome.insert(QStringLiteral("waitReason"), waitReason);
        return outcome;
    }

    // The step that is out: has its run finished?
    for (QVariant &value : plan) {
        QVariantMap step = value.toMap();

        if (step.value(QStringLiteral("status")).toString() != QStringLiteral("running")) {
            continue;
        }

        const auto run = LibrarianStore::run(database, step.value(QStringLiteral("runId")).toString());
        const QString runStatus = run ? run->value(QStringLiteral("status")).toString() : Librarian::RunStatus::cancelled;

        if (runStatus == Librarian::RunStatus::running) {
            outcome.insert(QStringLiteral("status"), status);
            return outcome;
        }

        QString stopMessage;
        const QString stop = run ? stopOf(database, run->value(QStringLiteral("id")).toString(), &stopMessage) : QString();

        if (!stop.isEmpty()) {
            // The research didn't happen, but nothing is wrong with it:
            // the step runs again once a person allows more, the limit
            // renews, consent is given again or the hold passes.
            step.insert(QStringLiteral("status"), QStringLiteral("pending"));
            step.insert(QStringLiteral("stoppedBy"), stop);
            step.remove(QStringLiteral("runId"));
            value = step;
            savePass(database, libraryId, QStringLiteral("waiting"), plan, {}, stop, stopMessage, now);
            LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("librarian-waiting"), {{QStringLiteral("reason"), stop}});
            return {{QStringLiteral("status"), QStringLiteral("waiting")}, {QStringLiteral("completed"), false}, {QStringLiteral("waitReason"), stop}};
        }

        step.insert(QStringLiteral("runStatus"), runStatus);

        if (run) {
            step.insert(QStringLiteral("proposals"), run->value(QStringLiteral("proposalsCreated")));
            step.insert(QStringLiteral("findings"), run->value(QStringLiteral("findingsCreated")));
            step.insert(QStringLiteral("calls"), run->value(QStringLiteral("modelCalls")));
            step.insert(QStringLiteral("jobsFailed"), failedJobs(database, run->value(QStringLiteral("id")).toString()));
        }

        // A run "completes" when any of its jobs did; a research run whose
        // investigations failed did not do its research.
        const int jobsFailed = step.value(QStringLiteral("jobsFailed")).toInt();

        if (runStatus != Librarian::RunStatus::completed || jobsFailed > 0) {
            // Failed (or cancelled by something other than a person): not
            // done. Tried once more on its own, then it waits for Retry.
            const int attempts = step.value(QStringLiteral("attempts"), 1).toInt();
            QString error = run ? run->value(QStringLiteral("errorMessage")).toString() : QString();

            if (error.isEmpty() && run) {
                failedJobs(database, run->value(QStringLiteral("id")).toString(), &error);
            }

            if (runStatus == Librarian::RunStatus::completed) {
                error = QStringLiteral("%1 of the %2 librarian's jobs failed%3").arg(jobsFailed).arg(step.value(QStringLiteral("librarian")).toString(),
                                                                                    error.isEmpty() ? QStringLiteral(".") : QStringLiteral(": ") + error);
            }

            step.insert(QStringLiteral("error"), error.isEmpty() ? QStringLiteral("The %1 librarian's run %2.").arg(step.value(QStringLiteral("librarian")).toString(), runStatus) : error);
            step.insert(QStringLiteral("status"), attempts < automaticStepAttempts ? QStringLiteral("pending") : QStringLiteral("failed"));
            step.insert(QStringLiteral("attempts"), attempts + 1);
            step.remove(QStringLiteral("runId"));
            value = step;
            const QString reason = attempts < automaticStepAttempts ? QStringLiteral("retry") : QStringLiteral("failed");
            savePass(database, libraryId, QStringLiteral("waiting"), plan, {}, reason, step.value(QStringLiteral("error")).toString(), now);
            LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("librarian-waiting"), {{QStringLiteral("reason"), reason}}, 0);
            return {{QStringLiteral("status"), QStringLiteral("waiting")}, {QStringLiteral("completed"), false}, {QStringLiteral("waitReason"), reason}};
        }

        step.insert(QStringLiteral("status"), QStringLiteral("completed"));
        value = step;
        runId.clear();
    }

    // Start the next pending step.
    for (QVariant &value : plan) {
        QVariantMap step = value.toMap();

        if (step.value(QStringLiteral("status")).toString() != QStringLiteral("pending")) {
            continue;
        }

        const QString librarian = step.value(QStringLiteral("librarian")).toString();
        QVariantMap request;

        if (step.contains(QStringLiteral("maxTopics"))) {
            request.insert(QStringLiteral("maxTopics"), step.value(QStringLiteral("maxTopics")));
        }

        try {
            const QVariantMap run = LibrarianRuns::startRun(database, libraryId, librarian, Librarian::Trigger::preparation, request);
            step.insert(QStringLiteral("status"), QStringLiteral("running"));
            step.insert(QStringLiteral("runId"), run.value(QStringLiteral("id")));
            step.remove(QStringLiteral("stoppedBy"));
            runId = run.value(QStringLiteral("id")).toString();
            outcome.insert(QStringLiteral("started"), librarian);
        } catch (const CoreError &error) {
            // The librarian was turned off for this Library since: the pass
            // waits for a person (Retry) instead of counting the step done.
            step.insert(QStringLiteral("status"), QStringLiteral("failed"));
            step.insert(QStringLiteral("error"), error.message());
            value = step;
            savePass(database, libraryId, QStringLiteral("waiting"), plan, {}, QStringLiteral("failed"), error.message(), now);
            return {{QStringLiteral("status"), QStringLiteral("waiting")}, {QStringLiteral("completed"), false}, {QStringLiteral("waitReason"), QStringLiteral("failed")}};
        }

        value = step;
        break;
    }

    const bool unfinished = std::any_of(plan.cbegin(), plan.cend(), [](const QVariant &value) {
        const QString stepStatus = value.toMap().value(QStringLiteral("status")).toString();
        return stepStatus == QStringLiteral("pending") || stepStatus == QStringLiteral("running");
    });
    status = unfinished ? QStringLiteral("running") : QStringLiteral("completed");
    savePass(database, libraryId, status, plan, runId, {}, {}, now);

    if (!unfinished) {
        LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("librarian-completed"), {{QStringLiteral("steps"), plan.size()}});
    }

    outcome.insert(QStringLiteral("status"), status);
    outcome.insert(QStringLiteral("completed"), !unfinished);
    return outcome;
}

QStringList cancelInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now)
{
    const auto pass = initialPass(database, libraryId);

    if (!pass || pass->value(QStringLiteral("status")).toString() == QStringLiteral("completed")) {
        return {};
    }

    QStringList cancelled;
    const QString runId = pass->value(QStringLiteral("runId")).toString();

    if (!runId.isEmpty()) {
        cancelled = LibrarianRuns::cancelRun(database, runId);
    }

    savePass(database, libraryId, QStringLiteral("cancelled"), pass->value(QStringLiteral("plan")).toList(), {}, {}, {}, now);
    return cancelled;
}

int reopenMiscountedPasses(CoreDatabase &database, const QDateTime &now)
{
    int reopened = 0;

    for (const QVariantMap &row : database.prepare(QStringLiteral("SELECT library_id AS libraryId FROM librarian_initial_passes WHERE status = 'completed'")).all()) {
        const QString libraryId = row.value(QStringLiteral("libraryId")).toString();
        const auto pass = initialPass(database, libraryId);

        if (!pass) {
            continue;
        }

        QVariantList plan = pass->value(QStringLiteral("plan")).toList();
        bool changed = false;

        for (QVariant &value : plan) {
            QVariantMap step = value.toMap();
            const auto run = LibrarianStore::run(database, step.value(QStringLiteral("runId")).toString());
            const bool completed = run && run->value(QStringLiteral("status")).toString() == Librarian::RunStatus::completed
                                   && failedJobs(database, run->value(QStringLiteral("id")).toString()) == 0
                                   && stopOf(database, run->value(QStringLiteral("id")).toString(), nullptr).isEmpty();

            if (step.value(QStringLiteral("status")).toString() == QStringLiteral("completed") && !completed) {
                step.insert(QStringLiteral("status"), QStringLiteral("pending"));
                step.insert(QStringLiteral("reopened"), true);
                step.remove(QStringLiteral("runId"));
                value = step;
                changed = true;
            }
        }

        if (changed) {
            savePass(database, libraryId, QStringLiteral("waiting"), plan, {}, QStringLiteral("retry"),
                     QStringLiteral("Some research steps didn't finish; they run again."), now);
            ++reopened;
        }
    }

    if (reopened > 0) {
        LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("librarian-reopened"), {{QStringLiteral("passes"), reopened}});
    }

    return reopened;
}

void retryInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now, bool byPerson)
{
    const auto pass = initialPass(database, libraryId);

    if (!pass || pass->value(QStringLiteral("status")).toString() == QStringLiteral("running")) {
        return;
    }

    QVariantList plan = pass->value(QStringLiteral("plan")).toList();
    bool any = false;

    for (QVariant &value : plan) {
        QVariantMap step = value.toMap();
        const QString stepStatus = step.value(QStringLiteral("status")).toString();

        if (stepStatus != QStringLiteral("completed")) {
            step.insert(QStringLiteral("status"), QStringLiteral("pending"));
            step.remove(QStringLiteral("runId"));

            if (byPerson) {
                step.remove(QStringLiteral("attempts"));
            }
            value = step;
            any = true;
        }
    }

    if (any) {
        savePass(database, libraryId, QStringLiteral("planned"), plan, {}, {}, {}, now);
    }
}

Withdrawal withdrawUncovered(CoreDatabase &database, const BackgroundSettings::Settings &settings, const QString &embeddingDestination,
                             const QDateTime &now)
{
    Withdrawal withdrawal;
    QStringList granted;

    for (const QVariantMap &row : database
                                      .prepare(QStringLiteral("SELECT library_id FROM library_preparation "
                                                              "WHERE cloud_embeddings_destination IS NOT NULL OR cloud_librarian = 1"))
                                      .all()) {
        granted.append(row.value(QStringLiteral("library_id")).toString());
    }

    for (const QString &libraryId : std::as_const(granted)) {
        const auto current = state(database, libraryId);

        if (!current) {
            continue;
        }

        const QVariantMap policy = policyFor(*current, settings, embeddingDestination);
        const QString destination = current->cloudEmbeddingsDestination;

        // Semantic indexing the approval turned on: still covered only if the
        // approval still covers this destination for embeddings and this
        // Library is still in its scope.
        if (!destination.isEmpty()
            && !(policy.value(QStringLiteral("semantic")).toBool() && destination == embeddingDestination && settings.cloudCovers(SpendingLedger::Purpose::embeddings, destination))) {
            EmbeddingIndex::setConsent(database, libraryId, EmbeddingIndex::SourceClass::files, destination, false);
            EmbeddingIndex::setConsent(database, libraryId, EmbeddingIndex::SourceClass::wiki, destination, false);
            EmbeddingIndex::setLibraryEnabled(database, libraryId, false);
            // Applied again if the approval comes back.
            touch(database, libraryId, QStringLiteral("cloud_embeddings_destination = NULL, policy_applied_at = NULL"), {}, now);
            withdrawal.semantic.append(libraryId);
        }

        if (current->cloudLibrarian && !policy.value(QStringLiteral("librarian")).toBool()) {
            LibrarianStore::setConsent(database, libraryId, false);
            touch(database, libraryId, QStringLiteral("cloud_librarian = 0"), {}, now);

            if (const auto pass = initialPass(database, libraryId)) {
                const QString status = pass->value(QStringLiteral("status")).toString();
                QVariantList plan = pass->value(QStringLiteral("plan")).toList();
                const QString runId = pass->value(QStringLiteral("runId")).toString();

                if (!runId.isEmpty()) {
                    withdrawal.jobIds.append(LibrarianRuns::cancelRun(database, runId));
                    withdrawal.runIds.append(runId);
                }

                if (status != QStringLiteral("completed") && status != QStringLiteral("cancelled")) {
                    // The step that was out runs again once approved.
                    for (QVariant &value : plan) {
                        QVariantMap step = value.toMap();

                        if (step.value(QStringLiteral("status")).toString() == QStringLiteral("running")) {
                            step.insert(QStringLiteral("status"), QStringLiteral("pending"));
                            step.remove(QStringLiteral("runId"));
                            value = step;
                        }
                    }

                    savePass(database, libraryId, QStringLiteral("waiting"), plan, {}, QStringLiteral("approval"),
                             QStringLiteral("Cloud processing approval was withdrawn. Nothing more is sent to OpenAI."), now);
                }
            }

            // Maintenance runs the librarians queued under the approval.
            for (const QVariantMap &row : database
                                              .prepare(QStringLiteral("SELECT id FROM knowledge_librarian_runs WHERE library_id = ?1 AND status = 'running'"))
                                              .bind(1, libraryId)
                                              .all()) {
                const QString runId = row.value(QStringLiteral("id")).toString();

                if (!withdrawal.runIds.contains(runId)) {
                    withdrawal.jobIds.append(LibrarianRuns::cancelRun(database, runId));
                    withdrawal.runIds.append(runId);
                }
            }

            withdrawal.librarian.append(libraryId);
        }
    }

    if (!withdrawal.isEmpty()) {
        LiveEvents::marker(QStringLiteral("preparation"), QStringLiteral("cloud-withdrawn"), {
            {QStringLiteral("semantic"), withdrawal.semantic.size()},
            {QStringLiteral("librarian"), withdrawal.librarian.size()},
            {QStringLiteral("runs"), withdrawal.runIds.size()},
        });
    }

    return withdrawal;
}
}
