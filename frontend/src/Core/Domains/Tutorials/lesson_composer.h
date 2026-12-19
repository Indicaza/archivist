#pragma once

#include "Core/Domains/Capabilities/capability_registry.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

// Lessons the AI composes from registered capability actions.
//
// The model proposes a sequence of action ids with its own short titles and
// explanations. compose() turns that into an ordinary Lesson,
// deterministically, or refuses it with every problem and the actions that
// would work instead. Nothing is half-built: a lesson either validates in
// full, exactly as a built-in lesson does, or doesn't exist.
//
// The app's live state shapes the lesson:
//   - a precondition that doesn't hold and that no earlier step makes true
//     gets the registered action that produces it, inserted before the step
//     (the folder before the terminal), and reported as added;
//   - a step whose success state already holds is reported as already done.
//     It stays in the lesson, and the runner skips it while it still holds,
//     so the lesson adapts again if things change before it runs.
//
// Composed lessons are temporary (Composed, in memory) until the person
// saves one; TutorialStore keeps saved ones in the profile's settings.
namespace Tutorials::Compose
{
inline constexpr int maximumSteps = 12;

struct StepRequest
{
    // A registered action id ("workspace.panels.split").
    QString action;
    // Its parameters by name.
    QVariantMap arguments;
    // The model's words; empty uses the action's own.
    QString title;
    QString explanation;
};

struct Request
{
    QString title;
    QString summary;
    QList<StepRequest> steps;
};

struct Issue
{
    // 1-based step of the request; 0 for the lesson as a whole.
    int step = 0;
    QString action;
    QString reason;
    QStringList alternatives;

    [[nodiscard]] QVariantMap toVariant() const;
};

struct Result
{
    bool ok = false;
    Lesson lesson;
    QList<Issue> errors;
    // Prerequisite steps Archivist added: [{beforeStep, action, title, because}].
    QVariantList added;
    // Steps whose success already holds now: [{step, action, title, reason}].
    QVariantList alreadyDone;
};

// The id a composed lesson's links use: "composed-" + a short hash of the
// request, so the same request gives the same lesson.
[[nodiscard]] QString lessonIdFor(const Request &request);
[[nodiscard]] Result compose(const Request &request, const Capabilities::Registry &registry, const QHash<QString, bool> &states);
} // namespace Tutorials::Compose

// The composed lessons this run knows: temporary ones, and saved ones the
// app loaded at start. Thread safe; the AI composes on its own thread and
// the lesson runner reads on the UI thread.
namespace Tutorials::Composed
{
void add(const Lesson &lesson, bool saved);
[[nodiscard]] std::optional<Lesson> find(const QString &lessonId);
[[nodiscard]] bool isSaved(const QString &lessonId);
// Marks it saved; false when unknown.
bool markSaved(const QString &lessonId, bool saved);
void remove(const QString &lessonId);
[[nodiscard]] QList<Lesson> saved();
void clear();
} // namespace Tutorials::Composed

// The running lesson, as the app last reported it, for help_session.
// Thread safe. Read-only for the AI: the person controls a lesson.
namespace Tutorials::Session
{
void report(const QVariantMap &status);
[[nodiscard]] QVariantMap current();
void clear();
} // namespace Tutorials::Session
