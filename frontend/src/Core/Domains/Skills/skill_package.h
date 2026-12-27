#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

// One Agent Skills package: a folder with a SKILL.md (YAML front matter,
// then Markdown instructions) and optional scripts/, references/ and
// assets/. See SKILLS.md and https://agentskills.io/specification.
//
// Loading never runs anything and never trusts the text: a package is data.
// What it may do is decided by the agent's permissions, never by the skill
// (allowed-tools is read as a hint for which tools to offer, nothing more).
namespace SkillPackage
{
// Where a package came from, which sets how its text is framed for the
// model and whether a person must review it before an agent uses it.
inline const QString builtIn = QStringLiteral("built-in");   // ships with Archivist
inline const QString user = QStringLiteral("user");          // written in Archivist by the person
inline const QString imported = QStringLiteral("imported");  // copied in from elsewhere
inline const QString library = QStringLiteral("library");    // found in a Library (.agents/skills)
// A Toolsmith candidate under evaluation (Improvement/IMPROVEMENT.md):
// only in a process started with ARCHIVIST_SKILL_CANDIDATES (the Lab's
// trials), never in the app, and listed only when a variant assigns it.
inline const QString candidate = QStringLiteral("candidate");

struct File
{
    QString path; // relative to the package folder, '/' separators
    qint64 bytes = 0;
};

struct Package
{
    QString name;
    QString description;
    QString license;
    QString compatibility;
    QVariantMap metadata;      // string map; archivist-* keys are ours
    QStringList allowedTools;  // a hint, never a grant
    QString body;              // the Markdown after the front matter
    QString directory;         // absolute (or a :/ resource path)
    QString source;            // built-in | user | imported | library
    QString hash;              // SHA-256 of every file, path and content: the version a run pins
    QList<File> files;         // every file but SKILL.md
    QStringList problems;      // the package can't be used
    QStringList warnings;      // usable, but worth fixing

    [[nodiscard]] bool valid() const
    {
        return problems.isEmpty() && !name.isEmpty();
    }
    // A short, stable version for people: the first 12 hex digits of hash.
    [[nodiscard]] QString version() const
    {
        return hash.left(12);
    }
    // Built-in and the person's own skills are trusted instructions; imported
    // and Library skills are someone else's text until a person reviews them.
    [[nodiscard]] bool trusted() const
    {
        return source == builtIn || source == user;
    }
    // {name, description, source, trusted, version, hash, license,
    // compatibility, metadata, allowedTools, files [{path, bytes}],
    // directory, problems, warnings, bodyLines}
    [[nodiscard]] QVariantMap toMap() const;
};

// Splits SKILL.md text into front matter and body. Returns false (with a
// message) when there is no front matter or it isn't valid YAML.
bool parseSkillMd(const QString &text, QVariantMap *frontMatter, QString *body, QString *error);

// Reads and validates the package in `directory`: the spec's name rules
// (1-64 of a-z, 0-9 and single hyphens, matching the folder), description
// 1-1024 characters, compatibility up to 500, metadata a string map; every
// file inside the folder (no links out, no "..") and under the size caps;
// body under 500 lines and about 5,000 tokens (a warning past that).
// Markdown links to files in the package must point at files that exist.
[[nodiscard]] Package load(const QString &directory, const QString &source);

// Agent Skills name rules, for editors and imports.
[[nodiscard]] bool validName(const QString &name);

// A file of the package as text (UTF-8, at most maxBytes), or an error.
// `relativePath` must be one of package.files.
[[nodiscard]] QString readFile(const Package &package, const QString &relativePath, qint64 maxBytes, QString *error);
}
