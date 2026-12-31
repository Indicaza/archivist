#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantMap>

// The profile's background processing policy (migration 44,
// background_settings): what Archivist may prepare on its own, where Library
// text may go to be processed without asking each time, and how much
// unattended work may cost.
//
// Local work (cataloging, keyword indexing, a model on this computer) never
// costs money and needs no allowance. Paid work needs both consent for the
// destination and room in every allowance that applies to it
// (SpendingLedger::reserve).
namespace BackgroundSettings
{
struct Settings
{
    // Prepare Libraries without being asked: cataloging, keyword
    // indexing, and whatever this policy authorizes.
    bool automatic = true;

    // A reusable cloud-processing approval. When approved, Libraries in
    // `cloudScope` may send their files and Wiki text (never conversation
    // memories) to `cloudDestination` for the purposes switched on, within
    // the allowances below, without a confirmation per Library.
    bool cloudApproved = false;
    QString cloudDestination = QStringLiteral("openai");
    QString cloudApprovedAt;
    QString cloudScope = QStringLiteral("new"); // "new": Libraries added from now on; "all": every Library
    bool cloudEmbeddings = true;
    bool cloudLibrarian = true;

    // Initial preparation, per Library (USD, spent once).
    double initialEmbeddingsUsd = 0.25;
    double initialLibrarianUsd = 0.75;
    // Maintenance, per Library and calendar month (UTC).
    double maintenanceEmbeddingsUsd = 0.10;
    double maintenanceLibrarianUsd = 0.50;
    // Every Library together.
    double profileDailyUsd = 1.00;
    double profileMonthlyUsd = 5.00;
    // Paid work with a model Archivist has no price for: tokens per
    // Library and purpose. 0 refuses such work until the person sets one.
    qint64 unpricedTokenLimit = 0;

    // Resources.
    int embeddingConcurrency = 2; // requests in flight across Libraries
    int embeddingBatchSize = 64;  // inputs per request
    bool yieldToChat = true;      // background work waits while a chat streams
    int keywordFilesPerStep = 100;

    [[nodiscard]] QVariantMap toVariant() const;
    [[nodiscard]] double initialAllowance(const QString &purpose) const;
    [[nodiscard]] double maintenanceAllowance(const QString &purpose) const;
    // Does the reusable approval let `purpose` send text to `destination`?
    [[nodiscard]] bool cloudCovers(const QString &purpose, const QString &destination) const;
};

[[nodiscard]] Settings load(CoreDatabase &database);
// Validates and stores the given keys (the names of Settings' fields).
// Returns {ok, error, settings}. Approving the cloud policy stamps
// cloudApprovedAt; withdrawing it clears it.
QVariantMap save(CoreDatabase &database, const QVariantMap &changes);
}
