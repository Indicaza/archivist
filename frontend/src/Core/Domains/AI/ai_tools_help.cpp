// help_lessons: Archivist's own lessons, for "how do I ... in Archivist?"
// (onboarding milestone 4: tutorials from chat).
//
// The model explains from the lessons' real steps and links the guided
// version; it never describes a control that isn't in a lesson. Opening
// the guide is the person's click on the link, which the chat hands to the
// overlay only for a lesson that exists. Nothing here changes the app.
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Capabilities/capability_registry.h"
#include "Core/Domains/Tutorials/lesson_composer.h"
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QRegularExpression>

#include <algorithm>
#include <optional>

using namespace AITools::Input;
using AITools::Context;

namespace
{
constexpr int maximumLessons = 3;

const QStringList &helpActions()
{
    static const QStringList actions{QStringLiteral("search"), QStringLiteral("list"), QStringLiteral("get")};
    return actions;
}

// What a lesson is, without its steps: enough to choose one.
QVariantMap lessonSummary(const Tutorials::Lesson &lesson)
{
    const bool watch = Tutorials::demonstrable(lesson);
    QVariantMap entry{
        {QStringLiteral("id"), lesson.id},
        {QStringLiteral("title"), lesson.title},
        {QStringLiteral("summary"), lesson.summary},
        {QStringLiteral("kind"), lesson.kind},
        {QStringLiteral("chapter"), lesson.chapter},
        {QStringLiteral("capabilities"), lesson.capabilities},
        {QStringLiteral("stepCount"), int(lesson.steps.size())},
        {QStringLiteral("modes"), QVariantMap{{QStringLiteral("guide"), true}, {QStringLiteral("watch"), watch}}},
        {QStringLiteral("guideLink"), Tutorials::lessonLink(lesson.id)},
    };
    if (watch) {
        entry.insert(QStringLiteral("watchLink"), Tutorials::watchLink(lesson.id));
    }
    return entry;
}

const QStringList &levels()
{
    static const QStringList values{QStringLiteral("beginner"), QStringLiteral("standard"), QStringLiteral("experienced")};
    return values;
}

// The whole lesson, steps included, at the person's level. One lesson,
// three depths: an experienced person gets the step titles and the quick
// way; a beginner also gets what each capability is for.
QVariantMap lessonDetail(const Tutorials::Lesson &lesson, const QString &level = QStringLiteral("standard"))
{
    QVariantMap entry = lessonSummary(lesson);
    const bool experienced = level == QLatin1String("experienced");
    QVariantList steps;
    for (const Tutorials::Step &step : lesson.steps) {
        QVariantMap row{{QStringLiteral("title"), step.title}};
        if (!experienced || step.fallback.isEmpty()) {
            row.insert(QStringLiteral("instruction"), step.body);
        }
        if (!step.fallback.isEmpty()) {
            row.insert(QStringLiteral("otherWay"), step.fallback);
        }
        steps.append(row);
    }
    entry.insert(QStringLiteral("steps"), steps);
    entry.insert(QStringLiteral("level"), level);
    if (level == QLatin1String("beginner")) {
        QVariantList background;
        const Capabilities::Registry registry = Capabilities::shared();
        for (const QString &id : lesson.capabilities) {
            if (const Capabilities::Capability *capability = registry.capability(id)) {
                background.append(QVariantMap{{QStringLiteral("title"), capability->title}, {QStringLiteral("summary"), capability->summary}});
            }
        }
        entry.insert(QStringLiteral("background"), background);
    }
    return entry;
}

// A built-in lesson, or one composed in chat.
std::optional<Tutorials::Lesson> findLesson(const QString &lessonId)
{
    if (const Tutorials::Lesson *lesson = Tutorials::builtIn().lesson(lessonId)) {
        return *lesson;
    }
    return Tutorials::Composed::find(lessonId);
}

// What the model may honestly offer beyond the curated lessons.
QVariantMap capabilities()
{
    return {
        {QStringLiteral("canListLessons"), true},
        {QStringLiteral("canComposeLesson"), true},
    };
}

const QString foundNote = QStringLiteral(
    "Explain using these steps only. Offer the guided version with a Markdown link to guideLink, "
    "for example [Walk me through it](archivist://lesson/<id>): it points at each control and waits for the person. "
    "When a lesson has a watchLink, you may also offer [Show me](archivist://lesson/<id>/watch): Archivist does the "
    "steps on a practice arrangement and puts everything back. Neither changes anything until the person clicks it.");

QVariantMap lessons(const QVariantMap &input, Context &)
{
    const Tutorials::Catalog &catalog = Tutorials::builtIn();
    const QString action = input.value(QStringLiteral("action")).toString();

    if (action == QLatin1String("list")) {
        QVariantList listed;
        QStringList chapters;
        for (const Tutorials::Lesson &lesson : catalog.lessons) {
            listed.append(lessonSummary(lesson));
            if (!lesson.chapter.isEmpty() && !chapters.contains(lesson.chapter)) {
                chapters.append(lesson.chapter);
            }
        }
        return {
            {QStringLiteral("status"), QStringLiteral("listed")},
            {QStringLiteral("lessons"), listed},
            {QStringLiteral("chapters"), chapters},
            {QStringLiteral("capabilities"), capabilities()},
            {QStringLiteral("note"), QStringLiteral("Every built-in lesson, without steps. Call again with action get and a lessonId for one lesson's steps.")},
        };
    }

    if (action == QLatin1String("get")) {
        const QString lessonId = input.value(QStringLiteral("lessonId")).toString();
        const std::optional<Tutorials::Lesson> lesson = findLesson(lessonId);
        if (!lesson) {
            return {
                {QStringLiteral("status"), QStringLiteral("not_found")},
                {QStringLiteral("lessonId"), lessonId},
                {QStringLiteral("lessons"), QVariantList{}},
                {QStringLiteral("capabilities"), capabilities()},
                {QStringLiteral("note"), QStringLiteral("No lesson has this id. Use action list to see the ids that exist; never make one up.")},
            };
        }
        return {
            {QStringLiteral("status"), QStringLiteral("found")},
            {QStringLiteral("lessons"), QVariantList{lessonDetail(*lesson, input.value(QStringLiteral("level")).toString())}},
            {QStringLiteral("capabilities"), capabilities()},
            {QStringLiteral("note"), foundNote},
        };
    }

    const QString question = input.value(QStringLiteral("question")).toString();
    QVariantList found;
    for (const Tutorials::Ranked &entry : Tutorials::rankScored(catalog, question, maximumLessons)) {
        QVariantMap detail = lessonDetail(entry.lesson, input.value(QStringLiteral("level")).toString());
        detail.insert(QStringLiteral("relevance"), entry.relevance);
        found.append(detail);
    }
    if (found.isEmpty()) {
        return {
            {QStringLiteral("status"), QStringLiteral("no_match")},
            {QStringLiteral("query"), question},
            {QStringLiteral("lessons"), QVariantList{}},
            {QStringLiteral("reason"), QStringLiteral("No built-in lesson is relevant enough to this question.")},
            {QStringLiteral("capabilities"), capabilities()},
            {QStringLiteral("note"),
             QStringLiteral("No lesson covers this. Say so plainly; don't present an unrelated lesson as the answer and don't "
                            "describe controls you can't see here. Action list shows every lesson, and Help (F1) searches them.")},
        };
    }
    return {
        {QStringLiteral("status"), QStringLiteral("found")},
        {QStringLiteral("query"), question},
        {QStringLiteral("lessons"), found},
        {QStringLiteral("capabilities"), capabilities()},
        {QStringLiteral("note"), foundNote},
    };
}

// An action as the model sees it: what it is, plus whether it can happen
// now, by the app's live state.
QVariantMap liveAction(const Capabilities::Registry &registry, const Capabilities::Action &action, const QHash<QString, bool> &states)
{
    QVariantMap entry = Capabilities::toVariant(action);
    if (states.isEmpty()) {
        return entry;
    }
    QVariantList unmet;
    for (const QString &id : Capabilities::unmetRequirements(action, states)) {
        const Capabilities::State *state = registry.state(id);
        unmet.append(QVariantMap{{QStringLiteral("state"), id}, {QStringLiteral("reason"), state ? state->unmet : QString()}});
    }
    entry.insert(QStringLiteral("availableNow"), unmet.isEmpty());
    entry.insert(QStringLiteral("unmet"), unmet);
    if (!action.produces.isEmpty()) {
        entry.insert(QStringLiteral("alreadyDone"), states.value(action.produces, false));
    }
    return entry;
}

QVariantMap capabilityList(const QVariantMap &input, Context &)
{
    const Capabilities::Registry registry = Capabilities::shared();
    const QHash<QString, bool> states = Capabilities::LiveState::snapshot();
    const QString question = input.value(QStringLiteral("question")).toString().toLower();
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    QStringList words;
    for (const QString &word : question.split(separators, Qt::SkipEmptyParts)) {
        if (word.size() >= 4) {
            words.append(word.endsWith(QLatin1Char('s')) ? word.chopped(1) : word);
        }
    }

    QVariantList found;
    for (const Capabilities::Capability &capability : registry.capabilities) {
        QStringList haystack{capability.id, capability.title, capability.summary, capability.keywords.join(QLatin1Char(' '))};
        for (const Capabilities::Action &action : capability.actions) {
            haystack << action.id << action.title << action.summary;
        }
        const QString text = haystack.join(QLatin1Char(' ')).toLower();
        const bool relevant = words.isEmpty() || std::any_of(words.cbegin(), words.cend(), [&](const QString &word) {
            return text.contains(word);
        });
        if (!relevant) {
            continue;
        }
        QVariantMap entry = Capabilities::toVariant(capability);
        QVariantList actions;
        for (const Capabilities::Action &action : capability.actions) {
            actions.append(liveAction(registry, action, states));
        }
        entry.insert(QStringLiteral("actions"), actions);
        found.append(entry);
    }

    QVariantMap live;
    for (auto it = states.cbegin(); it != states.cend(); ++it) {
        live.insert(it.key(), it.value());
    }
    return {
        {QStringLiteral("status"), found.isEmpty() ? QStringLiteral("no_match") : QStringLiteral("found")},
        {QStringLiteral("capabilities"), found},
        {QStringLiteral("liveState"), live},
        {QStringLiteral("liveStateKnown"), !states.isEmpty()},
        {QStringLiteral("note"),
         QStringLiteral("These are the only things Archivist can teach or do; never describe or promise an action that isn't listed. "
                        "permission person means only the person can do it (credentials, choosing a folder). availableNow and "
                        "alreadyDone come from the app's live state; when liveStateKnown is false, don't claim either. "
                        "This tool changes nothing.")},
    };
}

// help_compose: a lesson from registered actions, validated before it
// exists. Temporary until the person saves it from the lesson card.
QVariantMap composeLesson(const QVariantMap &input, Context &)
{
    Tutorials::Compose::Request request;
    request.title = input.value(QStringLiteral("title")).toString();
    request.summary = input.value(QStringLiteral("summary")).toString();
    for (const QVariant &value : input.value(QStringLiteral("steps")).toList()) {
        const QVariantMap step = value.toMap();
        Tutorials::Compose::StepRequest asked;
        asked.action = step.value(QStringLiteral("action")).toString();
        asked.title = step.value(QStringLiteral("title")).toString();
        asked.explanation = step.value(QStringLiteral("explanation")).toString();
        for (const QVariant &argument : step.value(QStringLiteral("arguments")).toList()) {
            const QVariantMap pair = argument.toMap();
            asked.arguments.insert(pair.value(QStringLiteral("name")).toString(), pair.value(QStringLiteral("value")).toString());
        }
        request.steps.append(asked);
    }

    const QHash<QString, bool> states = Capabilities::LiveState::snapshot();
    const Tutorials::Compose::Result result = Tutorials::Compose::compose(request, Capabilities::shared(), states);
    if (!result.ok) {
        QVariantList errors;
        for (const Tutorials::Compose::Issue &issue : result.errors) {
            errors.append(issue.toVariant());
        }
        return {
            {QStringLiteral("status"), QStringLiteral("validation_failed")},
            {QStringLiteral("errors"), errors},
            {QStringLiteral("note"), QStringLiteral("Nothing was created. Fix every error (use help_capabilities for the registered actions) "
                                                    "and call again, or tell the person what can't be taught. Don't show them a link.")},
        };
    }

    Tutorials::Composed::add(result.lesson, false);
    QVariantList steps;
    for (const Tutorials::Step &step : result.lesson.steps) {
        steps.append(QVariantMap{{QStringLiteral("title"), step.title}, {QStringLiteral("instruction"), step.body}});
    }
    QVariantMap out{
        {QStringLiteral("status"), QStringLiteral("created")},
        {QStringLiteral("validated"), true},
        {QStringLiteral("lessonId"), result.lesson.id},
        {QStringLiteral("title"), result.lesson.title},
        {QStringLiteral("stepCount"), int(result.lesson.steps.size())},
        {QStringLiteral("steps"), steps},
        {QStringLiteral("addedSteps"), result.added},
        {QStringLiteral("alreadyDone"), result.alreadyDone},
        {QStringLiteral("liveStateKnown"), !states.isEmpty()},
        {QStringLiteral("persistence"), QStringLiteral("temporary")},
        {QStringLiteral("guideLink"), Tutorials::lessonLink(result.lesson.id)},
    };
    const bool watch = std::any_of(result.lesson.steps.cbegin(), result.lesson.steps.cend(), [](const Tutorials::Step &step) {
        return !step.demo.isEmpty() && step.demo.action != QLatin1String("simulate");
    });
    if (watch) {
        out.insert(QStringLiteral("watchLink"), Tutorials::watchLink(result.lesson.id));
        out.insert(QStringLiteral("doLink"), Tutorials::doLink(result.lesson.id));
    }
    out.insert(QStringLiteral("note"),
               QStringLiteral("Offer guideLink as [Walk me through it](...)%1. Mention addedSteps (what Archivist added and why) and "
                              "alreadyDone (steps that will be skipped because they're done) in a few words. The lesson is temporary: "
                              "the person can save it from the lesson card. Don't say it worked until the person runs it.")
                   .arg(watch ? QStringLiteral(", watchLink as [Show me](...) and doLink as [Do it for me](...): Do it for me asks the person to confirm before anything changes")
                              : QString()));
    return out;
}

// help_session: the running lesson, as the overlay sees it. Read-only.
QVariantMap lessonSession(const QVariantMap &, Context &)
{
    QVariantMap status = Tutorials::Session::current();
    if (status.isEmpty()) {
        status.insert(QStringLiteral("status"), QStringLiteral("idle"));
    }
    status.insert(QStringLiteral("note"),
                  QStringLiteral("Explain where the person is and what the step waits for, using instruction and otherWay. blocked means "
                                 "the control isn't on screen or the step failed; reason says why. Only the person moves, pauses or exits "
                                 "a lesson (the card's buttons). Offer a lesson's link again to restart it."));
    return status;
}
} // namespace

