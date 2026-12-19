// help_lessons: Archivist's own lessons, for "how do I ... in Archivist?"
// (onboarding milestone 4: tutorials from chat).
//
// The model explains from the lessons' real steps and links the guided
// version; it never describes a control that isn't in a lesson. Opening
// the guide is the person's click on the link, which the chat hands to the
// overlay only for a lesson that exists. Nothing here changes the app.
#include "ai_tools_definition.h"
#include "ai_tools_input.h"

#include "Core/Domains/Tutorials/tutorial_catalog.h"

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
    return tools;
}
} // namespace AITools
