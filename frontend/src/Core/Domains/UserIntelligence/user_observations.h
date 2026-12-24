#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// What Archivist learned about the person, kept apart from what they wrote
// (user_profile, user_hats). An observation is a claim with evidence, a
// confidence and a review status; it is never treated as the person's own
// words until they approve or rewrite it.
//
// Record: {id, hatId (null: every Hat), scope ("global" | "hat"), category,
// content, confidence, status, origin ("learned" | "person"), evidence
// [{chatId, messageId, excerpt}], createdAt, updatedAt, reviewedAt}
//
// The record is shaped to be one kind of the future general memory: scope,
// provenance, confidence and status are the fields that layer needs.
namespace UserObservations
{
inline constexpr int contentLimit = 280;

[[nodiscard]] const QStringList &categories();
[[nodiscard]] const QStringList &statuses();

// hatId: "" for every observation; otherwise that Hat's plus the global
// ones. Rejected and archived ones only when includeInactive.
[[nodiscard]] QVariantList observations(CoreDatabase &database, const QString &hatId = {}, bool includeInactive = false);
// What reaches a model: approved, in this Hat or global.
[[nodiscard]] QVariantList approvedFor(CoreDatabase &database, const QString &hatId);

// Something the person wrote themselves: origin "person", approved.
// input: hatId ("" or null: global), category, content.
QVariantMap addObservation(CoreDatabase &database, const QVariantMap &input);
// input: content, category, status, scope ("global" | "hat"), hatId.
// Rewriting the content makes it the person's (origin "person", approved).
QVariantMap updateObservation(CoreDatabase &database, const QString &id, const QVariantMap &input);
void deleteObservation(CoreDatabase &database, const QString &id);
// Deletes learned observations (origin "learned"): in one Hat, or all when
// hatId is empty. Returns how many.
int clearLearned(CoreDatabase &database, const QString &hatId = {});

// Learner output: new suggestions in `hatId` (never global). A suggestion
// that repeats an existing observation (same normalized text) adds its
// evidence there instead. Returns the records written.
QVariantList recordLearned(CoreDatabase &database, const QString &hatId, const QVariantList &observations);

// Words about health, beliefs, identity and similar traits. The learner
// never records them, whatever the model returned.
[[nodiscard]] bool touchesSensitiveTraits(const QString &content);
}
