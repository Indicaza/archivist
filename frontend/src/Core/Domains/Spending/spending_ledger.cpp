#include "spending_ledger.h"

#include "Core/Domains/Observatory/live_events.h"
#include "Core/Support/core_values.h"
#include "Core/Support/js_compat.h"
#include "Core/core_error.h"

#include <QLocale>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace SpendingLedger
{
namespace
{
QString purposeLabel(const QString &purpose)
{
    return purpose == Purpose::embeddings ? QStringLiteral("semantic search") : QStringLiteral("librarian");
}

// committed rows count what they cost, reserved rows what they may cost.
const QString spentSql = QStringLiteral(
    "COALESCE(SUM(CASE WHEN status = 'committed' THEN COALESCE(actual_usd, estimated_usd) "
    "WHEN status = 'reserved' THEN estimated_usd ELSE 0 END), 0)"
);

double spent(CoreDatabase &database, const QString &where, const QVariantList &values)
{
    auto statement = database.prepare(QStringLiteral("SELECT %1 FROM spending_ledger WHERE %2").arg(spentSql, where));
    statement.bindAll(values);
    return statement.scalar().toDouble();
}

double grants(CoreDatabase &database, const QString &libraryId, const QString &purpose, const QString &phase, const QString &period)
{
    auto statement = database.prepare(QStringLiteral(
        "SELECT COALESCE(SUM(amount_usd), 0) FROM spending_grants WHERE library_id = ? AND purpose = ? AND phase = ? "
        "AND (? IS NULL OR period = ?)"
    ));
    statement.bindAll({libraryId, purpose, phase, period.isEmpty() ? QVariant() : QVariant(period), period.isEmpty() ? QVariant() : QVariant(period)});
    return statement.scalar().toDouble();
}

qint64 tokenGrants(CoreDatabase &database, const QString &libraryId, const QString &purpose)
{
    return database.prepare(QStringLiteral("SELECT COALESCE(SUM(token_limit), 0) FROM spending_grants WHERE library_id = ? AND purpose = ?"))
        .bindAll({libraryId, purpose})
        .scalar()
        .toLongLong();
}

qint64 unpricedTokensUsed(CoreDatabase &database, const QString &libraryId, const QString &purpose)
{
    return database
        .prepare(QStringLiteral(
            "SELECT COALESCE(SUM(CASE WHEN status = 'committed' THEN COALESCE(actual_tokens, estimated_tokens) "
            "WHEN status = 'reserved' THEN estimated_tokens ELSE 0 END), 0) FROM spending_ledger "
            "WHERE library_id = ? AND purpose = ? AND price_known = 0"
        ))
        .bindAll({libraryId, purpose})
        .scalar()
        .toLongLong();
}

QString dateLabel(const QDateTime &when)
{
    return QLocale(QLocale::English).toString(when.date(), QStringLiteral("MMMM d"));
}
}

QString sessionId()
{
    static const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return id;
}

QString dayOf(const QDateTime &now)
{
    return now.toUTC().date().toString(Qt::ISODate);
}

QString monthOf(const QDateTime &now)
{
    return now.toUTC().date().toString(QStringLiteral("yyyy-MM"));
}

QDateTime nextDay(const QDateTime &now)
{
    return QDateTime(now.toUTC().date().addDays(1), QTime(0, 0), QTimeZone::UTC);
}

QDateTime nextMonth(const QDateTime &now)
{
    const QDate date = now.toUTC().date();
    return QDateTime(QDate(date.year(), date.month(), 1).addMonths(1), QTime(0, 0), QTimeZone::UTC);
}

QString formatUsd(double usd)
{
    if (usd > 0 && usd < 0.01) {
        return QStringLiteral("less than $0.01");
    }

    return QStringLiteral("$") + QLocale(QLocale::English).toString(usd, 'f', 2);
}

double Budget::remainingUsd() const
{
    return std::max(0.0, allowanceUsd - spentUsd());
}

QVariantMap Budget::toVariant() const
{
    return {
        {QStringLiteral("purpose"), purpose},
        {QStringLiteral("phase"), phase},
        {QStringLiteral("allowanceUsd"), allowanceUsd},
        {QStringLiteral("committedUsd"), committedUsd},
        {QStringLiteral("reservedUsd"), reservedUsd},
        {QStringLiteral("spentUsd"), spentUsd()},
        {QStringLiteral("remainingUsd"), remainingUsd()},
        {QStringLiteral("tokenLimit"), tokenLimit},
        {QStringLiteral("tokensUsed"), tokensUsed},
        {QStringLiteral("tokens"), tokens},
        {QStringLiteral("requests"), requests},
    };
}

QString phaseFor(CoreDatabase &database, const QString &libraryId, const QString &purpose)
{
    const QVariant completed = database.prepare(QStringLiteral("SELECT initial_completed_at FROM spending_phases WHERE library_id = ? AND purpose = ?"))
                                   .bindAll({libraryId, purpose})
                                   .scalar();
    return completed.toString().isEmpty() ? Phase::initial : Phase::maintenance;
}

void completeInitialPhase(CoreDatabase &database, const QString &libraryId, const QString &purpose, const QDateTime &now)
{
    database
        .prepare(QStringLiteral(
            "INSERT INTO spending_phases (library_id, purpose, initial_completed_at) VALUES (?, ?, ?) "
            "ON CONFLICT(library_id, purpose) DO UPDATE SET initial_completed_at = COALESCE(spending_phases.initial_completed_at, excluded.initial_completed_at)"
        ))
        .bindAll({libraryId, purpose, JsCompat::isoTimestamp(now)})
        .run();
}

Budget budget(CoreDatabase &database, const BackgroundSettings::Settings &settings, const QString &libraryId, const QString &purpose,
              const QString &phase, const QDateTime &now)
{
    Budget result;
    result.purpose = purpose;
    result.phase = phase;
    const bool monthly = phase == Phase::maintenance;
    const QString month = monthOf(now);
    result.allowanceUsd = (monthly ? settings.maintenanceAllowance(purpose) : settings.initialAllowance(purpose))
                        + grants(database, libraryId, purpose, phase, monthly ? month : QString());

    auto statement = database.prepare(QStringLiteral(
        "SELECT "
        "COALESCE(SUM(CASE WHEN status = 'committed' THEN COALESCE(actual_usd, estimated_usd) ELSE 0 END), 0) AS committed, "
        "COALESCE(SUM(CASE WHEN status = 'reserved' THEN estimated_usd ELSE 0 END), 0) AS reserved, "
        "COALESCE(SUM(CASE WHEN status = 'committed' THEN COALESCE(actual_tokens, estimated_tokens) "
        "WHEN status = 'reserved' THEN estimated_tokens ELSE 0 END), 0) AS tokens, "
        "COALESCE(SUM(CASE WHEN status != 'released' THEN 1 ELSE 0 END), 0) AS requests "
        "FROM spending_ledger WHERE library_id = ? AND purpose = ? AND phase = ? AND (? IS NULL OR usage_month = ?)"
    ));
    statement.bindAll({libraryId, purpose, phase, monthly ? QVariant(month) : QVariant(), monthly ? QVariant(month) : QVariant()});

    if (const auto row = statement.one()) {
        result.committedUsd = row->value(QStringLiteral("committed")).toDouble();
        result.reservedUsd = row->value(QStringLiteral("reserved")).toDouble();
        result.tokens = row->value(QStringLiteral("tokens")).toLongLong();
        result.requests = row->value(QStringLiteral("requests")).toInt();
    }

    result.tokenLimit = settings.unpricedTokenLimit + tokenGrants(database, libraryId, purpose);
    result.tokensUsed = unpricedTokensUsed(database, libraryId, purpose);
    return result;
}

Decision reserve(CoreDatabase &database, const Request &request, const QDateTime &now)
{
    Decision decision;
    decision.phase = phaseFor(database, request.libraryId, request.purpose);
    const BackgroundSettings::Settings settings = BackgroundSettings::load(database);
    const qint64 tokens = std::max<qint64>(0, request.inputTokens) + std::max<qint64>(0, request.outputTokens);
    const double estimate = Spending::costUsd(request.price, request.inputTokens, request.outputTokens) * reservationMargin;
    decision.estimatedUsd = estimate;

    const auto refuse = [&](const QString &code, const QString &message, const QDateTime &renewsAt = {}) {
        decision.ok = false;
        decision.code = code;
        decision.message = message;
        decision.renewsAt = renewsAt;
        LiveEvents::marker(QStringLiteral("spending"), QStringLiteral("refused"), {
            {QStringLiteral("purpose"), request.purpose},
            {QStringLiteral("phase"), decision.phase},
            {QStringLiteral("code"), code},
            {QStringLiteral("estimatedUsd"), estimate},
        }, 0);
        return decision;
    };

    if (!request.price.free) {
        if (!request.price.known) {
            const Budget current = budget(database, settings, request.libraryId, request.purpose, decision.phase, now);

            if (current.tokensUsed + tokens > current.tokenLimit) {
                return refuse(Refusal::unpriced,
                              QStringLiteral("Archivist has no price for %1, so paid background work with it needs a token limit. %2")
                                  .arg(request.model,
                                       current.tokenLimit > 0
                                           ? QStringLiteral("The %1-token limit you set is used up.").arg(QLocale(QLocale::English).toString(current.tokenLimit))
                                           : QStringLiteral("Set one in Background Activity > Settings.")));
            }
        } else {
            const Budget current = budget(database, settings, request.libraryId, request.purpose, decision.phase, now);

            if (current.spentUsd() + estimate > current.allowanceUsd + 1e-9) {
                if (decision.phase == Phase::initial) {
                    return refuse(Refusal::allowance,
                                  QStringLiteral("This Library's %1 allowance for its first preparation (%2) is used up. Approve more to continue.")
                                      .arg(purposeLabel(request.purpose), formatUsd(current.allowanceUsd)));
                }

                return refuse(Refusal::maintenance,
                              QStringLiteral("This month's %1 maintenance allowance (%2) is used up. It renews on %3.")
                                  .arg(purposeLabel(request.purpose), formatUsd(current.allowanceUsd), dateLabel(nextMonth(now))),
                              nextMonth(now));
            }

            const double today = spent(database, QStringLiteral("usage_day = ?"), {dayOf(now)});

            if (today + estimate > settings.profileDailyUsd + 1e-9) {
                return refuse(Refusal::daily,
                              QStringLiteral("Today's background spending limit (%1 for all Libraries) is reached. Work continues after midnight UTC.")
                                  .arg(formatUsd(settings.profileDailyUsd)),
                              nextDay(now));
            }

            const double month = spent(database, QStringLiteral("usage_month = ?"), {monthOf(now)});

            if (month + estimate > settings.profileMonthlyUsd + 1e-9) {
                return refuse(Refusal::monthly,
                              QStringLiteral("This month's background spending limit (%1 for all Libraries) is reached. It renews on %2.")
                                  .arg(formatUsd(settings.profileMonthlyUsd), dateLabel(nextMonth(now))),
                              nextMonth(now));
            }
        }
    }

    decision.ok = true;
    decision.reservationId = CoreValues::newId();
    database
        .prepare(QStringLiteral(
            "INSERT INTO spending_ledger (id, library_id, purpose, phase, destination, model, status, price_known, estimated_tokens, "
            "estimated_usd, reference, session, usage_day, usage_month, created_at) VALUES (?, ?, ?, ?, ?, ?, 'reserved', ?, ?, ?, ?, ?, ?, ?, ?)"
        ))
        .bindAll({decision.reservationId, CoreValues::nullableString(request.libraryId), request.purpose, decision.phase, request.destination,
                  request.model, request.price.known ? 1 : 0, tokens, estimate, CoreValues::nullableString(request.reference), sessionId(),
                  dayOf(now), monthOf(now), JsCompat::isoTimestamp(now)})
        .run();
    return decision;
}

void commit(CoreDatabase &database, const QString &reservationId, qint64 inputTokens, qint64 outputTokens, const QString &source, const QDateTime &now)
{
    const auto row = database
                         .prepare(QStringLiteral("SELECT destination, model, purpose, estimated_tokens AS estimatedTokens, estimated_usd AS estimatedUsd "
                                                 "FROM spending_ledger WHERE id = ? AND status = 'reserved'"))
                         .bind(1, reservationId)
                         .one();

    if (!row) {
        return;
    }

    const QString purpose = row->value(QStringLiteral("purpose")).toString();
    const QString destination = row->value(QStringLiteral("destination")).toString();
    const QString model = row->value(QStringLiteral("model")).toString();
    const Spending::Price price = purpose == Purpose::embeddings ? Spending::embeddingPrice(destination, model)
                                                                 : Spending::generationPrice(destination, model);
    qint64 tokens = std::max<qint64>(0, inputTokens) + std::max<qint64>(0, outputTokens);
    double actual = Spending::costUsd(price, inputTokens, outputTokens);

    if (source != QStringLiteral("provider")) {
        // No usage from the provider: the estimate, without the margin,
        // stands in for it (and is never below what the caller counted).
        tokens = std::max(tokens, row->value(QStringLiteral("estimatedTokens")).toLongLong());
        actual = std::max(actual, row->value(QStringLiteral("estimatedUsd")).toDouble() / reservationMargin);
    }

    database
        .prepare(QStringLiteral(
            "UPDATE spending_ledger SET status = 'committed', actual_tokens = ?, actual_usd = ?, usage_source = ?, settled_at = ? WHERE id = ?"
        ))
        .bindAll({tokens, actual, source, JsCompat::isoTimestamp(now), reservationId})
        .run();
}

void release(CoreDatabase &database, const QString &reservationId, const QDateTime &now)
{
    database.prepare(QStringLiteral("UPDATE spending_ledger SET status = 'released', settled_at = ? WHERE id = ? AND status = 'reserved'"))
        .bindAll({JsCompat::isoTimestamp(now), reservationId})
        .run();
}

int settleInterrupted(CoreDatabase &database, const QDateTime &now)
{
    database
        .prepare(QStringLiteral(
            "UPDATE spending_ledger SET status = 'committed', actual_tokens = estimated_tokens, "
            "actual_usd = estimated_usd / ?, usage_source = 'interrupted', settled_at = ? "
            "WHERE status = 'reserved' AND session != ?"
        ))
        .bindAll({reservationMargin, JsCompat::isoTimestamp(now), sessionId()})
        .run();
    return database.changes();
}

QVariantMap grant(CoreDatabase &database, const QString &libraryId, const QString &purpose, const QString &phase, double usd, qint64 tokens,
                  const QString &note, const QDateTime &now)
{
    if (purpose != Purpose::embeddings && purpose != Purpose::librarian) {
        throw CoreError(QStringLiteral("Unknown spending purpose."));
    }

    if (phase != Phase::initial && phase != Phase::maintenance) {
        throw CoreError(QStringLiteral("Unknown spending phase."));
    }

    if (!std::isfinite(usd) || usd < 0 || usd > 1000 || tokens < 0) {
        throw CoreError(QStringLiteral("Enter an amount between $0 and $1,000."));
    }

    const QString id = CoreValues::newId();
    const QVariant period = phase == Phase::maintenance ? QVariant(monthOf(now)) : QVariant();
    database
        .prepare(QStringLiteral(
            "INSERT INTO spending_grants (id, library_id, purpose, phase, amount_usd, token_limit, period, note, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"
        ))
        .bindAll({id, libraryId, purpose, phase, usd, tokens, period, CoreValues::nullableString(note), JsCompat::isoTimestamp(now)})
        .run();
    LiveEvents::marker(QStringLiteral("spending"), QStringLiteral("grant"), {
        {QStringLiteral("purpose"), purpose},
        {QStringLiteral("phase"), phase},
        {QStringLiteral("usd"), usd},
        {QStringLiteral("tokens"), tokens},
    });
    return {{QStringLiteral("id"), id}, {QStringLiteral("libraryId"), libraryId}, {QStringLiteral("purpose"), purpose},
            {QStringLiteral("phase"), phase}, {QStringLiteral("amountUsd"), usd}, {QStringLiteral("tokenLimit"), tokens}};
}

QVariantMap libraryOverview(CoreDatabase &database, const QString &libraryId, const QDateTime &now)
{
    const BackgroundSettings::Settings settings = BackgroundSettings::load(database);
    QVariantMap result;
    double committed = 0;
    double reserved = 0;

    for (const QString &purpose : {Purpose::embeddings, Purpose::librarian}) {
        const Budget initial = budget(database, settings, libraryId, purpose, Phase::initial, now);
        const Budget maintenance = budget(database, settings, libraryId, purpose, Phase::maintenance, now);
        // Maintenance of earlier months still counts toward what was spent.
        const double allTime = spent(database, QStringLiteral("library_id = ? AND purpose = ?"), {libraryId, purpose});
        committed += allTime;
        reserved += initial.reservedUsd + maintenance.reservedUsd;
        result.insert(purpose, QVariantMap{
                                   {QStringLiteral("phase"), phaseFor(database, libraryId, purpose)},
                                   {QStringLiteral("initial"), initial.toVariant()},
                                   {QStringLiteral("maintenance"), maintenance.toVariant()},
                                   {QStringLiteral("spentUsd"), allTime},
                               });
    }

    result.insert(QStringLiteral("spentUsd"), committed);
    result.insert(QStringLiteral("reservedUsd"), reserved);
    return result;
}

QVariantMap profileOverview(CoreDatabase &database, const QDateTime &now)
{
    const BackgroundSettings::Settings settings = BackgroundSettings::load(database);
    QVariantMap byPurpose;

    for (const QString &purpose : {Purpose::embeddings, Purpose::librarian}) {
        byPurpose.insert(purpose, QVariantMap{
                                      {QStringLiteral("todayUsd"), spent(database, QStringLiteral("usage_day = ? AND purpose = ?"), {dayOf(now), purpose})},
                                      {QStringLiteral("monthUsd"), spent(database, QStringLiteral("usage_month = ? AND purpose = ?"), {monthOf(now), purpose})},
                                  });
    }

    const auto tokens = database
                            .prepare(QStringLiteral(
                                "SELECT COALESCE(SUM(COALESCE(actual_tokens, estimated_tokens)), 0) AS tokens, COUNT(*) AS requests "
                                "FROM spending_ledger WHERE usage_day = ? AND status != 'released'"
                            ))
                            .bind(1, dayOf(now))
                            .one();

    return {
        {QStringLiteral("todayUsd"), spent(database, QStringLiteral("usage_day = ?"), {dayOf(now)})},
        {QStringLiteral("monthUsd"), spent(database, QStringLiteral("usage_month = ?"), {monthOf(now)})},
        {QStringLiteral("reservedUsd"), database.prepare(QStringLiteral("SELECT COALESCE(SUM(estimated_usd), 0) FROM spending_ledger WHERE status = 'reserved'")).scalar().toDouble()},
        {QStringLiteral("dailyLimitUsd"), settings.profileDailyUsd},
        {QStringLiteral("monthlyLimitUsd"), settings.profileMonthlyUsd},
        {QStringLiteral("tokensToday"), tokens ? tokens->value(QStringLiteral("tokens")).toLongLong() : 0},
        {QStringLiteral("requestsToday"), tokens ? tokens->value(QStringLiteral("requests")).toInt() : 0},
        {QStringLiteral("byPurpose"), byPurpose},
    };
}
}
