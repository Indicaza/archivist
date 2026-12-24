#pragma once

#include "Core/Database/core_database.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// Hats: the ways the person of this local profile works (see
// USER_INTELLIGENCE.md). A Hat is not an account, a profile or an Agent:
// Agents define who the AI is, a Hat says how the person wants to work with
// it. Ids are UUIDs that never change; renaming or rewriting a Hat keeps its
// conversations, runs, tasks and learned knowledge attached to it.
//
// The person's global preferences (user_profile) apply in every Hat; a Hat's
// own text refines them and wins where the two differ.
namespace UserHats
{
// Limits shared with the editor.
inline constexpr int nameLimit = 60;
inline constexpr int descriptionLimit = 200;
inline constexpr int textLimit = 4000; // about, workingStyle, communication

// A Hat as QML and the runtime read it:
// {id, name, icon, color, description, about, workingStyle, communication,
//  settings {learning, shareWithDelegates}, isDefault, archivedAt,
//  createdAt, updatedAt, sortOrder}
[[nodiscard]] QVariantList hats(CoreDatabase &database, bool archived = false);
[[nodiscard]] std::optional<QVariantMap> hatById(CoreDatabase &database, const QString &hatId);
QVariantMap requireHat(CoreDatabase &database, const QString &hatId);

// input: name (required), icon, color, description, about, workingStyle,
// communication, settings. Unknown keys are ignored.
QVariantMap createHat(CoreDatabase &database, const QVariantMap &input);
// Only the keys present change. The id never does.
QVariantMap updateHat(CoreDatabase &database, const QString &hatId, const QVariantMap &input);
// A new Hat with the same authored text and settings, named "<name> copy".
// Learned knowledge and conversations stay with the original.
QVariantMap duplicateHat(CoreDatabase &database, const QString &hatId);
// Hidden from the switcher; its conversations keep it. The active Hat moves
// to the default one. The default Hat can't be archived.
QVariantMap archiveHat(CoreDatabase &database, const QString &hatId);
QVariantMap restoreHat(CoreDatabase &database, const QString &hatId);
// Deletes the Hat and what was learned in it. Its conversations stay, with
// no Hat (hat_id "none"; never moved into another one). The default Hat can't be
// deleted.
void deleteHat(CoreDatabase &database, const QString &hatId);

// The Hat new conversations use. Falls back to the default Hat when the
// stored one is missing or archived, and creates the default Hat if a
// profile somehow has none.
[[nodiscard]] QString activeHatId(CoreDatabase &database);
QVariantMap setActiveHat(CoreDatabase &database, const QString &hatId);
[[nodiscard]] QString defaultHatId(CoreDatabase &database);

// The person's global preferences:
// {about, workingStyle, communication, settings {learningEnabled}, activeHatId}
[[nodiscard]] QVariantMap profile(CoreDatabase &database);
QVariantMap updateProfile(CoreDatabase &database, const QVariantMap &input);
// Opt-in: false until the person turns learning on.
[[nodiscard]] bool learningEnabled(CoreDatabase &database, const QString &hatId);
// Clearing learned notes or turning learning off stamps the Hat (every Hat
// when hatId is ""), so a learning pass that started earlier writes nothing.
void resetLearning(CoreDatabase &database, const QString &hatId);
// True when the Hat was reset at or after `since` (a now() value), or is gone.
[[nodiscard]] bool learningResetSince(CoreDatabase &database, const QString &hatId, const QString &since);
// The database clock, in the format the reset stamps use.
[[nodiscard]] QString now(CoreDatabase &database);

// The Hat a conversation belongs to (chats.hat_id), "" when it has none.
[[nodiscard]] QString chatHatId(CoreDatabase &database, const QString &chatId);
// A conversation with no Hat yet (made before Hats, or by a surface that
// doesn't pick one) joins the active Hat on its first run, and keeps it.
QString bindChatToActiveHat(CoreDatabase &database, const QString &chatId);
// The person chose another Hat for this conversation: its next replies use it.
// Earlier runs keep the Hat they recorded. Refuses an archived Hat.
QString setChatHat(CoreDatabase &database, const QString &chatId, const QString &hatId);
}
