#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

// The compatibility adapter for Agent definitions written before format 2
// (schema 29). It is the only code that reads the old behavioural fields:
//
//   description, identity {personality, temperament, voice, backstory},
//   profession {jobTitle, mission, expertise, responsibilities,
//   successCriteria, limitations}, doctrine, outputContract {responseStyle,
//   verbosity, formattingRules, codeOutputPreferences, citationRequirements,
//   followUpBehavior}, systemInstructions
//
// and folds them into the three documents a person edits now: role,
// personality text and instructions (AGENT_MODEL.md, "Migration").
//
// Every authored value is carried over, under a plain heading, in a fixed
// order, so consolidating twice gives the same text. A value that is
// exactly the text Archivist used to fill in for every new Agent is an
// inherited default, not the person's: it is left out of a custom Agent
// (it would otherwise compete with the personality the person wrote) and
// listed in `inheritedDefaults`. The old columns are never rewritten, so
// the original is always there to review in the editor's Advanced section.
namespace AgentLegacy
{
struct Consolidated
{
    QString role;
    QString personality;
    QString instructions;
    // Legacy fields left out because they equal an old application default.
    QStringList inheritedDefaults;
    // Legacy fields whose text was carried into the new documents.
    QStringList carried;
};

// `legacy` holds any of the old keys, shaped as AgentRepository returned
// them before format 2. `builtIn`: the Archivist Default Agent, whose
// defaults were its own explicit definition.
[[nodiscard]] Consolidated consolidate(const QVariantMap &legacy, bool builtIn);

// True when `definition` carries old behavioural keys and no format 2 ones.
[[nodiscard]] bool isLegacy(const QVariantMap &definition);

// The old keys of a legacy definition, for the review view.
[[nodiscard]] QVariantMap legacyFields(const QVariantMap &definition);

// The built-in Archivist assistant's own definition, used when its stored
// legacy fields are the untouched seed (a person who edited it keeps their
// edit, consolidated like any other).
[[nodiscard]] QString builtInRole();
[[nodiscard]] QString builtInPersonality();
[[nodiscard]] QString builtInInstructions();

// The values Archivist used to fill in for every new Agent (pre format 2).
// Recognising them is how a migration tells an inherited default from text
// a person wrote.
[[nodiscard]] QVariantMap oldIdentityDefaults();
[[nodiscard]] QVariantMap oldProfessionDefaults();
[[nodiscard]] QVariantMap oldOutputContractDefaults();
[[nodiscard]] QString oldSystemInstructions();
}
