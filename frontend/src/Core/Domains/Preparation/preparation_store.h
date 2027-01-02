#pragma once

#include "Core/Database/core_database.h"
#include "Core/Domains/Spending/background_settings.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>

// Automatic Library preparation (PREPARATION.md): the durable record of how
// far each Library has come and what the profile's background policy lets
// Archivist do next. Everything here only touches the database, so the
// preparation thread, tests and the diagnostics script see the same state.
//
//   catalog     a directory walk; the files can be browsed at once
//   keyword     local full-text index, in bounded steps (always free)
//   assessment  how much text there is and what embedding it would cost
//   semantic    embeddings, when the policy covers the destination
//   librarian   a bounded initial research plan, when the policy allows it
//   maintaining incremental upkeep after the initial pass
//
// Callers own transactions.
namespace Preparation
{
namespace Stage
{
inline const QString catalog = QStringLiteral("catalog");
inline const QString keyword = QStringLiteral("keyword");
inline const QString assessment = QStringLiteral("assessment");
inline const QString semantic = QStringLiteral("semantic");
inline const QString librarian = QStringLiteral("librarian");
inline const QString maintaining = QStringLiteral("maintaining");
}

struct State
{
    QString libraryId;
    QString name;
    QString rootPath;
    QString origin; // "new" or "existing" (existed when migration 44 ran)
    QString createdAt;
    bool paused = false;
    QString pausedAt;
    QVariantMap assessment;
    QString assessedAt;
    QString initialStartedAt;
    QString initialCompletedAt;
    QString keywordCompletedAt;
    QString lastCatalogAt;
    QString policyAppliedAt;
    QString lastError;    // the folder walk failed (e.g. the folder is gone)
    QString keywordError; // keyword indexing stopped (migration 46)
    // What the reusable cloud approval turned on (migration 46): the
    // destination its files and Wiki text were consented to, and whether
    // it gave librarians their consent. Empty/false for consent a person
    // gave the Library themselves.
    QString cloudEmbeddingsDestination;
    bool cloudLibrarian = false;

