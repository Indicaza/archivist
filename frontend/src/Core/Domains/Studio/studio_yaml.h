#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>
#include <optional>

// The YAML that Studio definitions are written in (see STUDIO.md beside
// this file). It is a deliberately small subset, enough for configuration a
// person edits by hand, with errors that say where and why:
//
//   maps          key: value, nested by indentation (spaces only)
//   lists         "- item", including "- key: value" maps
//   one-line      [a, b] and {a: 1}
//   scalars       text, "quoted" and 'quoted' text, whole and decimal
//                 numbers, true/false, null (or ~, or nothing)
//   long text     | (keeps line breaks) and > (folds them), with - or +
//   comments      # to the end of the line
//
// Not supported, and refused with a message rather than misread: tabs for
// indentation, anchors and aliases (& *), tags (!), several documents in one
// file (---), keys that aren't plain text, and multi-line one-line forms.
//
// Parsed values are the same QVariants JSON gives (QVariantMap, QVariantList,
// QString, qlonglong, double, bool, nullptr), so a parsed definition goes
// straight to the validators that read JSON.
namespace StudioYaml
{
struct Error
{
    int line = 0;   // 1-based; 0 when the text as a whole is the problem
    int column = 0; // 1-based
    QString message;
};

[[nodiscard]] std::optional<QVariant> parse(const QString &text, Error *error = nullptr);

// Writes a value as YAML. Map keys come out in `keyOrder` first (a key
// appears in that order wherever it occurs), then alphabetically, so the
// same value always produces the same text. Text with line breaks is
// written as a | block.
[[nodiscard]] QString write(const QVariant &value, const QStringList &keyOrder = {});
}
