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
#include "Core/Domains/Tutorials/tutorial_catalog.h"

#include <QRegularExpression>

#include <algorithm>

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

// The whole lesson, steps included.
QVariantMap lessonDetail(const Tutorials::Lesson &lesson)
{
    QVariantMap entry = lessonSummary(lesson);
    QVariantList steps;
    for (const Tutorials::Step &step : lesson.steps) {
        QVariantMap row{
            {QStringLiteral("title"), step.title},
            {QStringLiteral("instruction"), step.body},
        };
        if (!step.fallback.isEmpty()) {
            row.insert(QStringLiteral("otherWay"), step.fallback);
        }
        steps.append(row);
    }
    entry.insert(QStringLiteral("steps"), steps);
    return entry;
}

// What the model may honestly offer beyond the curated lessons.
QVariantMap capabilities()
{
    return {
        {QStringLiteral("canListLessons"), true},
        {QStringLiteral("canComposeLesson"), false},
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
        const Tutorials::Lesson *lesson = catalog.lesson(lessonId);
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
            {QStringLiteral("lessons"), QVariantList{lessonDetail(*lesson)}},
            {QStringLiteral("capabilities"), capabilities()},
            {QStringLiteral("note"), foundNote},
        };
    }

    const QString question = input.value(QStringLiteral("question")).toString();
    QVariantList found;
    for (const Tutorials::Ranked &entry : Tutorials::rankScored(catalog, question, maximumLessons)) {
        QVariantMap detail = lessonDetail(entry.lesson);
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
            },
            {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId")}
        ),
        [](const QVariant &input) {
            const QVariantMap map = strictObject(input, {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId")});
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
            };
        },
        lessons,
        [](const QVariantMap &input) { return pick(input, {QStringLiteral("action"), QStringLiteral("question"), QStringLiteral("lessonId")}); },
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
    return tools;
}
} // namespace AITools
