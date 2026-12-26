#pragma once

#include <QVariantList>

class CoreDatabase;

namespace MemoryPresentation
{
// Memories as the lists show them: each with agentName, hatName,
// libraryName, replacedByContent
// (what holds now, for a replaced one) and sourceSummary {chatId,
// chatTitle, excerpt, messages}.
[[nodiscard]] QVariantList described(CoreDatabase &database, const QVariantList &memories);
}
