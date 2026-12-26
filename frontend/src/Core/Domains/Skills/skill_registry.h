#pragma once

#include "skill_package.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Where skills come from and which ones a run sees. See SKILLS.md.
//
//   built-in   :/archivist/skills/<name>        trusted, ships with the app
//   user       <profile data>/skills/<name>     the person's own; imported
//                                               ones carry .archivist-skill.json
//   library    <Library>/.agents/skills/<name>  a project's own skills; text
//              <Library>/.archivist/skills/<name>  from the Library, untrusted
//
// A later source never replaces an earlier one with the same name: a
// Library can't shadow a built-in or the person's skill.
namespace SkillRegistry
{
struct Roots
{
    QString builtIn = QStringLiteral(":/archivist/skills");
    QString user;        // empty: <AppProfile::dataLocation()>/skills
    QString libraryRoot; // empty: no Library skills
    // Toolsmith candidates being evaluated; empty: $ARCHIVIST_SKILL_CANDIDATES
    // (unset in the app, so none). Searched last: a candidate never shadows.
    QString candidates;
};

// Every package found, valid or not, in source order then by name. Cached
// per root until a SKILL.md there changes.
[[nodiscard]] QList<SkillPackage::Package> discover(const Roots &roots);
[[nodiscard]] QString userDirectory();

// An agent's skills (agents.skills_config):
//   mode      auto      the assigned skills, plus others whose name and
//                       description match the message (best first, within
//                       the budget); a message that matches none lists none
//             assigned  only the assigned skills
//             off       none
//   assigned  skill names, always listed first
//   pinned    {name: hash}: run exactly this version; a changed skill is
//             withheld with a reason instead of silently running new text
struct Config
{
    QString mode = QStringLiteral("auto");
    QStringList assigned;
    QVariantMap pinned;
    [[nodiscard]] QVariantMap toMap() const;
};
// Validates a stored or edited config. Unknown keys are dropped; a bad mode
// or a name that breaks the naming rules is refused.
[[nodiscard]] std::optional<Config> normalize(const QVariant &value, QString *error = nullptr);

struct Choice
{
    SkillPackage::Package package;
    QString state;  // listed | loaded | withheld
    QString reason; // assigned | matched | invoked | budget | unmatched | pinned_changed | invalid | untrusted | off | not_assigned
};

struct Selection
{
    QList<Choice> choices;
    // The <skills> block for the instructions ("" when nothing is listed),
    // and invoked skills' instructions, already framed.
    QString catalogText;
    QString loadedText;
    [[nodiscard]] QList<SkillPackage::Package> listed() const;
    [[nodiscard]] QVariantMap toMap() const; // for the skills.resolved event
};

struct SelectRequest
{
    Config config;
    QString message;
    int maxListed = 8;        // the model profile's budget
    int descriptionChars = 300;
    int maxLoadedChars = 12000; // explicit invocation preloads up to this
    bool libraryReadable = false; // Library skills need library.read
};

// Deterministic: no model call. Explicit invocation ("/name", "use the
// name skill") loads that skill's instructions into this turn.
[[nodiscard]] Selection select(const QList<SkillPackage::Package> &available, const SelectRequest &request);

// The package of that name the run could see, or one with problems.
[[nodiscard]] const SkillPackage::Package *find(const QList<SkillPackage::Package> &available, const QString &name);
// A pointer into a temporary list would dangle: keep the list in a local.
const SkillPackage::Package *find(QList<SkillPackage::Package> &&, const QString &) = delete;

// How a package's instructions reach a model: trusted text as is; other
// text inside a frame that says it comes from someone else and grants
// nothing.
[[nodiscard]] QString framedInstructions(const SkillPackage::Package &package);

// Copies a valid package folder into the user directory as an imported
// skill, recording where it came from. Refuses links, files outside the
// folder, invalid packages and a name already taken (unless `replace` and the
// existing one is also imported). Returns the stored package.
SkillPackage::Package import(const QString &sourceDirectory, bool replace, QString *error);
// Writes a skill as a folder under `destinationDirectory`. Returns the
// folder path, or "" with `error`.
QString exportTo(const SkillPackage::Package &package, const QString &destinationDirectory, QString *error);
// Creates or overwrites the person's own skill <user>/<name>/SKILL.md.
SkillPackage::Package saveUserSkill(const QString &name, const QString &description, const QString &body, QString *error);
}
