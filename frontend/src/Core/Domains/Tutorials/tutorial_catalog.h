#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Archivist's lessons and the capabilities they teach (onboarding
// milestone 3). Plain data, no state: the built-in catalog is
// lessons.json, compiled in as a resource. TutorialStore (App) runs a
// lesson; the shared overlay draws it.
//
// In Guide, the default, a lesson never acts for the person: each step
// points at a control by its target id (a TutorialTarget in QML) and waits
// for a condition the person makes true, or for Next. A step may also carry
// a demo, an action from demoActions() that Archivist performs when the
// person asks it to Demonstrate (on a practice arrangement that is put back
// afterwards) or to do the steps for them (Execute). Credentials are never
// part of a demo: a step on a key field is always the person's. Targets carry geometry only: no lesson, step or
// condition can read a field's text, so a key typed into a highlighted
// field stays out of tutorial state.
//
// scripts/check-tutorials.mjs fails CI when a lesson names a target or a
// condition the app no longer has. See README.md beside this file.
namespace Tutorials
{
// What Archivist does for a step when it demonstrates or performs a lesson.
struct Demo
{
    // One of demoActions(); empty when the step is always the person's.
    QString action;
    // The panel for "panel".
    QString argument;
    // What the card says while it happens ("Opening the sidebar.").
    QString narration;

    [[nodiscard]] bool isEmpty() const { return action.isEmpty(); }
};

struct Step
{
    QString id;
    // TutorialTarget id to highlight, or "" for a centred card.
    QString target;
    QString title;
    QString body;
    // A condition id from conditionIds(). "always" waits for Next. A step
    // whose condition already holds when it starts is skipped.
    QString doneWhen = QStringLiteral("always");
    // Shown when the target isn't on screen: another way to do the step.
    QString fallback;
    Demo demo;
};

struct Lesson
{
    QString id;
    // "tour" (the quick tour), "chapter" (a deep-tour chapter) or "task".
    QString kind;
    QString chapter;
    QString title;
    QString summary;
    QStringList capabilities;
    QStringList keywords;
    QList<Step> steps;
};

struct Capability
{
    QString id;
    QString title;
    QString summary;
};

struct Catalog
{
    QList<Capability> capabilities;
    QList<Lesson> lessons;
    // Why the data was refused or what's wrong with it; empty when valid.
    QStringList errors;

    [[nodiscard]] const Lesson *lesson(const QString &id) const;
};

// Every condition a step can wait for. TutorialOverlay.qml evaluates each.
[[nodiscard]] QStringList conditionIds();
[[nodiscard]] QStringList lessonKinds();
// Every demo action. TutorialPlayer.qml performs each:
//   home, workspace     show Home / the workspace
//   panel <id>          open a sidebar panel
//   split               add an empty panel on the right (a workspace step
//                       that Put back undoes)
//   terminal            open an idle terminal; it runs nothing. Only when
//                       doing the steps for the person: a demonstration
//                       describes it instead, since terminals stay open
//   simulate            describe only; nothing changes. When doing the steps
//                       for the person, the step stays theirs
[[nodiscard]] QStringList demoActions();

// The lesson card fits one short line per step.
inline constexpr int maxStepTitleLength = 40;
inline constexpr int maxStepBodyLength = 90;
// The run modes: guide (point and wait), demonstrate (show it on a practice
// arrangement, put back afterwards), execute (do it for real).
[[nodiscard]] QStringList modes();
// Whether any step of the lesson has a demo.
[[nodiscard]] bool demonstrable(const Lesson &lesson);

// Reads catalog JSON. Structural problems and validate() findings go to
// errors; a lesson with errors is still returned so a test can name it.
[[nodiscard]] Catalog parse(const QByteArray &json);
// Unique ids, known kinds and conditions, capabilities that exist, at
// least one step per lesson, and text on every step.
[[nodiscard]] QStringList validate(const Catalog &catalog);
// The catalog compiled into the app.
[[nodiscard]] const Catalog &builtIn();

// Lessons whose title, summary, keywords or capability titles contain
// every word of the query (case-insensitive), title matches first. An
// empty query returns every lesson in catalog order.
[[nodiscard]] QList<Lesson> search(const Catalog &catalog, const QString &query);

// For questions in a person's own words ("how do I get a terminal next
// to my notes?"): lessons scored by the question's words they mention as
// whole words (title 3, keywords 2, summary, chapter, capability and step
// titles 1), best first, at most `limit`. Short and common words are
// ignored. Only relevant lessons come back, never filler: a lesson needs at
// least minimumRelevantScore, a third of the question's words, and half the
// best lesson's score. An empty result means no lesson answers it.
inline constexpr int minimumRelevantScore = 3;

struct Ranked
{
    Lesson lesson;
    int score = 0;
    // Share of the question's words the lesson mentions, 0..1.
    double relevance = 0;
    QStringList matchedWords;
};

[[nodiscard]] QList<Ranked> rankScored(const Catalog &catalog, const QString &question, int limit);
[[nodiscard]] QList<Lesson> rank(const Catalog &catalog, const QString &question, int limit);

// The link that opens a lesson in the overlay from a chat message.
[[nodiscard]] QString lessonLink(const QString &lessonId);
// The link that starts the lesson as a demonstration (lessonLink + "/watch").
[[nodiscard]] QString watchLink(const QString &lessonId);
// The link that offers to do the lesson for the person (lessonLink + "/do").
// It opens the lesson with "Do it for me" asking first; nothing happens
// until the person presses Do it.
[[nodiscard]] QString doLink(const QString &lessonId);

// One lesson as catalog JSON, and back (saved composed lessons).
[[nodiscard]] QJsonObject lessonToJson(const Lesson &lesson);
[[nodiscard]] Lesson lessonFromJson(const QJsonObject &object);

[[nodiscard]] QVariantMap toVariant(const Step &step);
[[nodiscard]] QVariantMap toVariant(const Lesson &lesson);
}
