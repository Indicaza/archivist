#pragma once

#include "studio_yaml.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <optional>

// The Studio document: the one draft every Studio surface edits (the graph,
// the YAML editor, the inspector, Archivist's studio_* tools and test runs).
// See STUDIO.md beside this file.
//
//   contract        "archivist.studio"
//   version         1
//   harness         an archivist.harness v1 definition exactly as the
//                   runtime reads it (Orchestration/harness_spec.h): members,
//                   connections, objective, libraries, limits. Nothing is
//                   added to it, so what validates here runs as written.
//   personalities   {id: {version, title, role, summary, text,
//                   instructions, extensions}}: the behaviour of each member
//                   built here (text is its personality; extensions as in
//                   Agents/personality_extensions.h), written as the
//                   personality asset files the runtime reads
//                   (Agents/personality_assets.h)
//   sketch          {connections: [{from, to, kind, note}]}: relationships a
//                   person drew that the runtime can't execute yet (informs).
//                   They are shown, explained and never run.
//   variants        {"<member>.<field>": [{name, value}]}: saved alternatives
//                   of personality, instructions, role and summary text
//   identities      {member: uid}: each member's immutable identity, which
//                   its private conversations belong to. A rename keeps it,
//                   a removal drops it, and an agent added under a freed
//                   handle gets a new one. A member bound to a saved Agent
//                   is that Agent (its id). Not part of definitionHash.
//   presentation    {nodes: {member: {x, y}}, camera: {x, y, zoom}, snap}:
//                   where things are drawn. Never read by the runtime.
//
// A document is always kept, valid or not: validate() says whether it can
// run and why not, in terms of the agent or relationship to fix.
//
// References name what is being edited: "@swarm", "@worker",
// "@worker.personality" (fields: personality, role, summary, engine, tools,
// memory) and "@lead->worker" (a relationship; "@lead->worker:reviews" when
// two kinds join the same pair).
namespace StudioDocument
{
inline const QString contractName = QStringLiteral("archivist.studio");
inline constexpr int contractVersion = 1;
// World units between grid lines the graph snaps to.
inline constexpr double gridStep = 5;

// An empty Studio document.
[[nodiscard]] QVariantMap blank(const QString &title);

// ---- YAML ------------------------------------------------------------------

// The definition as YAML: harness, personalities, sketch and variants.
// `withPresentation` adds where things are drawn (for export).
[[nodiscard]] QString toYaml(const QVariantMap &document, bool withPresentation = false);
// Reads a Studio document, or a bare archivist.harness definition (which
// becomes the harness of a new document). Parts the text doesn't carry
// (presentation, and personalities for a bare harness) are kept from `base`.
// Only the shape is checked here; validate() judges the content.
[[nodiscard]] std::optional<QVariantMap> fromYaml(const QString &text, const QVariantMap &base, StudioYaml::Error *error = nullptr);
// A harness file and the personality assets its members name
// (agents/harnesses/x.json with agents/personalities), as a document.
[[nodiscard]] std::optional<QVariantMap> fromHarnessFile(const QVariantMap &harness, const QString &personalityDirectory, QString *error = nullptr);

// ---- validation ------------------------------------------------------------

// {severity: error|warning|note, target: a reference, path, message, hint}
struct Validation
{
    // No errors: the runtime can execute the harness as written.
    bool executable = false;
    // The normalized harness (HarnessSpec::parse) when executable.
    QVariantMap spec;
    QVariantList issues;
};
[[nodiscard]] Validation validate(const QVariantMap &document);

// The personality assets as files: {id: Markdown text}, in the format
// PersonalityAssets reads. Members bound to an existing Agent have none.
[[nodiscard]] QHash<QString, QString> personalityFiles(const QVariantMap &document);
// SHA-256 of the definition (harness, personalities, sketch, variants),
// without presentation: two documents that would run the same are equal.
[[nodiscard]] QString definitionHash(const QVariantMap &document);

// ---- reading ---------------------------------------------------------------

[[nodiscard]] QVariantList members(const QVariantMap &document);
[[nodiscard]] QVariantMap member(const QVariantMap &document, const QString &memberId);
[[nodiscard]] QStringList memberIds(const QVariantMap &document);
// Executable connections followed by sketched ones, each with
// {id: "from->to:kind", executable}.
[[nodiscard]] QVariantList connections(const QVariantMap &document);

struct Target
{
    QString kind;   // swarm | agent | field | relationship
    QString member;
    QString field;  // personality | role | summary | engine | tools | memory
    QString from;
    QString to;
    QString relation; // delegates | reviews | informs, or "" for the only one
};
[[nodiscard]] std::optional<Target> parseTarget(const QString &reference);
// The connection id ("from->to:kind") a relationship reference names, or "".
[[nodiscard]] QString connectionIdFor(const QVariantMap &document, const Target &target);
// "Reviewer · personality", "Lead → Worker · delegates", "The whole swarm".
[[nodiscard]] QString targetLabel(const QVariantMap &document, const QString &reference);
// The text fields that have variants: personality, role, summary.
[[nodiscard]] QStringList variantFields();
// The personality asset a built member uses: {name, role, summary, text,
// instructions, extensions, version}; empty for a bound member.
[[nodiscard]] QVariantMap memberPersonality(const QVariantMap &document, const QString &memberId);
[[nodiscard]] QString fieldText(const QVariantMap &document, const QString &memberId, const QString &field);
// [{name, value, active}] for "<member>.<field>"; active marks the one equal
// to the field's current text.
[[nodiscard]] QVariantList variantsOf(const QVariantMap &document, const QString &memberId, const QString &field);

// The graph the viewport draws, with no layout or styling decisions in it:
// {nodes: [{id, name, role, summary, provider, model, coordinator, bound,
// permissions, scopes, x, y, placed, issues, severity, variantCount}],
// edges: [{id, from, to, kind, executable, capabilities, share, maxRounds,
// note, issues, severity}]}.
[[nodiscard]] QVariantMap graph(const QVariantMap &document, const Validation &validation);

// What changed between two documents, for people: [{target, label, change:
// added|removed|changed, field, before, after}].
[[nodiscard]] QVariantList diff(const QVariantMap &before, const QVariantMap &after);
}