    [[nodiscard]] QVariantMap toVariant() const;
};

// Libraries without a preparation row get one (origin "new"). Returns the
// ids of every Library, oldest first.
QStringList ensureRows(CoreDatabase &database, const QDateTime &now);
[[nodiscard]] std::optional<State> state(CoreDatabase &database, const QString &libraryId);
void setPaused(CoreDatabase &database, const QString &libraryId, bool paused, const QDateTime &now);
void markCatalog(CoreDatabase &database, const QString &libraryId, const QDateTime &now, const QString &error = {});
// Keyword indexing caught up (or fell behind again: `done` false).
void markKeyword(CoreDatabase &database, const QString &libraryId, bool done, const QDateTime &now);
void markPolicyApplied(CoreDatabase &database, const QString &libraryId, const QDateTime &now);
void markInitialComplete(CoreDatabase &database, const QString &libraryId, const QDateTime &now);
void setError(CoreDatabase &database, const QString &libraryId, const QString &error, const QDateTime &now);
void setKeywordError(CoreDatabase &database, const QString &libraryId, const QString &error, const QDateTime &now);

// What indexing the Library would cost: {files, textFiles, chunks,
// characters, tokensLow, tokensHigh, embedding{destination, model,
// priceKnown, free, usdLow, usdHigh}, librarian{model, topics, usdHigh},
// largeLibrary}. Low is about four characters a token; high is
// Spending::estimateTokens (errs high on code and data). Stored on the row.
QVariantMap assess(CoreDatabase &database, const QString &libraryId, const QString &embeddingDestination, const QString &embeddingModel,
                   const QDateTime &now);

// How many subjects the initial research plan takes on.
[[nodiscard]] int researchSubjects(int textFiles);

// May the background policy turn on paid or local work for this Library
// without asking? {semantic: bool, librarian: bool, semanticReason,
// librarianReason}. A reason is set when the answer is no: "manual"
// (automatic preparation is off), "approval" (the cloud policy is not
// approved or doesn't cover this purpose), "scope" (the Library existed
// before the approval and the policy covers new Libraries only).
// Existing consent is never withdrawn here, and conversation memories are
// never covered.
[[nodiscard]] QVariantMap policyFor(const State &state, const BackgroundSettings::Settings &settings, const QString &embeddingDestination);

// Turns librarians on with consent for OpenAI, as the policy allows. A
// Library whose librarians a person turned off since keeps them off: this
// only runs once per Library (policy_applied_at). When the consent is new,
// it is recorded as the approval's (cloud_librarian), so withdrawing the
// approval takes it back.
void enableLibrarians(CoreDatabase &database, const QString &libraryId);

// The approval consented this Library's files and Wiki text to
// `destination` (semantic indexing turned on by preparation).
void recordCloudEmbeddings(CoreDatabase &database, const QString &libraryId, const QString &destination, const QDateTime &now);

// Automatic grants, decided on the settings stored now rather than a copy
// read earlier: call them inside the transaction that grants, so an
// approval withdrawn meanwhile (saveSettings takes the same write lock) is
// never granted again. Each returns whether it granted.
//   librarians: enableLibrarians when the policy allows librarians.
//   embeddings: recordCloudEmbeddings when it allows semantic indexing to
//     a cloud `destination` (a local one records nothing and is allowed).
//   semanticGrantAllowed: whether consent to `destination` may be written
//     now for an enable preparation asked for (the approval's grant is
//     recorded and still covered). The semantic index asks it in its own
//     transaction.
bool grantLibrariansIfCovered(CoreDatabase &database, const QString &libraryId, const QString &embeddingDestination);
bool grantEmbeddingsIfCovered(CoreDatabase &database, const QString &libraryId, const QString &destination, const QDateTime &now);
[[nodiscard]] bool semanticGrantAllowed(CoreDatabase &database, const QString &libraryId, const QString &destination);

// After the background settings changed: every Library whose cloud work the
// approval turned on, and which `settings` no longer cover, loses that
// consent here (so no later request, queued or after a restart, may send
// its text), its librarian runs are cancelled and its initial research pass
// waits for approval. The caller then stops what is in flight.
struct Withdrawal
{
    QStringList semantic;  // Libraries whose embeddings consent was withdrawn
    QStringList librarian; // Libraries whose librarian consent was withdrawn
    QStringList runIds;    // librarian runs cancelled
    QStringList jobIds;    // their jobs
    [[nodiscard]] bool isEmpty() const { return semantic.isEmpty() && librarian.isEmpty(); }
};
Withdrawal withdrawUncovered(CoreDatabase &database, const BackgroundSettings::Settings &settings, const QString &embeddingDestination,
                             const QDateTime &now);

// The initial research pass: maintenance (sources and citations), research
// (up to researchSubjects() topics, each a sourced proposal for review) and
// verification (contradictions, unsupported claims). It is complete only
// when every step's run completed; the plan and progress are on
// librarian_initial_passes, so a restart continues it. A step whose run
// failed, or whose research was refused (spending, consent, a provider
// backoff), is never counted done: the pass waits, with wait_reason
// "authorization", "budget", "approval", "credential", "retry" or "failed".
[[nodiscard]] std::optional<QVariantMap> initialPass(CoreDatabase &database, const QString &libraryId);
QVariantMap planInitialPass(CoreDatabase &database, const QString &libraryId, int textFiles, const QDateTime &now);
// Starts the next step when the one before has finished. Returns
// {status, started (librarian or empty), completed: bool, waitReason}.
QVariantMap advanceInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now);
// Cancels the pass (its active run too). Returns the cancelled job ids.
QStringList cancelInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now);
// Steps that failed or waited are tried again. A person's retry also
// renews a failed step's automatic attempt.
void retryInitialPass(CoreDatabase &database, const QString &libraryId, const QDateTime &now, bool byPerson = true);
// Versions before migration 46 counted a step done when its run ended,
// even if its research failed or was refused. Such passes wait to run those
// steps again (wait_reason "retry"). Returns how many were reopened.
int reopenMiscountedPasses(CoreDatabase &database, const QDateTime &now);
}
