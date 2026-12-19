#pragma once

#include <QByteArray>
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
// A lesson never acts for the person. Each step points at a control by its
// target id (a TutorialTarget in QML) and waits for a condition the person
// makes true, or for Next. Targets carry geometry only: no lesson, step or
// condition can read a field's text, so a key typed into a highlighted
// field stays out of tutorial state.
//
// scripts/check-tutorials.mjs fails CI when a lesson names a target or a
// condition the app no longer has. See README.md beside this file.
namespace Tutorials
{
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
// to my notes?"): lessons scored by how many of the question's words they
// mention (title words count most), best first, at most `limit`. Short and
// common words are ignored. Lessons mentioning none are left out.
[[nodiscard]] QList<Lesson> rank(const Catalog &catalog, const QString &question, int limit);

// The link that opens a lesson in the overlay from a chat message.
[[nodiscard]] QString lessonLink(const QString &lessonId);

[[nodiscard]] QVariantMap toVariant(const Step &step);
[[nodiscard]] QVariantMap toVariant(const Lesson &lesson);
}
