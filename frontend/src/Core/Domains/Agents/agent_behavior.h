#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// The behaviour compiler: one format 2 Agent definition in, the Agent's part
// of a model's instructions out. Every surface that runs an Agent uses it
// (Workbench chat, direct conversations, the Studio's private
// conversations and tests, delegated tasks and harness members), so one
// Agent keeps one identity everywhere. Each mode still wraps the result in
// its own trusted runtime instructions and tool contracts (ai_runtime.cpp,
// task_prompt.cpp); those are not repeated here.
//
// Sections, in order (AGENT_MODEL.md, "How behaviour is compiled"):
//
//   identity      "You are <name>." and the role         authored
//   personality   the person's personality text          authored
//   tuning        each enabled extension's guidance      generated
//   instructions  the person's working instructions       authored
//   integrity     character never changes what is         runtime
//                 reported about actions and evidence
//
// A blank definition compiles to the identity line alone, so a new Agent
// is neutral. Tuning yields to the personality text where the two disagree,
// and says so in one line; the integrity section appears only when there
// is character to keep separate from facts. The compiler is deterministic:
// the same definition always gives the same text.
namespace AgentBehavior
{
struct Section
{
    QString id;     // identity | personality | tuning | instructions | integrity
    QString title;  // for the preview
    QString origin; // authored | generated | runtime
    QString text;
    // tuning: the extension each block of lines came from.
    QStringList sources;
};

struct Compiled
{
    QList<Section> sections;
    QString text;
    int estimatedTokens = 0;
    // Extensions stored on the definition that this build can't interpret.
    QStringList inertExtensions;
};

// `definition`: name, role, personality {text, extensions}, instructions
// (AgentPortable::canonical for anything that may be older).
[[nodiscard]] Compiled compile(const QVariantMap &definition);

// compile() for the editor's preview: {sections [{id, title, origin,
// text, sources}], text, estimatedTokens, inertExtensions}.
[[nodiscard]] QVariantMap preview(const QVariantMap &definition);

// A rough count for showing how much a definition costs per request:
// about four characters a token, never zero for non-empty text.
[[nodiscard]] int estimateTokens(const QString &text);
}
