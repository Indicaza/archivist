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
//   role: Implementer       optional: becomes the Agent's job title
//   summary: ...            optional: becomes the Agent's mission
//   ---
//   The body: who this Agent is and how it works, in plain words.
//
// The body is only personality and role. Permissions, budgets, tools,
// memory and the task itself come from elsewhere (the Agent's policy, the
// harness, the tool catalog, retrieval, the assignment), so editing a
// personality can never widen what an Agent may do.
//
// sha256 covers the whole file with line endings made LF, so a run records
// exactly which text it used, and a harness that locks {version, sha256}
// refuses a file that changed without a new version.
namespace PersonalityAssets
{
// {id, version, title, role, summary, instructions, sha256}
[[nodiscard]] std::optional<QVariantMap> parse(const QString &text, QString *error = nullptr);

// <directory>/<id>.md, parsed, with its id checked against the file name.
[[nodiscard]] std::optional<QVariantMap> load(const QString &directory, const QString &id, QString *error = nullptr);

// The parts of an Agent definition a personality sets: systemInstructions
// and, when given, profession.jobTitle and profession.mission.
[[nodiscard]] QVariantMap agentFields(const QVariantMap &personality);
}
