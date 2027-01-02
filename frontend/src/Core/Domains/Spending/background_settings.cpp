#include "background_settings.h"

#include "spending_ledger.h"

#include "Core/Support/js_compat.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace BackgroundSettings
{
namespace
{
Settings fromVariant(const QVariantMap &stored)
{
    Settings settings;
    const auto boolean = [&](const char *key, bool &field) {
        if (stored.contains(QLatin1String(key))) {
            field = stored.value(QLatin1String(key)).toBool();
        }
    };
    const auto number = [&](const char *key, double &field) {
        if (stored.contains(QLatin1String(key))) {
            field = stored.value(QLatin1String(key)).toDouble();
        }
    };
    const auto integer = [&](const char *key, int &field) {
        if (stored.contains(QLatin1String(key))) {
            field = stored.value(QLatin1String(key)).toInt();
        }
    };
    const auto text = [&](const char *key, QString &field) {
        if (stored.contains(QLatin1String(key))) {
            field = stored.value(QLatin1String(key)).toString();
        }
    };

    boolean("automatic", settings.automatic);
    boolean("cloudApproved", settings.cloudApproved);
    text("cloudDestination", settings.cloudDestination);
    text("cloudApprovedAt", settings.cloudApprovedAt);
    text("cloudScope", settings.cloudScope);
    boolean("cloudEmbeddings", settings.cloudEmbeddings);
    boolean("cloudLibrarian", settings.cloudLibrarian);
    number("initialEmbeddingsUsd", settings.initialEmbeddingsUsd);
    number("initialLibrarianUsd", settings.initialLibrarianUsd);
    number("maintenanceEmbeddingsUsd", settings.maintenanceEmbeddingsUsd);
    number("maintenanceLibrarianUsd", settings.maintenanceLibrarianUsd);
    number("profileDailyUsd", settings.profileDailyUsd);
    number("profileMonthlyUsd", settings.profileMonthlyUsd);
    if (stored.contains(QStringLiteral("unpricedTokenLimit"))) {
        settings.unpricedTokenLimit = stored.value(QStringLiteral("unpricedTokenLimit")).toLongLong();
    }
    integer("embeddingConcurrency", settings.embeddingConcurrency);
    integer("embeddingBatchSize", settings.embeddingBatchSize);
    boolean("yieldToChat", settings.yieldToChat);
    integer("keywordFilesPerStep", settings.keywordFilesPerStep);
    return settings;
}

QVariantMap stored(CoreDatabase &database)
{
    const QVariant text = database.prepare(QStringLiteral("SELECT settings FROM background_settings WHERE id = 1")).scalar();
    return QJsonDocument::fromJson(text.toString().toUtf8()).object().toVariantMap();
}
}

QVariantMap Settings::toVariant() const
{
    return {
        {QStringLiteral("automatic"), automatic},
        {QStringLiteral("cloudApproved"), cloudApproved},
        {QStringLiteral("cloudDestination"), cloudDestination},
        {QStringLiteral("cloudApprovedAt"), cloudApprovedAt},
        {QStringLiteral("cloudScope"), cloudScope},
        {QStringLiteral("cloudEmbeddings"), cloudEmbeddings},
        {QStringLiteral("cloudLibrarian"), cloudLibrarian},
        {QStringLiteral("initialEmbeddingsUsd"), initialEmbeddingsUsd},
        {QStringLiteral("initialLibrarianUsd"), initialLibrarianUsd},
        {QStringLiteral("maintenanceEmbeddingsUsd"), maintenanceEmbeddingsUsd},
        {QStringLiteral("maintenanceLibrarianUsd"), maintenanceLibrarianUsd},
        {QStringLiteral("profileDailyUsd"), profileDailyUsd},
        {QStringLiteral("profileMonthlyUsd"), profileMonthlyUsd},
        {QStringLiteral("unpricedTokenLimit"), unpricedTokenLimit},
        {QStringLiteral("embeddingConcurrency"), embeddingConcurrency},
        {QStringLiteral("embeddingBatchSize"), embeddingBatchSize},
        {QStringLiteral("yieldToChat"), yieldToChat},
        {QStringLiteral("keywordFilesPerStep"), keywordFilesPerStep},
    };
}

double Settings::initialAllowance(const QString &purpose) const
{
    return purpose == SpendingLedger::Purpose::embeddings ? initialEmbeddingsUsd : initialLibrarianUsd;
}

double Settings::maintenanceAllowance(const QString &purpose) const
{
    return purpose == SpendingLedger::Purpose::embeddings ? maintenanceEmbeddingsUsd : maintenanceLibrarianUsd;
}

bool Settings::cloudCovers(const QString &purpose, const QString &destination) const
{
    if (!cloudApproved || destination.isEmpty() || destination != cloudDestination) {
        return false;
    }

    return purpose == SpendingLedger::Purpose::embeddings ? cloudEmbeddings : cloudLibrarian;
}

Settings load(CoreDatabase &database)
{
    return fromVariant(stored(database));
}

QVariantMap save(CoreDatabase &database, const QVariantMap &changes)
{
    static const QSet<QString> money{
        QStringLiteral("initialEmbeddingsUsd"), QStringLiteral("initialLibrarianUsd"), QStringLiteral("maintenanceEmbeddingsUsd"),
        QStringLiteral("maintenanceLibrarianUsd"), QStringLiteral("profileDailyUsd"), QStringLiteral("profileMonthlyUsd"),
    };
    static const QSet<QString> flags{
        QStringLiteral("automatic"), QStringLiteral("cloudApproved"), QStringLiteral("cloudEmbeddings"),
        QStringLiteral("cloudLibrarian"), QStringLiteral("yieldToChat"),
    };
    const auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };

    QVariantMap next = stored(database);
    const Settings before = fromVariant(next);

    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const QString key = it.key();
        const QVariant value = it.value();

        if (money.contains(key)) {
            bool ok = false;
            const double amount = value.toDouble(&ok);

            if (!ok || !std::isfinite(amount) || amount < 0 || amount > 10000) {
                return fail(QStringLiteral("Enter an amount between $0 and $10,000."));
            }

            next.insert(key, amount);
        } else if (flags.contains(key)) {
            next.insert(key, value.toBool());
        } else if (key == QStringLiteral("cloudScope")) {
            const QString scope = value.toString();

            if (scope != QStringLiteral("new") && scope != QStringLiteral("all")) {
                return fail(QStringLiteral("The cloud policy covers either new Libraries or every Library."));
            }

            next.insert(key, scope);
        } else if (key == QStringLiteral("cloudDestination")) {
            const QString destination = value.toString().trimmed();

            if (destination.isEmpty() || destination == QStringLiteral("local")) {
                return fail(QStringLiteral("Choose where Library text may be sent."));
            }

            next.insert(key, destination);
        } else if (key == QStringLiteral("unpricedTokenLimit")) {
            next.insert(key, std::clamp<qint64>(value.toLongLong(), 0, 1000000000));
        } else if (key == QStringLiteral("embeddingConcurrency")) {
            next.insert(key, std::clamp(value.toInt(), 1, 8));
        } else if (key == QStringLiteral("embeddingBatchSize")) {
            next.insert(key, std::clamp(value.toInt(), 1, 512));
        } else if (key == QStringLiteral("keywordFilesPerStep")) {
            next.insert(key, std::clamp(value.toInt(), 10, 2000));
        } else {
            return fail(QStringLiteral("Unknown background setting “%1”.").arg(key));
        }
    }

    // Approving stamps when (and for which destination) it was given;
    // withdrawing forgets it, so a later approval is a new decision.
    const bool approved = next.value(QStringLiteral("cloudApproved"), false).toBool();

    if (approved && (!before.cloudApproved || changes.contains(QStringLiteral("cloudDestination")))) {
        next.insert(QStringLiteral("cloudApprovedAt"), JsCompat::isoTimestamp(QDateTime::currentDateTimeUtc()));
    } else if (!approved) {
        next.remove(QStringLiteral("cloudApprovedAt"));
    }

    database
        .prepare(QStringLiteral(
            "INSERT INTO background_settings (id, settings, updated_at) VALUES (1, ?, strftime('%Y-%m-%dT%H:%M:%fZ', 'now')) "
            "ON CONFLICT(id) DO UPDATE SET settings = excluded.settings, updated_at = excluded.updated_at"
        ))
        .bind(1, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(next)).toJson(QJsonDocument::Compact)))
        .run();

    return {{QStringLiteral("ok"), true}, {QStringLiteral("settings"), fromVariant(next).toVariant()}};
}
}