namespace AITools
{
QList<Definition> helpTools()
{
    QList<Definition> tools;
    tools.append({
        QStringLiteral("help_lessons"),
        QStringLiteral("Find Archivist Lessons"),
        QStringLiteral(
            "Archivist's own interactive lessons for doing things in this app (terminals, panels, layouts, the sidebar, "
            "Settings, connecting AI or an API key, conversations). Call it when the person asks how to do something in "
            "Archivist, wants a tutorial, walkthrough or demonstration, or asks what lessons exist. "
            "action search finds lessons relevant to question (status no_match means none: say so, don't substitute an "
            "unrelated one); list returns every lesson without steps; get returns one lesson's steps by lessonId. "
            "A lesson can be explained from its steps in chat, guided (guideLink: Archivist highlights each control and "
            "waits for the person) or, when it has a watchLink, demonstrated (Archivist does the steps on a practice "
            "arrangement and puts everything back). Answer only from the returned steps, never name a button, menu or "
            "shortcut that isn't in them, and offer the links as Markdown links."
        ),
        readOnlyPermission, helpMode,
        objectSchema(
            {
                {QStringLiteral("action"), enumSchema(helpActions(), QStringLiteral("search (default), list or get."))},
                {QStringLiteral("question"), stringSchema(0, 500, QStringLiteral("search: what the person wants to do, in their words; else \"\"."))},
                {QStringLiteral("lessonId"), stringSchema(0, 80, QStringLiteral("get: a lesson id from search or list; else \"\"."))},
                {QStringLiteral("level"), enumSchema(levels(), QStringLiteral("How much the person needs: beginner, standard or experienced."))},
            },
            {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId"), QStringLiteral("level")}
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId"), QStringLiteral("level")});
            // Calls written before action existed send only a question.
            const QString action = map.contains(QStringLiteral("action"))
                ? enumField(map, QStringLiteral("action"), helpActions())
                : QStringLiteral("search");
            const QString question = stringField(map, QStringLiteral("question"), 0, 500, true, QString());
            const QString lessonId = stringField(map, QStringLiteral("lessonId"), 0, 80, true, QString());
            if (action == QLatin1String("search") && question.isEmpty()) {
                invalid(QStringLiteral("question"), QStringLiteral("search needs a question."));
            }
            if (action == QLatin1String("get") && lessonId.isEmpty()) {
                invalid(QStringLiteral("lessonId"), QStringLiteral("get needs a lessonId."));
            }
            return QVariantMap{
                {QStringLiteral("action"), action},
                {QStringLiteral("question"), question},
                {QStringLiteral("lessonId"), lessonId},
                {QStringLiteral("level"), map.contains(QStringLiteral("level")) ? enumField(map, QStringLiteral("level"), levels()) : QStringLiteral("standard")},
            };
        },
        lessons,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId"), QStringLiteral("level")}); },
        [](const QVariantMap &output) {
            QStringList ids;
            for (const QVariant &lesson : output.value(QStringLiteral("lessons")).toList()) {
                ids.append(lesson.toMap().value(QStringLiteral("id")).toString());
            }
            return QVariantMap{
                {QStringLiteral("status"), output.value(QStringLiteral("status"))},
                {QStringLiteral("lessonCount"), ids.size()},
                {QStringLiteral("lessonIds"), ids},
            };
        },
    });
    tools.append({
        QStringLiteral("help_capabilities"),
        QStringLiteral("Archivist Capabilities"),
        QStringLiteral(
            "What Archivist itself can do and teach, from its capability registry: each capability's actions with a stable "
            "id, a one-line instruction, what it needs first (requires) and what it makes true (produces), who may perform it "
            "(permission), whether it can be undone, its side effects, and whether it is available or already done right now. "
            "Call it to answer what the app can do, why something can't be done yet, or before building a lesson. question "
            "narrows the list (\"\" for all). Read-only."
        ),
        readOnlyPermission, helpMode,
        objectSchema({{QStringLiteral("question"), stringSchema(0, 500, QStringLiteral("What the person wants to do, or \"\" for every capability."))}},
                     {QStringLiteral("question")}),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("question")});
            return QVariantMap{{QStringLiteral("question"), stringField(map, QStringLiteral("question"), 0, 500, true, QString())}};
        },
        capabilityList,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("question")}); },
        [](const QVariantMap &output) {
            QStringList ids;
            for (const QVariant &capability : output.value(QStringLiteral("capabilities")).toList()) {
                ids.append(capability.toMap().value(QStringLiteral("id")).toString());
            }
            return QVariantMap{
                {QStringLiteral("status"), output.value(QStringLiteral("status"))},
                {QStringLiteral("capabilityIds"), ids},
                {QStringLiteral("liveStateKnown"), output.value(QStringLiteral("liveStateKnown"))},
            };
        },
    });
    const QVariantMap argumentSchema = objectSchema(
        {
            {QStringLiteral("name"), stringSchema(1, 40)},
            {QStringLiteral("value"), stringSchema(0, 200)},
        },
        {QStringLiteral("name"), QStringLiteral("value")});
    const QVariantMap stepSchema = objectSchema(
        {
            {QStringLiteral("action"), stringSchema(1, 80, QStringLiteral("A registered action id from help_capabilities."))},
            {QStringLiteral("arguments"), QVariantMap{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), argumentSchema}, {QStringLiteral("maxItems"), 4}}},
            {QStringLiteral("title"), stringSchema(0, 40, QStringLiteral("Short step title, or \"\" for the action's own."))},
            {QStringLiteral("explanation"), stringSchema(0, 90, QStringLiteral("One short instruction, or \"\" for the action's own."))},
        },
        {QStringLiteral("action"), QStringLiteral("arguments"), QStringLiteral("title"), QStringLiteral("explanation")});
    tools.append({
        QStringLiteral("help_compose"),
        QStringLiteral("Compose an Archivist Lesson"),
        QStringLiteral(
            "Build an interactive lesson from Archivist's registered actions (help_capabilities lists them) when no built-in "
            "lesson fits what the person wants to learn. Archivist validates it before it exists: unknown actions, bad "
            "arguments or missing prerequisites come back as validation_failed with errors and alternatives, and nothing is "
            "created. It adds the steps a precondition needs (for example opening a folder before a terminal) and reports steps "
            "already done in the live app. A created lesson is temporary and has a guideLink, and a watchLink and doLink when "
            "Archivist can show or do its steps. Never invent actions or links."
        ),
        readOnlyPermission, helpMode,
        objectSchema(
            {
                {QStringLiteral("title"), stringSchema(1, 80, QStringLiteral("What the lesson teaches."))},
                {QStringLiteral("summary"), stringSchema(0, 200, QStringLiteral("One sentence, or \"\"."))},
                {QStringLiteral("steps"), QVariantMap{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), stepSchema}, {QStringLiteral("minItems"), 1}, {QStringLiteral("maxItems"), Tutorials::Compose::maximumSteps}}},
            },
            {QStringLiteral("title"), QStringLiteral("summary"), QStringLiteral("steps")}
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("title"), QStringLiteral("summary"), QStringLiteral("steps")});
            const QVariant stepsValue = map.value(QStringLiteral("steps"));
            if (stepsValue.typeId() != QMetaType::QVariantList) {
                invalid(QStringLiteral("steps"), QStringLiteral("Expected array."));
            }
            const QVariantList list = stepsValue.toList();
            if (list.isEmpty() || list.size() > Tutorials::Compose::maximumSteps) {
                invalid(QStringLiteral("steps"), QStringLiteral("Between one and %1 steps.").arg(Tutorials::Compose::maximumSteps));
            }
            QVariantList steps;
            for (const QVariant &value : list) {
                const QVariantMap step = strictObject(value, {QStringLiteral("action"), QStringLiteral("arguments"), QStringLiteral("title"), QStringLiteral("explanation")});
                QVariantList arguments;
                const QVariant argumentsValue = step.value(QStringLiteral("arguments"));
                if (argumentsValue.isValid() && argumentsValue.typeId() != QMetaType::QVariantList) {
                    invalid(QStringLiteral("arguments"), QStringLiteral("Expected array."));
                }
                for (const QVariant &argument : argumentsValue.toList()) {
                    const QVariantMap pair = strictObject(argument, {QStringLiteral("name"), QStringLiteral("value")});
                    arguments.append(QVariantMap{
                        {QStringLiteral("name"), stringField(pair, QStringLiteral("name"), 1, 40, true)},
                        {QStringLiteral("value"), stringField(pair, QStringLiteral("value"), 0, 200, true)},
                    });
                }
                steps.append(QVariantMap{
                    {QStringLiteral("action"), stringField(step, QStringLiteral("action"), 1, 80, true)},
                    {QStringLiteral("arguments"), arguments},
                    {QStringLiteral("title"), stringField(step, QStringLiteral("title"), 0, 80, true, QString())},
                    {QStringLiteral("explanation"), stringField(step, QStringLiteral("explanation"), 0, 200, true, QString())},
                });
            }
            return QVariantMap{
                {QStringLiteral("title"), stringField(map, QStringLiteral("title"), 1, 120, true)},
                {QStringLiteral("summary"), stringField(map, QStringLiteral("summary"), 0, 200, true, QString())},
                {QStringLiteral("steps"), steps},
            };
        },
        composeLesson,
        [](const QVariantMap &input) {
            QStringList actions;
            for (const QVariant &step : input.value(QStringLiteral("steps")).toList()) {
                actions.append(step.toMap().value(QStringLiteral("action")).toString());
            }
            return QVariantMap{{QStringLiteral("title"), input.value(QStringLiteral("title"))}, {QStringLiteral("actions"), actions}};
        },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("status"), output.value(QStringLiteral("status"))},
                {QStringLiteral("lessonId"), output.value(QStringLiteral("lessonId"))},
                {QStringLiteral("stepCount"), output.value(QStringLiteral("stepCount"))},
                {QStringLiteral("errorCount"), output.value(QStringLiteral("errors")).toList().size()},
            };
        },
    });

    tools.append({
        QStringLiteral("help_session"),
        QStringLiteral("Current Archivist Lesson"),
        QStringLiteral(
            "The lesson the person is running now, if any: which lesson, the step they're on, what it waits for, whether it is "
            "blocked and why, and the other way to do the step. Call it when the person says they're stuck or asks about the "
            "lesson in progress. Read-only: only the person moves, pauses or exits a lesson."
        ),
        readOnlyPermission, helpMode,
        objectSchema({}, {}),
        [](const QVariant &input) {
            strictObject(input, {});
            return QVariantMap{};
        },
        lessonSession,
        [](const QVariantMap &) { return QVariantMap{}; },
        [](const QVariantMap &output) {
            return QVariantMap{
                {QStringLiteral("status"), output.value(QStringLiteral("status"))},
                {QStringLiteral("lessonId"), output.value(QStringLiteral("lessonId"))},
                {QStringLiteral("currentStep"), output.value(QStringLiteral("currentStep"))},
            };
        },
    });
    AITools::applyTraits(tools, {
        {QStringLiteral("help_lessons"), AITools::Traits{.family = QStringLiteral("help"), .useWhen = QStringLiteral("The person asks how to do something in Archivist."), .avoidWhen = QStringLiteral("Questions about their own files: search the Library.")}},
        {QStringLiteral("help_capabilities"), AITools::Traits{.family = QStringLiteral("help"), .useWhen = QStringLiteral("You need to know what Archivist can do and whether it can right now."), .avoidWhen = QStringLiteral("Finding a tool to call: tools_find.")}},
        {QStringLiteral("help_compose"), AITools::Traits{.family = QStringLiteral("help"), .useWhen = QStringLiteral("Build a lesson for a task no built-in lesson covers."), .avoidWhen = QStringLiteral("A built-in lesson exists: help_lessons."), .sideEffects = QStringLiteral("records"), .idempotent = false}},
        {QStringLiteral("help_session"), AITools::Traits{.family = QStringLiteral("help"), .useWhen = QStringLiteral("Check the lesson the person is following now."), .avoidWhen = QStringLiteral("Starting a lesson: help_lessons.")}},
    });
    return tools;
}
} // namespace AITools
