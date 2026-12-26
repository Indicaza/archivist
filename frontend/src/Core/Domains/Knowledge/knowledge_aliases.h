#pragma once

#include "Core/Database/core_database.h"

#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Other names for a Wiki page (KNOWLEDGE.md, "Aliases and relations"):
// "the cache" for Granary, "Brother A." for Brother Ansel. Stored in
// knowledge_aliases (migration 36). A question that names a page by an
// alias finds that page, and its keyword search also looks for the title.
//
// An alias names one page per Library: one that is already another page's
// title or alias is refused, so a name never silently means two things.
namespace KnowledgeAliases
{
// Lower case, letters and digits only, single spaces.
[[nodiscard]] QString normalize(const QString &text);

// -> {ok, error, alias, normalized}. Nothing changes on an error.
QVariantMap add(CoreDatabase &database, const QString &pageId, const QString &alias);
bool remove(CoreDatabase &database, const QString &pageId, const QString &alias);
// [{alias, normalized, createdAt}] of a page, alias order.
[[nodiscard]] QVariantList list(CoreDatabase &database, const QString &pageId);

struct Match
{
    QString pageId;
    QString pageTitle;
    QString alias;
};
// Active pages of the Library that `text` names by an alias (whole words),
// longest alias first, one match per page.
[[nodiscard]] QList<Match> resolve(CoreDatabase &database, const QString &libraryId, const QString &text);
}
