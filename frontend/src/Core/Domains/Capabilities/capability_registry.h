#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>

// What Archivist can do, described once for everything that explains,
// teaches or operates the app: lessons, conversational help, the AI's
// tools, and later agents and plugins. See README.md beside this file.
//
// A capability is a feature a person would name ("Terminal", "Panels"). Its
// actions are the things they can do with it, each with:
//
//   identity      a stable semantic id ("workspace.panels.split"), never a
//                 selector or a coordinate
//   purpose       title, summary, and one short instruction for a person
//   parameters    typed inputs ({panel} in target and argument)
//   requires      states that must hold first (preconditions)
//   produces      the state that holds once it's done (the success check)
//   target        the TutorialTarget id to highlight
//   operation     how Archivist performs it, one of operations(); empty
//                 when only the person can
//   permission    "arrange" (Archivist may do it when asked) or "person"
//   reversibility "undoable" (Put back / Undo reverses it) or "persistent"
//   sideEffects   what changes, in plain words
//
// States are named booleans about the live app ("folder-open"). The app
// evaluates them (qml/App/Capabilities/CapabilityState.qml) and reports
// them here (LiveState), so code off the UI thread, like the AI's tools,
// can read them without guessing.
//
// The built-in capabilities are capabilities.json. Components and plugins
// add theirs with registerCapability(); the same validation applies.
namespace Capabilities
{
struct Parameter
{
    QString name;
    // "enum" or "string".
    QString type = QStringLiteral("string");
    // For enum: the allowed values, or one value naming a source the
    // registry resolves ("shell.panels": the rail's panel ids).
    QStringList values;
    QString summary;
    bool required = true;
};

struct Action
{
    QString id;
    QString capabilityId;
    QString title;
    QString summary;
    QString instruction;
    QString target;
    QString fallback;
    QStringList preconditions; // "requires" in JSON
    QString produces;
    QString operation;
    QString argument;
    QString narration;
    QString permission;
    QString reversibility;
    QString sideEffects;
    QList<Parameter> parameters;

    // Archivist may do it for the person (Execute), after they asked.
    [[nodiscard]] bool performable() const { return !operation.isEmpty() && permission == QLatin1String("arrange"); }
    // Archivist may show it on a practice arrangement and put it back.
    [[nodiscard]] bool demonstrable() const { return performable() && reversibility == QLatin1String("undoable"); }
};

struct State
{
    QString id;
    QString summary;
    // Why it doesn't hold, for a person: "No project folder is open."
    QString unmet;
};

struct Capability
{
    QString id;
    QString title;
    QString summary;
    // The domain that owns it ("Workspace", or a plugin's id).
    QString owner;
    QStringList keywords;
    QList<Action> actions;
};

struct Registry
{
    QList<State> states;
    QList<Capability> capabilities;
    QStringList errors;

    [[nodiscard]] const Capability *capability(const QString &id) const;
    [[nodiscard]] const Action *action(const QString &id) const;
    [[nodiscard]] const State *state(const QString &id) const;
    [[nodiscard]] QStringList stateIds() const;
};

// How Archivist performs an action. TutorialPlayer.qml handles each:
//   home, workspace   show Home / the workspace
//   panel <id>        open a side panel
//   split             add an empty panel on the right (a workspace intent)
//   terminal          press New terminal: an idle terminal, runs nothing
[[nodiscard]] QStringList operations();
[[nodiscard]] QStringList permissions();
[[nodiscard]] QStringList reversibilities();

// Values a parameter source names ("shell.panels"), from the code that owns
// them; empty for an unknown source.
[[nodiscard]] QStringList resolveValues(const QString &source);
// The allowed values of an enum parameter, sources resolved.
[[nodiscard]] QStringList allowedValues(const Parameter &parameter);

[[nodiscard]] Registry parse(const QByteArray &json);
// Unique ids, known states, operations, permissions and reversibility,
// parameters used in target/argument, text a person reads, and nothing a
// person must do (credentials, choosing a folder) marked as Archivist's.
[[nodiscard]] QStringList validate(const Registry &registry);

// capabilities.json plus everything registered since, validated. Thread
// safe; returns a copy.
[[nodiscard]] Registry shared();
// Adds a component's or plugin's capability. Refused (false, with why)
// when its id is taken or it doesn't validate against the registry.
bool registerCapability(const Capability &capability, QString *error = nullptr);

// An action with its parameters filled in: {panel} replaced in target and
// argument. Fails (nullopt, with why) for a missing or disallowed value.
[[nodiscard]] std::optional<Action> bind(const Action &action, const QVariantMap &arguments, QString *error = nullptr);

[[nodiscard]] QVariantMap toVariant(const Action &action);
[[nodiscard]] QVariantMap toVariant(const Capability &capability);

// The app's live state, as the UI last reported it. Thread safe.
namespace LiveState
{
void report(const QHash<QString, bool> &states);
// Empty until the app reports (tests, a headless runtime).
[[nodiscard]] QHash<QString, bool> snapshot();
[[nodiscard]] bool reported();
void clear();
} // namespace LiveState

// What an action needs that doesn't hold now, by state id, from a
// snapshot. Empty when it can run, or when nothing was reported.
[[nodiscard]] QStringList unmetRequirements(const Action &action, const QHash<QString, bool> &states);
} // namespace Capabilities
