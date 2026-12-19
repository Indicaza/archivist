#pragma once

#include <QString>
#include <QStringList>
#include <QVariantList>

// What the welcome flow on Home offers (onboarding milestone 1). Plain
// rules, no state: OnboardingStore keeps the person's answers per profile.
//
// Starting views are suggestions, never permission levels. Each maps to a
// built-in Docking layout (or none), so choosing one only arranges panels
// that already work; nothing is hidden or locked.
namespace Onboarding
{
// [{id, label}]: writing, research, organizing, software, exploring.
[[nodiscard]] QVariantList interestOptions();
// [{id, name, description, layoutPresetId, shows}] for chat, focused,
// workbench and custom. `shows` lists what the preview draws.
[[nodiscard]] QVariantList startingViews();
// The starting view to suggest for these interests: software development
// suggests the workbench, writing, research or organizing the focused view,
// anything else a plain chat.
[[nodiscard]] QString suggestedStartingView(const QStringList &interests);
// The Docking preset a starting view applies, or "" for none.
[[nodiscard]] QString layoutPresetFor(const QString &startingView);
[[nodiscard]] bool isStartingView(const QString &id);
// Unknown and repeated ids dropped, in the options' order.
[[nodiscard]] QStringList normalizedInterests(const QStringList &interests);
}
