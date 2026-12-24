#pragma once

#include <QString>
#include <QVariantMap>
#include <optional>

// Personality shells as readable, versioned text files a person can edit
// (agents/personalities/<id>.md at the repository root; see the README there).
//
// A file is Markdown with a short header between --- lines:
//
//   ---
//   id: worker              same as the file name, letters, digits and -
//   version: 3              a whole number the author raises on each change
//   title: Careful worker   optional
//   role: Implementer       optional: becomes the Agent's role
//   summary: ...            optional: a line for lists; not sent to models
//   extensions: {"hexaco": {...}}   optional, one line of JSON
//                           (personality_extensions.h)
//   ---
//   # Personality           optional sections; without them the whole
//   Who the Agent is.       body is the instructions
//   # Instructions
//   How it works.
//
// The body is only behaviour and role. Permissions, budgets, tools,
// memory and the task itself come from elsewhere (the Agent's policy, the
// harness, the tool catalog, retrieval, the assignment), so editing a
// personality can never widen what an Agent may do.
//
// sha256 covers the whole file with line endings made LF, so a run records
// exactly which text it used, and a harness that locks {version, sha256}
// refuses a file that changed without a new version.
namespace PersonalityAssets
{
// {id, version, title, role, summary, personality, instructions,
// extensions, sha256}
[[nodiscard]] std::optional<QVariantMap> parse(const QString &text, QString *error = nullptr);

// The file for `personality` ({id, version, title, role, summary,
// personality, instructions, extensions}), always with both sections.
// parse(write(x)) gives back x's texts exactly (trimmed): a line of the
// text that looks like a section heading, "# Instructions" say, is written
// with a backslash before it ("\# Instructions", which Markdown shows as
// the same heading text) and read back without it.
[[nodiscard]] QString write(const QVariantMap &personality);

// <directory>/<id>.md, parsed, with its id checked against the file name.
[[nodiscard]] std::optional<QVariantMap> load(const QString &directory, const QString &id, QString *error = nullptr);

// The parts of an Agent definition (format 2) a file sets: role,
// personality {text} and instructions.
[[nodiscard]] QVariantMap agentFields(const QVariantMap &personality);
}
