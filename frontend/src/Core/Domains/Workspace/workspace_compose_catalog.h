#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace Workspace::Compose
{
inline constexpr int kMaximumSlots = 6;
inline constexpr int kMaximumItemsPerSlot = 8;
inline constexpr int kMaximumItems = 16;

struct Template
{
    QString id;
    QString name;
    int version = 1;
    QString description;
    QJsonObject recipe;
};

// Built-in templates, then the ones a person or Archivist saved
// (setCustomTemplates). A saved template can't take a built-in's id.
[[nodiscard]] QList<Template> templates();
[[nodiscard]] const QList<Template> &builtInTemplates();
// Replaces the saved templates (the App loads them from the profile).
// Recipes that fail checkTemplate are left out.
void setCustomTemplates(const QList<Template> &templates);
// "" when `recipe` is a usable template; otherwise what is wrong with it.
// A template is plain JSON a person can edit:
//   {id, name, version, description,
//    slots: [{name, holds: [word...], items: [{kind, reference?}...]}],
//    tree:  {row|column: [{slot, weight} | {row|column: [...], weight}]}}
// Slot items are semantic ("the chat", "the Studio graph"), never ids, so a
// template binds to the current conversation, agent or swarm when applied.
[[nodiscard]] QString checkTemplate(const QJsonObject &recipe);
[[nodiscard]] QStringList templateIds();
[[nodiscard]] QStringList strategies();
[[nodiscard]] QStringList holdWords();
} // namespace Workspace::Compose
