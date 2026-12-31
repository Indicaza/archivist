#pragma once

#include "background_settings.h"
#include "spending_pricing.h"

#include "Core/Database/core_database.h"

#include <QDateTime>
#include <QString>
#include <QVariantMap>

// The one place background spending is decided and recorded (migration 44).
//
// Every background request that may cost money is reserved here first, in
// the caller's transaction (BEGIN IMMEDIATE, so two threads reserving at
// once are serialized by SQLite and can never both take the last cent).
// A reservation holds the estimate plus a margin; when the answer arrives it
// is committed with the provider's usage, or released when nothing was
// billed (refused, never sent). Interrupted requests (a cancel or a crash
// while one was out) are committed at the estimate, because the provider may
// have billed them.
//
// Allowances are per Library, purpose and phase, never per job: cancelling,
// retrying or starting a replacement job draws on the same allowance, so no
// control bypasses an authorization.
//
//   initial      the Library's first preparation (spent once)
//   maintenance  afterwards, per calendar month (UTC)
//   profile      every Library together, per day and per month
namespace SpendingLedger
{
namespace Purpose
{
inline const QString embeddings = QStringLiteral("embeddings");
inline const QString librarian = QStringLiteral("librarian");
}

namespace Phase
{
inline const QString initial = QStringLiteral("initial");
inline const QString maintenance = QStringLiteral("maintenance");
}

// Why a reservation was refused. The first two need a person; the rest
// renew on their own (Decision::renewsAt).
namespace Refusal
{
inline const QString allowance = QStringLiteral("allowance");            // the Library's initial allowance is spent
inline const QString unpriced = QStringLiteral("pricing-unknown");       // no price and no token limit left
inline const QString maintenance = QStringLiteral("maintenance-budget"); // this month's maintenance allowance
inline const QString daily = QStringLiteral("profile-daily");            // every Library, today
inline const QString monthly = QStringLiteral("profile-monthly");        // every Library, this month
}

// Reservations hold this much more than the estimate: token estimates are
// approximate and a reply may be longer than expected.
inline constexpr double reservationMargin = 1.25;

struct Request
{
    QString libraryId;
    QString purpose;
    QString destination;
    QString model;
    Spending::Price price;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    QString reference; // the job or request it pays for
};

struct Decision
{
    bool ok = false;
    QString reservationId;
    QString phase;
    QString code;        // a Refusal when !ok
    QString message;     // for the person
    QDateTime renewsAt;  // when a renewing limit makes room again
    double estimatedUsd = 0;

    [[nodiscard]] bool needsPerson() const { return code == Refusal::allowance || code == Refusal::unpriced; }
};

// This process's id, stamped on its reservations.
[[nodiscard]] QString sessionId();

[[nodiscard]] Decision reserve(CoreDatabase &database, const Request &request, const QDateTime &now);
// `source`: "provider" (reported usage), "estimate" (none reported) or
// "interrupted" (cancelled or lost in flight).
void commit(CoreDatabase &database, const QString &reservationId, qint64 inputTokens, qint64 outputTokens, const QString &source, const QDateTime &now);
void release(CoreDatabase &database, const QString &reservationId, const QDateTime &now);
// Reservations a previous process left open become committed at their
// estimate. Returns how many.
int settleInterrupted(CoreDatabase &database, const QDateTime &now);

// Initial until the Library's first preparation of `purpose` completes.
[[nodiscard]] QString phaseFor(CoreDatabase &database, const QString &libraryId, const QString &purpose);
void completeInitialPhase(CoreDatabase &database, const QString &libraryId, const QString &purpose, const QDateTime &now);

// A person authorizes more for one Library. A maintenance grant applies to
// the current month. Returns the grant.
QVariantMap grant(CoreDatabase &database, const QString &libraryId, const QString &purpose, const QString &phase, double usd, qint64 tokens,
                  const QString &note, const QDateTime &now);

struct Budget
{
    QString purpose;
    QString phase;
    double allowanceUsd = 0;
    double committedUsd = 0;
    double reservedUsd = 0;
    qint64 tokenLimit = 0;  // unpriced work
    qint64 tokensUsed = 0;  // unpriced work
    qint64 tokens = 0;      // every token this purpose and phase used (priced or not)
    int requests = 0;

    [[nodiscard]] double spentUsd() const { return committedUsd + reservedUsd; }
    [[nodiscard]] double remainingUsd() const;
    [[nodiscard]] QVariantMap toVariant() const;
};

[[nodiscard]] Budget budget(CoreDatabase &database, const BackgroundSettings::Settings &settings, const QString &libraryId,
                            const QString &purpose, const QString &phase, const QDateTime &now);

// {embeddings: {phase, initial, maintenance}, librarian: {...}, committedUsd, reservedUsd}
[[nodiscard]] QVariantMap libraryOverview(CoreDatabase &database, const QString &libraryId, const QDateTime &now);
// {todayUsd, monthUsd, reservedUsd, dailyLimitUsd, monthlyLimitUsd, byPurpose, tokensToday}
[[nodiscard]] QVariantMap profileOverview(CoreDatabase &database, const QDateTime &now);

[[nodiscard]] QString dayOf(const QDateTime &now);
[[nodiscard]] QString monthOf(const QDateTime &now);
[[nodiscard]] QDateTime nextDay(const QDateTime &now);
[[nodiscard]] QDateTime nextMonth(const QDateTime &now);
[[nodiscard]] QString formatUsd(double usd);
}