// Every edit to a Studio document is one of these commands, whoever makes it
// (a drag in the viewport, an inspector field, Archivist's studio_edit
// tool). A command either returns a new document or changes nothing and
// says why. Commands never validate the harness as a whole: an edit that
// leaves the draft unable to run is still an edit, and validate() reports it.
//
//   agent.add          {name, id?, role?, summary?, personality?, provider?,
//                       model?, permissions?, libraries?, x?, y?, coordinator?}
//   agent.remove       {id}
//   agent.rename       {id, newId}
//   agent.set          {id, field, value}   field: name, role, summary,
//                      personality, provider, model, maxOutputTokens,
//                      temperature, permissions, libraries, budgetMicros,
//                      maxAttempts, coordinator
//   connection.add     {from, to, kind, capabilities?, share?, maxRounds?, note?}
//   connection.set     {connection, field, value}   field: kind,
//                      capabilities, share, maxRounds, budgetMicros, note
//   connection.reverse {connection}
//   connection.remove  {connection}
//   harness.set        {field, value}   field: id, title, description,
//                      objective, objectiveTitle, acceptanceCriteria,
//                      budgetMicros, maxTasks
//   library.add        {scope, description?}
//   library.remove     {scope}
//   variant.save       {target, name, value?}  (value: the current text)
//   variant.use        {target, name}
//   variant.rename     {target, name, newName}
//   variant.remove     {target, name}
//   layout.move        {positions: {id: {x, y}}}
//   layout.recenter    {}   moves the whole graph so its middle is the origin
//   layout.arrange     {}   places every agent by who delegates to whom
//   layout.view        {camera?: {x, y, zoom}, snap?}
//   document.replace   {document}   the YAML editor's whole-document edit
namespace StudioCommands
{
struct Result
{
    bool ok = false;
    QString code;     // INVALID_COMMAND, NOT_FOUND, DUPLICATE, NO_CHANGE
    QString message;  // why not, for a person
    QVariantMap document;
    QString summary;  // "Added Reviewer", for undo and the activity line
    QStringList touched; // references the command changed
    // Presentation only (layout.*): not a change to the definition.
    bool presentationOnly = false;
};

[[nodiscard]] Result apply(const QVariantMap &document, const QVariantMap &command);
// The document with an identity for every member and none for members that
// are gone (apply() does this after every command; the store after a load).
[[nodiscard]] QVariantMap withIdentities(const QVariantMap &document);
// The member's identity ("" when it has none yet).
[[nodiscard]] QString identityOf(const QVariantMap &document, const QString &memberId);
// {op, summary, fields} for every command, for documentation and tools.
[[nodiscard]] QVariantList catalog();
}
